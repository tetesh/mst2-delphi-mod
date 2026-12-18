#define _POSIX_C_SOURCE 200809L

#include "widget_media.h"

#include "art_consumer.h"
#include "companion_media.h"
#include "consumer_gate.h"
#include "media_platform.h"
#ifdef __QNXNTO__
#include "process_identity.h"
#include <time.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <libavcodec/avcodec.h>
#include <libavutil/crc.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>

enum { LIVE = 1, TRACK = 2, ART = 4 };
enum { MEDIA_PLAYING = 2, MEDIA_PAUSED = 3 };

struct media_page {
    int fd;
    off_t size;
    unsigned char wire[COMPANION_MEDIA_HEADER];
};

static uint32_t be16(const unsigned char *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static uint32_t be32(const unsigned char *p)
{
    return be16(p) << 16 | be16(p + 2);
}

static int read_all(int fd, void *data, size_t remaining)
{
    unsigned char *p = data;
    while (remaining) {
        ssize_t bytes = read(fd, p, remaining);
        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes <= 0)
            return 0;
        p += bytes;
        remaining -= (size_t)bytes;
    }
    return 1;
}

static int page_mode_ok(const struct stat *status)
{
    return S_ISREG(status->st_mode) && (status->st_mode & 07777) == 0600 &&
           status->st_uid == geteuid() && status->st_nlink > 0;
}

static int same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static int open_page(const struct aid_widget_media_reader *reader, const char *suffix,
                     off_t *size)
{
    char path[COMPANION_MEDIA_PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s%c%s", reader->root,
                          reader->flat ? '-' : '/', suffix);
    if (length <= 0 || (size_t)length >= sizeof(path))
        return -1;
    struct stat before, opened, after;
    if (lstat(path, &before) != 0 || !page_mode_ok(&before))
        return -1;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    /* QNX 6.5 does not define O_NOFOLLOW. Confirm the named object on both
     * sides of opening it; an in-flight replacement can be retried later. */
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fstat(fd, &opened) == 0 &&
        lstat(path, &after) == 0 && page_mode_ok(&opened) && page_mode_ok(&after) &&
        same_inode(&before, &opened) && same_inode(&opened, &after)) {
        *size = opened.st_size;
        return fd;
    }
    close(fd);
    return -1;
}

static int newer(uint32_t epoch, uint32_t sequence, uint32_t prior_epoch, uint32_t prior_sequence)
{
    return epoch > prior_epoch || (epoch == prior_epoch && sequence > prior_sequence);
}

static struct media_page read_newest(const struct aid_widget_media_reader *reader)
{
    struct media_page newest = {.fd = -1};
    for (unsigned bank = 0; bank < (reader->flat ? 2u : 1u); ++bank) {
        struct media_page next;
        next.fd = open_page(reader, reader->flat ? (bank ? "state-1" : "state-0") : "state",
                            &next.size);
        if (next.fd < 0)
            continue;
        if (read_all(next.fd, next.wire, sizeof(next.wire)) &&
            !memcmp(next.wire, "AAM4", 4) && be32(next.wire + 4) && be32(next.wire + 8) &&
            (newest.fd < 0 || newer(be32(next.wire + 4), be32(next.wire + 8),
                                   be32(newest.wire + 4), be32(newest.wire + 8)))) {
            if (newest.fd >= 0)
                close(newest.fd);
            newest = next;
        } else {
            close(next.fd);
        }
    }
    return newest;
}

static uint32_t read_epoch(const struct aid_widget_media_reader *reader)
{
    uint32_t epoch = 0;
    for (unsigned bank = 0; bank < (reader->flat ? 2u : 1u); ++bank) {
        off_t size;
        int fd = open_page(reader, reader->flat ? (bank ? "epoch-1" : "epoch-0") : "epoch",
                           &size);
        if (fd < 0)
            continue;
        unsigned char record[12];
        int valid = size == (off_t)(reader->flat ? 12 : 4) &&
                    read_all(fd, record, (size_t)size);
        close(fd);
        if (!valid)
            continue;
        uint32_t next = reader->flat ? be32(record + 4) : be32(record);
        if (reader->flat && (memcmp(record, "AAE4", 4) || next != ~be32(record + 8)))
            continue;
        if (next > epoch)
            epoch = next;
    }
    return epoch;
}

static void clear_cover(struct aid_widget_media_reader *reader)
{
    reader->art = (struct aid_widget_media_stamp){0};
    reader->cover_valid = 0;
}

