#define _POSIX_C_SOURCE 200809L

#include "widget_media.h"

#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#ifdef __QNXNTO__
#include "process_identity.h"
#endif

static void be16(unsigned char *p, unsigned value)
{
    p[0] = (unsigned char)(value >> 8);
    p[1] = (unsigned char)value;
}

static void be32(unsigned char *p, uint32_t value)
{
    be16(p, value >> 16);
    be16(p + 2, value & 65535u);
}

static FILE *bank(const char *root, const char *name)
{
    char path[512];
    int length = snprintf(path, sizeof(path), "%s-%s", root, name);
    assert(length > 0 && (size_t)length < sizeof(path));
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    FILE *stream = fdopen(fd, "wb");
    assert(stream);
    return stream;
}

static void epoch(const char *root, uint32_t value)
{
    FILE *file = bank(root, value & 1u ? "epoch-1" : "epoch-0");
    unsigned char wire[12] = {'A', 'A', 'E', '4'};
    be32(wire + 4, value);
    be32(wire + 8, ~value);
    assert(fwrite(wire, 1, sizeof(wire), file) == sizeof(wire));
    assert(fclose(file) == 0);
}

#ifdef __QNXNTO__
static void owner(const char *root)
{
    const uint32_t pid = (uint32_t)getpid();
    const uint64_t start = process_identity_start(pid);
    assert(start);
    unsigned char wire[20] = {'A', 'A', 'O', '4'};
    be32(wire + 4, pid);
    be32(wire + 8, ~pid);
    be32(wire + 12, (uint32_t)(start >> 32));
    be32(wire + 16, (uint32_t)start);
    FILE *file = bank(root, "producer.owner");
    assert(fwrite(wire, 1, sizeof(wire), file) == sizeof(wire));
    assert(fclose(file) == 0);
}
#endif

static const char title[] = "Ночной поезд";
static const char next_title[] = "Последняя станция";
static const char artist[] = "Test Artist";
static const char album[] = "Альбом";

static void page(const char *root, uint32_t e, uint32_t serial, uint32_t generation,
                 uint32_t occurrence, unsigned playback, uint32_t format,
                 const uint8_t *art, size_t bytes, int invalid_crc)
{
    unsigned char header[56] = {'A', 'A', 'M', '4'};
    be32(header + 4, e);
    be32(header + 8, serial);
    be32(header + 12, generation);
    be32(header + 16, occurrence);
    be32(header + 20, occurrence ? 1u : 0u);
    be32(header + 24, playback ? serial : 0u);
    header[28] = (generation ? 1 : 0) | (occurrence ? 2 : 0) | (format ? 4 : 0);
    header[29] = format ? 1 : 3;
    be32(header + 32, playback);
    const char *name = occurrence == 2 ? next_title : title;
    const size_t name_length = strlen(name);
    if (occurrence) {
        be16(header + 36, name_length);
        be16(header + 38, sizeof(artist) - 1);
        be16(header + 40, sizeof(album) - 1);
    }
    be32(header + 44, (uint32_t)bytes);
    be32(header + 48, bytes ? (uint32_t)crc32(0, art, (uInt)bytes) + invalid_crc : 0);
    be32(header + 52, format);
    FILE *file = bank(root, serial & 1u ? "state-1" : "state-0");
    assert(fwrite(header, 1, sizeof(header), file) == sizeof(header));
    if (occurrence) {
        assert(fwrite(name, 1, name_length, file) == name_length);
        assert(fwrite(artist, 1, sizeof(artist) - 1, file) == sizeof(artist) - 1);
        assert(fwrite(album, 1, sizeof(album) - 1, file) == sizeof(album) - 1);
    }
    if (bytes)
        assert(fwrite(art, 1, bytes, file) == bytes);
    assert(fclose(file) == 0);
}

static uint8_t *load_art(const char *filename, size_t *size)
{
    FILE *file = fopen(filename, "rb");
    assert(file && fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file);
    assert(length > 0 && length < 524288 && fseek(file, 0, SEEK_SET) == 0);
    *size = (size_t)length;
    uint8_t *bytes = malloc(*size);
    assert(bytes && fread(bytes, 1, *size, file) == *size && fclose(file) == 0);
    return bytes;
}

