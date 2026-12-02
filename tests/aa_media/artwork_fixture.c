/* Host fixture for the media API with explicit inputs and real file I/O. */
#define _DEFAULT_SOURCE
#include "companion_media.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char image[COMPANION_MEDIA_ART_MAX + 1];
static unsigned char scratch[COMPANION_MEDIA_ART_MAX];

static int producer(const char *root, const char *path)
{
    FILE *fixture = fopen(path, "rb");
    if (!fixture) return 7;
    unsigned n = (unsigned)fread(image, 1, sizeof(image), fixture);
    fclose(fixture);
    if (!n || n > COMPANION_MEDIA_ART_MAX || !companion_media_configure(root, 0) ||
            !companion_media_open(1)) return 8;
    const struct companion_media_fields data = {
        {(const unsigned char *)"fixture title", 13},
        {(const unsigned char *)"fixture artist", 14},
        {(const unsigned char *)"fixture album", 13},
        {image, n}
    };
    struct companion_media_fields text_only = data;
    text_only.art = (struct companion_media_span){0};
    struct companion_media_fields invalid = data;
    static const unsigned char invalid_image[] = "not an image";
    invalid.art = (struct companion_media_span){invalid_image, sizeof(invalid_image) - 1};
    unsigned occurrence = 0, generation = 1;
    char input[40];
    puts("producer_open generation=1");
    while (fgets(input, sizeof(input), stdin)) {
        int accepted = 0;
        if (!strcmp(input, "off-on\n"))
            accepted = companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_CODING_OFF) &&
                       companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_READY);
        if (!strcmp(input, "missing\n"))
            accepted = companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_CLAIM_MISSING);
        if (!strcmp(input, "disabled\n"))
            accepted = companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_DISABLED);
        if (!strcmp(input, "off\n"))
            accepted = companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_CODING_OFF);
        if (!strcmp(input, "on\n"))
            accepted = companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_READY);
        if (!strcmp(input, "unknown\n"))
            accepted = companion_media_set_picture_gate(COMPANION_MEDIA_PICTURE_CODING_UNKNOWN);
        if (!strcmp(input, "metadata\n"))
            accepted = companion_media_offer(generation, ++occurrence, 1, &data);
        if (!strcmp(input, "metadata-empty\n"))
            accepted = companion_media_offer(generation, ++occurrence, 1, &text_only);
        if (!strcmp(input, "metadata-invalid\n"))
            accepted = companion_media_offer(generation, ++occurrence, 1, &invalid);
        if (!strcmp(input, "pause\n"))
            accepted = companion_media_playback(generation, 1, 3);
        if (!strcmp(input, "reopen\n")) {
            occurrence = 0;
            accepted = companion_media_open(++generation);
        }
        if (!strcmp(input, "close\n")) {
            companion_media_close(generation);
            accepted = 1;
        }
        if (!strcmp(input, "end\n")) break;
        int posted = companion_media_step();
        input[strcspn(input, "\n")] = 0;
        printf("%s accepted=%d posted=%d occurrence=%u\n", input, accepted, posted, occurrence);
    }
    companion_media_shutdown();
    return 0;
}

static int claim(const char *root, const char *locator, const char *fixture_path)
{
    struct companion_media_lease lease;
    struct companion_media_staging stage;
    if (!companion_media_claim_begin(root, locator, &lease)) {
        puts("claim=0");
        return 3;
    }
    if (!companion_media_stage(root, &lease, scratch, sizeof(scratch), &stage)) {
        companion_media_claim_end(&lease);
        puts("claim=1 stage=0");
        return 4;
    }
    FILE *fixture = fopen(fixture_path, "rb");
    FILE *staged = fopen(stage.path, "rb");
    unsigned expected = fixture ? (unsigned)fread(image, 1, sizeof(image), fixture) : 0;
    unsigned actual = staged ? (unsigned)fread(scratch, 1, sizeof(scratch), staged) : 0;
    if (fixture) fclose(fixture);
    if (staged) fclose(staged);
    int match = actual == expected && actual != 0 && !memcmp(image, scratch, actual);
    printf("claim=1 stage=1 bytes=%u crc=%08x fixture_match=%d\n", actual, lease.crc, match);
    int cleanup = companion_media_unstage(&stage);
    companion_media_claim_end(&lease);
    return match && cleanup ? 0 : 5;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 4 && !strcmp(argv[1], "producer")) return producer(argv[2], argv[3]);
    if (argc == 5 && !strcmp(argv[1], "claim")) return claim(argv[2], argv[3], argv[4]);
    return 6;
}