static int producer_ok(struct aid_widget_media_reader *reader, int force)
{
#ifdef __QNXNTO__
    /* Keep procfs checks off the frame path and at most once per second
     * during ordinary polling. A new named page gets a fresh check. */
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0)
        return 0;
    const uint64_t now = (uint64_t)time.tv_sec * UINT64_C(1000000000) +
                         (uint64_t)time.tv_nsec;
    if (!force && reader->owner_checked_ns && now >= reader->owner_checked_ns &&
        now - reader->owner_checked_ns < UINT64_C(1000000000))
        return 1;
    off_t size;
    int fd = open_page(reader, PRODUCER_OWNER + 1, &size);
    if (fd < 0)
        return 0;
    unsigned char wire[20];
    int valid = size == (off_t)sizeof(wire) && read_all(fd, wire, sizeof(wire));
    close(fd);
    if (!valid || memcmp(wire, "AAO4", 4) || be32(wire + 4) != ~be32(wire + 8))
        return 0;
    const uint32_t pid = be32(wire + 4);
    const uint64_t start = (uint64_t)be32(wire + 12) << 32 | be32(wire + 16);
    if (process_identity_check(pid, start) != PROCESS_LIVE_SAME)
        return 0;
    if (reader->owner_pid && (pid != reader->owner_pid || start != reader->owner_start)) {
        reader->minimum_epoch = reader->epoch == UINT32_MAX ? UINT32_MAX : reader->epoch + 1u;
        clear_cover(reader);
    }
    reader->owner_pid = pid;
    reader->owner_start = start;
    reader->owner_checked_ns = now;
#else
    (void)force;
#endif
    const uint32_t journal = read_epoch(reader);
    if (journal > reader->minimum_epoch)
        reader->minimum_epoch = journal;
    return 1;
}

static int limit_color(int value)
{
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

static unsigned component(const AVFrame *frame, const AVPixFmtDescriptor *format,
                          const uint8_t *planes[4], int x, int y, int c)
{
    uint16_t value;
    av_read_image_line(&value, planes, frame->linesize, format, x, y, c, 1, 0);
    const unsigned depth = (unsigned)format->comp[c].depth;
    const unsigned maximum = (1u << depth) - 1u;
    return ((unsigned)value * 255u + maximum / 2u) / maximum;
}

static int thumbnail(const AVFrame *frame, uint8_t *rgb)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(frame->format);
    if (!format || frame->width <= 0 || frame->height <= 0 ||
        frame->width > (int)ART_MAX_DIM || frame->height > (int)ART_MAX_DIM ||
        format->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BAYER |
                         AV_PIX_FMT_FLAG_FLOAT) ||
        format->nb_components < 1 || format->nb_components > 4)
        return 0;
    const uint8_t *planes[] = {frame->data[0], frame->data[1], frame->data[2], frame->data[3]};
    for (unsigned c = 0; c < format->nb_components; ++c) {
        const AVComponentDescriptor *part = &format->comp[c];
        if (part->depth <= 0 || part->depth > 16 || part->plane >= 4 ||
            !planes[part->plane] || frame->linesize[part->plane] <= 0)
            return 0;
    }
    const int paletted = (format->flags & AV_PIX_FMT_FLAG_PAL) != 0;
    if (paletted && !planes[1])
        return 0;
    const int rgb_input = (format->flags & AV_PIX_FMT_FLAG_RGB) != 0;
    const int alpha = (format->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
    const int gray = format->nb_components < 3;
    const int full = frame->color_range == AVCOL_RANGE_JPEG || !strncmp(format->name, "yuvj", 4);
    const int is_709 = frame->colorspace == AVCOL_SPC_BT709;
    const int side = frame->width < frame->height ? frame->width : frame->height;
    const int left = (frame->width - side) / 2, top = (frame->height - side) / 2;
    for (int row = 0; row < AID_WIDGET_COVER; ++row) {
        const int y = top + (2 * row + 1) * side / (2 * AID_WIDGET_COVER);
        for (int col = 0; col < AID_WIDGET_COVER; ++col) {
            const int x = left + (2 * col + 1) * side / (2 * AID_WIDGET_COVER);
            int color[3], opacity = 255;
            if (paletted) {
                unsigned char index = planes[0][y * frame->linesize[0] + x];
                uint32_t argb;
                memcpy(&argb, planes[1] + index * 4u, sizeof(argb));
                color[0] = (argb >> 16) & 255;
                color[1] = (argb >> 8) & 255;
                color[2] = argb & 255;
                opacity = argb >> 24;
            } else if (gray || rgb_input) {
                color[0] = (int)component(frame, format, planes, x, y, 0);
                color[1] = gray ? color[0] : (int)component(frame, format, planes, x, y, 1);
                color[2] = gray ? color[0] : (int)component(frame, format, planes, x, y, 2);
                if (alpha)
                    opacity = (int)component(frame, format, planes, x, y, format->nb_components - 1);
            } else {
                int luma = (int)component(frame, format, planes, x, y, 0);
                int u = (int)component(frame, format, planes, x >> format->log2_chroma_w,
                                       y >> format->log2_chroma_h, 1) - 128;
                int v = (int)component(frame, format, planes, x >> format->log2_chroma_w,
                                       y >> format->log2_chroma_h, 2) - 128;
                int base = full ? 256 * luma : 298 * (luma - 16);
                color[0] = limit_color((base + (full ? (is_709 ? 403 : 359) :
                                                      (is_709 ? 459 : 409)) * v + 128) / 256);
                color[1] = limit_color((base - (full ? (is_709 ? 48 : 88) :
                                                      (is_709 ? 55 : 100)) * u
                                             - (full ? (is_709 ? 120 : 183) :
                                                      (is_709 ? 136 : 208)) * v + 128) / 256);
                color[2] = limit_color((base + (full ? (is_709 ? 475 : 454) :
                                                      (is_709 ? 541 : 516)) * u + 128) / 256);
                if (alpha && format->nb_components == 4)
                    opacity = (int)component(frame, format, planes, x, y, 3);
            }
            const int background[] = {41, 37, 45};
            for (unsigned c = 0; c < 3; ++c)
                *rgb++ = (uint8_t)((color[c] * opacity + background[c] * (255 - opacity) + 127) / 255);
        }
    }
    return 1;
}