static int await_media(struct aid_widget_media_reader *reader, struct aid_widget_media *state)
{
    const struct timespec interval = {.tv_nsec = 50000000};
    for (unsigned attempt = 0; attempt < 30; ++attempt) {
        if (aid_widget_media_poll(reader, state))
            return 1;
        (void)nanosleep(&interval, NULL);
    }
    return 0;
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    size_t jpeg_size, png_size;
    uint8_t *jpg = load_art(argv[2], &jpeg_size);
    uint8_t *png = load_art(argv[3], &png_size);
    struct aid_widget_media_reader reader;
    struct aid_widget_media state = {0};
    assert(aid_widget_media_init(&reader, argv[1]));
    assert(!aid_widget_media_poll(&reader, &state));

#ifdef __QNXNTO__
    owner(argv[1]);
#endif
    epoch(argv[1], 1);
    page(argv[1], 1, 1, 5, 1, 2, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state));
    assert(state.track_present && state.playing && state.has_cover &&
           !strcmp(state.title, title) && !strcmp(state.artist, artist));
    assert(state.cover[0] > 170 && state.cover[1] < 60 && state.cover[2] < 60);
    assert(!aid_widget_media_poll(&reader, &state));

    page(argv[1], 1, 2, 5, 1, 3, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state));
    assert(state.track_present && !state.playing && state.has_cover &&
           !strcmp(state.title, title) && !strcmp(state.artist, artist));
    assert(state.cover[0] > 170 && state.cover[1] < 60 && state.cover[2] < 60);
    assert(!aid_widget_media_poll(&reader, &state));
    page(argv[1], 1, 3, 5, 1, 2, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state));
    assert(state.track_present && state.playing && state.has_cover && !strcmp(state.title, title));
    assert(reader.art.occurrence == 1);

    page(argv[1], 1, 4, 5, 1, 3, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.has_cover && !state.playing);
    page(argv[1], 1, 5, 5, 2, 3, 0, NULL, 0, 0);
    assert(aid_widget_media_poll(&reader, &state));
    assert(state.track_present && !state.playing && !state.has_cover && !strcmp(state.title, next_title));
    page(argv[1], 1, 6, 5, 2, 3, 2, png, png_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.has_cover && !state.playing);
    assert(state.cover[0] < 60 && state.cover[1] < 60 && state.cover[2] > 170);
    page(argv[1], 1, 7, 5, 2, 3, 0, NULL, 0, 0);
    assert(aid_widget_media_poll(&reader, &state));
    assert(state.track_present && !state.playing && !state.has_cover && !strcmp(state.title, next_title));
    assert(!reader.cover_valid && !reader.art.epoch);
    page(argv[1], 1, 8, 5, 2, 3, 2, png, png_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.has_cover && !state.playing);
    page(argv[1], 1, 9, 5, 3, 3, 2, png, png_size, 1);
    assert(aid_widget_media_poll(&reader, &state));
    assert(state.track_present && !state.playing && !state.has_cover && !strcmp(state.title, title));
    page(argv[1], 1, 10, 5, 3, 3, 0, NULL, 0, 0);
    assert(!aid_widget_media_poll(&reader, &state) && state.track_present && !state.has_cover);
    page(argv[1], 1, 11, 5, 4, 3, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.has_cover && !state.playing);

    epoch(argv[1], 2);
    assert(await_media(&reader, &state) && !state.track_present && !state.playing && !state.has_cover);
    assert(!aid_widget_media_poll(&reader, &state));
    page(argv[1], 2, 1, 6, 1, 3, 0, NULL, 0, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.track_present && !state.has_cover);
    aid_widget_media_reset(&reader);
    assert(aid_widget_media_poll(&reader, &state) && !state.track_present);
    assert(!aid_widget_media_poll(&reader, &state));
    page(argv[1], 2, 2, 6, 1, 3, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.track_present && state.has_cover);
    page(argv[1], 2, 3, 6, 1, 1, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && !state.track_present && !state.has_cover);
    page(argv[1], 2, 4, 6, 0, 2, 0, NULL, 0, 0);
    assert(!aid_widget_media_poll(&reader, &state) && !state.track_present && !state.playing);
    page(argv[1], 2, 5, 6, 1, 3, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.track_present && state.has_cover);
    page(argv[1], 2, 6, 6, 1, 4, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && !state.track_present && !state.has_cover);
    page(argv[1], 2, 7, 6, 1, 3, 1, jpg, jpeg_size, 0);
    assert(aid_widget_media_poll(&reader, &state) && state.track_present && state.has_cover);
    page(argv[1], 2, 8, 0, 0, 0, 0, NULL, 0, 0);
    assert(aid_widget_media_poll(&reader, &state));
    assert(!state.track_present && !state.playing && !state.has_cover && !state.title[0] && !state.artist[0]);
    assert(!aid_widget_media_poll(&reader, &state));

    aid_widget_media_close(&reader);
    free(jpg);
    free(png);
    puts("PASS paused track/resume/change, cover gate and CRC, stop/disconnect, invalid page and epoch reset");
    return 0;
}
