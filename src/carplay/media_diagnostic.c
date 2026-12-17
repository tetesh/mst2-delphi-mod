#define _POSIX_C_SOURCE 200809L
#include "media_diagnostic.h"
#include "recovery_fault_record.h"
#include "session_gate.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char media_marker[] = CP111_MEDIA_DIAGNOSTIC_HEADER;
static const char fault_write_marker[] = "CP111_FAULT_WRITE_1\n";
enum { SEAL_BYTES = CP111_MEDIA_DIAGNOSTIC_CRC_BYTES };

static int owned_file(const char *path, const struct stat *info)
{
    int link_ok = info->st_nlink == 1;
#ifdef __QNXNTO__
    /* The QNX shared-memory resource manager reports positive link counts
     * for named objects, as used by the companion media path. */
    if (!strncmp(path, "/dev/shmem/", sizeof("/dev/shmem/") - 1))
        link_ok = info->st_nlink > 0;
#else
    (void)path;
#endif
    return S_ISREG(info->st_mode) && info->st_uid == geteuid() && link_ok &&
           (info->st_mode & 07777) == 0600;
}

static int same_file(const struct stat *a, const struct stat *b)
{
#if defined(__QNXNTO__) && (!defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS == 32)
    if (a->st_ino_hi != b->st_ino_hi)
        return 0;
#endif
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

/* Return a checked file descriptor, or negative errno. Existing files need
 * both the expected ownership/mode and this publication's format marker. */
static int open_publication(const char *path, const char *marker, size_t limit,
                            size_t marker_size, int *created)
{
    int flags = O_RDWR | O_NONBLOCK | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags | O_CREAT | O_EXCL, 0600);
    *created = fd >= 0;
    if (*created)
        return fd;
    if (errno != EEXIST)
        return -errno;

    struct stat expected, opened, named;
    if (lstat(path, &expected) != 0)
        return -errno;
    if (!owned_file(path, &expected) || expected.st_size < (off_t)marker_size ||
        (uint64_t)expected.st_size > limit)
        return -EINVAL;
    fd = open(path, flags);
    if (fd < 0)
        return -errno;
    char first[sizeof(media_marker) + sizeof(fault_write_marker)];
    if (fstat(fd, &opened) == 0 && owned_file(path, &opened) && same_file(&expected, &opened) &&
        read(fd, first, marker_size) == (ssize_t)marker_size &&
        !memcmp(first, marker, marker_size) &&
        lstat(path, &named) == 0 && owned_file(path, &named) && same_file(&opened, &named))
        return fd;
    (void)close(fd);
    return -EINVAL;
}

static int write_all(int fd, const char *text, size_t length)
{
    while (length) {
        ssize_t count = write(fd, text, length);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            return count ? errno : EIO;
        text += count;
        length -= (size_t)count;
    }
    return 0;
}

/* QNX shmem has no rename. Invalidate the previous seal before updating
 * the body, then write the checksum last. Readers verify length and CRC. */
static int publish(const char *path, const char *marker, const char *text, size_t length,
                   size_t limit)
{
    if (length + SEAL_BYTES > limit)
        return EOVERFLOW;
    char seal[SEAL_BYTES + 1];
    if (snprintf(seal, sizeof(seal), CP111_MEDIA_DIAGNOSTIC_CRC_PREFIX "%08" PRIx32 "\n",
                 aa_recovery_fault_crc(text, length)) != SEAL_BYTES)
        return EOVERFLOW;

    size_t marker_size = strlen(marker);
    int created;
    int fd = open_publication(path, marker, limit, marker_size, &created);
    if (fd < 0)
        return -fd;
    int error = 0;
    if (!created && (ftruncate(fd, (off_t)marker_size) != 0 || lseek(fd, 0, SEEK_SET) != 0))
        error = errno;
    if (!error)
        error = write_all(fd, text, length);
    if (!error)
        error = write_all(fd, seal, SEAL_BYTES);
    if (error && created) {
        struct stat opened, named;
        if (fstat(fd, &opened) == 0 && lstat(path, &named) == 0 &&
            owned_file(path, &named) && same_file(&opened, &named))
            (void)unlink(path);
    }
    if (close(fd) != 0 && !error)
        error = errno;
    return error;
}

static const char *media_class(const struct cp111_media_diag *media)
{
    if (media->gate_result == CP111_CONFIG_OK)
        return "configuration-ok";
    if (media->sps_status == CARPLAY_SPS_INVALID)
        return "sps-syntax";
    if (media->sps_status == CARPLAY_SPS_INCOMPATIBLE)
        return "sps-incompatible";
    switch (media->gate_result) {
    case CP111_REJECT_CONFIG:
        return media->converter_result == CARPLAY_H264_CONFIGURED ?
               "avcc-parameter-sets" : "avcc-framing";
    case CP111_REJECT_FRAME: return "au-framing";
    case CP111_REJECT_PTS: return "timestamp";
    case CP111_REJECT_MUX: return "mux";
    default: return "media-error";
    }
}