static int decode_cover(int fd, uint32_t bytes, uint32_t crc, art_format_t format,
                        uint8_t *rgb)
{
    const AVCodec *decoder = avcodec_find_decoder(format == ART_FMT_JPEG ?
                                                   AV_CODEC_ID_MJPEG : AV_CODEC_ID_PNG);
    AVCodecContext *context = decoder ? avcodec_alloc_context3(decoder) : NULL;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    int ok = 0;
    if (!context || !packet || !frame || av_new_packet(packet, (int)bytes) < 0)
        goto done;

    art_format_t actual;
    if (!read_all(fd, packet->data, bytes) || (uint32_t)crc32(0, packet->data, bytes) != crc ||
        art_check_image(packet->data, bytes, &actual) != ART_OK || format != actual)
        goto done;

    context->thread_count = 1;
    context->log_level_offset = AV_LOG_MAX_OFFSET;
    context->max_pixels = ART_MAX_PIXELS;
    context->err_recognition = AV_EF_EXPLODE | AV_EF_BITSTREAM | AV_EF_BUFFER | AV_EF_CRCCHECK;
    if (avcodec_open2(context, decoder, NULL) >= 0 &&
        avcodec_send_packet(context, packet) >= 0 &&
        avcodec_receive_frame(context, frame) >= 0 &&
        !(frame->flags & AV_FRAME_FLAG_CORRUPT) && !frame->decode_error_flags)
        ok = thumbnail(frame, rgb);
done:
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&context);
    return ok;
}

static int same_art(struct aid_widget_media_stamp a, struct aid_widget_media_stamp b)
{
    return a.epoch == b.epoch && a.generation == b.generation &&
           a.occurrence == b.occurrence && a.crc == b.crc &&
           a.bytes == b.bytes && a.format == b.format;
}

static int publish(struct aid_widget_media *output, const char *title, const char *artist,
                   int track_present, int playing, const uint8_t *cover)
{
    const int changed = output->track_present != track_present || output->playing != playing ||
                        output->has_cover != (cover != NULL) ||
                        strcmp(output->title, title) || strcmp(output->artist, artist) ||
                        (cover && memcmp(output->cover, cover, sizeof(output->cover)));
    if (!changed)
        return 0;
    output->track_present = track_present;
    output->playing = playing;
    output->has_cover = cover != NULL;
    memcpy(output->title, title, strlen(title) + 1u);
    memcpy(output->artist, artist, strlen(artist) + 1u);
    if (cover)
        memcpy(output->cover, cover, sizeof(output->cover));
    return 1;
}

int aid_widget_media_init(struct aid_widget_media_reader *reader, const char *root)
{
    if (!root)
        root = COMPANION_MEDIA_DEFAULT_ROOT;
    const size_t bytes = strlen(root);
    if (!reader || *root != '/' || bytes >= sizeof(reader->root))
        return 0;
    *reader = (struct aid_widget_media_reader){0};
    /* Target FFmpeg has no internal pthread once. Prewarm the global
     * codec registry and PNG CRC table before the codec accepts frames. */
    if (!avcodec_find_decoder(AV_CODEC_ID_MJPEG) || !avcodec_find_decoder(AV_CODEC_ID_PNG))
        return 0;
    (void)av_crc_get_table(AV_CRC_32_IEEE_LE);
    memcpy(reader->root, root, bytes + 1u);
    reader->flat = !strncmp(root, "/dev/shmem/", 11) ||
                   (bytes >= 5 && !strcmp(root + bytes - 5, ".flat"));
    return 1;
}

void aid_widget_media_reset(struct aid_widget_media_reader *reader)
{
    reader->block_seen = reader->epoch != 0;
    clear_cover(reader);
    reader->owner_checked_ns = 0;
    reader->applied = 0;
}

void aid_widget_media_close(struct aid_widget_media_reader *reader)
{
    *reader = (struct aid_widget_media_reader){0};
}

int aid_widget_media_poll(struct aid_widget_media_reader *reader,
                          struct aid_widget_media *output)
{
    struct media_page page = {.fd = -1};
    if (!reader->root[0] || !producer_ok(reader, 0)) {
        reader->owner_checked_ns = 0;
        goto inactive;
    }

    page = read_newest(reader);
    if (page.fd < 0)
        goto inactive;

    unsigned char *h = page.wire;
    const uint32_t epoch = be32(h + 4), sequence = be32(h + 8);
    const int increased = newer(epoch, sequence, reader->epoch, reader->sequence);
    const int decreased = newer(reader->epoch, reader->sequence, epoch, sequence);
    if ((epoch != reader->epoch && !producer_ok(reader, 1)) || decreased ||
        epoch < reader->minimum_epoch || (!increased && reader->block_seen))
        goto inactive;
    if (!increased && reader->applied) {
        close(page.fd);
        return 0;
    }

    const uint32_t generation = be32(h + 12), occurrence = be32(h + 16), revision = be32(h + 20);
    const uint32_t playback_revision = be32(h + 24), playback = be32(h + 32);
    const uint32_t title = be16(h + 36), artist = be16(h + 38), album = be16(h + 40);
    const uint32_t bytes = be32(h + 44), crc = be32(h + 48), format = be32(h + 52);
    const unsigned flags = h[28], gate = h[29];
    reader->epoch = epoch;
    reader->sequence = sequence;
    reader->block_seen = 0;
    if (flags > 7 || gate > COMPANION_MEDIA_PICTURE_CLAIM_MISSING ||
        be16(h + 30) || be16(h + 42) || playback > MEDIA_PAUSED ||
        ((playback_revision == 0) != (playback == 0)) || ((flags & LIVE) && !generation) ||
        ((flags & TRACK) && (!(flags & LIVE) || !occurrence || !revision || !title)) ||
        (!(flags & TRACK) && (title || artist || album)) ||
        title > AID_WIDGET_TEXT_MAX || artist > AID_WIDGET_TEXT_MAX || album > AID_WIDGET_TEXT_MAX ||
        ((flags & ART) && (!(flags & TRACK) || gate != COMPANION_MEDIA_PICTURE_READY ||
                           !bytes || bytes > COMPANION_MEDIA_ART_MAX ||
                           (format != ART_FMT_JPEG && format != ART_FMT_PNG))) ||
        (!(flags & ART) && (bytes || crc || format)) ||
        page.size != (off_t)(sizeof(page.wire) + title + artist + album + bytes))
        goto inactive;
    if (!(flags & TRACK) || (playback != MEDIA_PLAYING && playback != MEDIA_PAUSED)) {
        close(page.fd);
        clear_cover(reader);
        reader->applied = 1;
        return publish(output, "", "", 0, 0, NULL);
    }

    char name[AID_WIDGET_TEXT_MAX + 1] = {0}, by[AID_WIDGET_TEXT_MAX + 1] = {0};
    char ignored_album[AID_WIDGET_TEXT_MAX];
    if (!read_all(page.fd, name, title) || !read_all(page.fd, by, artist) ||
        !read_all(page.fd, ignored_album, album))
        goto inactive;

    const struct aid_widget_media_stamp stamp = {epoch, generation, occurrence, crc, bytes, format};
    if (!(flags & ART)) {
        clear_cover(reader);
    } else if (!same_art(reader->art, stamp)) {
        reader->art = stamp;
        reader->cover_valid = decode_cover(page.fd, bytes, crc, (art_format_t)format, reader->cover);
        struct media_page current = read_newest(reader);
        if (current.fd < 0)
            goto inactive;
        int superseded = be32(current.wire + 4) != epoch || be32(current.wire + 8) != sequence;
        close(current.fd);
        if (superseded)
            goto inactive;
    }
    close(page.fd);
    reader->applied = 1;
    return publish(output, name, by, 1, playback == MEDIA_PLAYING,
                   reader->cover_valid ? reader->cover : NULL);

inactive:
    if (page.fd >= 0)
        close(page.fd);
    clear_cover(reader);
    reader->applied = 0;
    return publish(output, "", "", 0, 0, NULL);
}