int cp111_media_describe(const struct cp111_media_diag *media, struct cp111_fault_media *details)
{
    const char *origin = media->opcode == CARPLAY_H264_AVCC ? "avcc" :
                         media->sps_status != CARPLAY_SPS_NOT_CHECKED ? "in-band-sps" : "au";
    int count = snprintf(details->text, sizeof(details->text),
        "media_serial=%" PRIu64 " media_monotonic_ms=%" PRIu64
        " opcode=%u input_size=%zu origin=%s class=%s converter_result=%d gate_result=%d"
        " sps_status=%d rejection_reason=%s avcc_reason=%s avcc_error_offset=%zu"
        " nal_index=%" PRIu32 " nal_length=%zu sps_parsed=%u\n",
        media->serial, media->monotonic_ms, media->opcode, media->input_size, origin,
        media_class(media), media->converter_result, media->gate_result, media->sps_status,
        carplay_sps_reason_name(media->rejection_reason), carplay_avcc_reason_name(media->avcc_reason),
        media->avcc_error_offset, media->nal_index, media->nal_length, !!media->info_valid);
    if (count > 0 && (size_t)count < sizeof(details->text)) {
        if (!media->info_valid)
            return 0;
        const struct carplay_sps_info *sps = &media->info;
        size_t used = (size_t)count;
        count = snprintf(details->text + used, sizeof(details->text) - used,
            "profile_idc=%u level_idc=%u constraint_flags=%u seq_parameter_set_id=%u"
            " coded_width=%" PRIu32 " coded_height=%" PRIu32
            " visible_width=%" PRIu32 " visible_height=%" PRIu32
            " max_num_ref_frames=%u chroma_format_idc=%u bit_depth_luma=%u bit_depth_chroma=%u"
            " frame_mbs_only_flag=%u mb_adaptive_frame_field_flag=%u separate_colour_plane_flag=%u\n",
            sps->profile_idc, sps->level_idc, sps->constraint_flags, sps->seq_parameter_set_id,
            sps->coded_width, sps->coded_height, sps->visible_width, sps->visible_height,
            sps->max_num_ref_frames, sps->chroma_format_idc, sps->bit_depth_luma,
            sps->bit_depth_chroma, sps->frame_mbs_only_flag,
            sps->mb_adaptive_frame_field_flag, sps->separate_colour_plane_flag);
        if (count > 0 && (size_t)count < sizeof(details->text) - used)
            return 0;
    }
    details->text[0] = '\0';
    return EOVERFLOW;
}

static size_t sample_size(const struct cp111_media_diag *media, const char **kind,
                          unsigned *truncated)
{
    size_t available;
    const char *candidate;
    switch (media->sample_kind) {
    case CP111_MEDIA_SAMPLE_AVCC:
        candidate = "avcc";
        available = media->opcode == CARPLAY_H264_AVCC ? media->input_size : 0;
        break;
    case CP111_MEDIA_SAMPLE_SPS:
        candidate = "sps";
        available = (media->sample[0] & 31u) == 7u ? media->nal_length : 0;
        break;
    default:
        available = 0;
        candidate = "none";
        break;
    }
    size_t size = media->sample_size;
    if (size > available)
        size = available;
    if (size > sizeof(media->sample))
        size = sizeof(media->sample);
    *kind = size ? candidate : "none";
    *truncated = size && (size < available || media->sample_truncated);
    return size;
}

int cp111_media_publish(struct cp111_media_publication *published, const char *path, uint64_t boot,
                        uint32_t generation, const struct cp111_media_diag *media)
{
    if (!boot || !generation || media->generation != generation || !media->serial)
        return 0;
    if (published->boot == boot && (generation < published->generation ||
                                   media->serial <= published->serial))
        return 0;
    if (published->boot != boot || published->generation != generation)
        published->config.text[0] = '\0';
    published->boot = boot;
    published->generation = generation;
    /* A failed publication must never trigger retries on ordinary pictures. */
    published->serial = media->serial;

    struct cp111_fault_media details = {0};
    int error = cp111_media_describe(media, &details);
    if (error)
        return error;
    const char *previous = "";
    if (media->gate_result == CP111_CONFIG_OK)
        published->config = details;
    else
        previous = published->config.text;

    const char *kind;
    unsigned truncated;
    size_t sample = sample_size(media, &kind, &truncated);
    char *text = published->scratch;
    size_t capacity = sizeof(published->scratch);
    int count = snprintf(text, capacity,
        "%scomponent=carplay111 boot=%016" PRIx64 " generation=%" PRIu32 "\n"
        "%s%s[latest]\n%ssample_kind=%s sample_bytes=%zu sample_truncated=%u\n",
        media_marker, boot, generation, *previous ? "[first_configuration]\n" : "",
        previous, details.text, kind, sample, truncated);
    if (count <= 0 || (size_t)count + (sample ? 2 * sample + sizeof("sample_hex=\n") : 0) +
                      SEAL_BYTES >= capacity)
        return EOVERFLOW;
    size_t used = (size_t)count;
    if (sample) {
        static const char digits[] = "0123456789abcdef";
        static const char prefix[] = "sample_hex=";
        memcpy(text + used, prefix, sizeof(prefix) - 1);
        used += sizeof(prefix) - 1;
        for (size_t i = 0; i < sample; ++i) {
            text[used++] = digits[media->sample[i] >> 4];
            text[used++] = digits[media->sample[i] & 15u];
        }
        text[used++] = '\n';
    }
    return publish(path, media_marker, text, used, capacity);
}

int cp111_fault_write_status(const char *path, uint64_t boot, uint32_t generation, int error)
{
    char text[256];
    int count = snprintf(text, sizeof(text),
        "%scomponent=carplay111 boot=%016" PRIx64 " generation=%" PRIu32
        " stage=fault-write errno=%d\n", fault_write_marker, boot, generation, error);
    if (count <= 0 || (size_t)count >= sizeof(text))
        return EOVERFLOW;
    return publish(path, fault_write_marker, text, (size_t)count, sizeof(text));
}

int cp111_flow_publish(const char *path, const char *text, size_t length)
{
    return publish(path, CP111_FLOW_STATUS_HEADER, text, length, CP111_FLOW_STATUS_LIMIT);
}
