#define _POSIX_C_SOURCE 200809L
#include "guidance_transport.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static const struct timespec pause = {0, 1000000};

static void wait_claim(const char *directory, uint64_t boot, int held)
{
    char path[256];
    int n = snprintf(path, sizeof path, "%s/aa-companion-guidance-%016llx.history.owner",
                     directory, (unsigned long long)boot);
    assert(n > 0 && (size_t)n < sizeof path);
    for (unsigned attempt = 0; attempt < 3000; ++attempt) {
        struct stat info;
        if ((!stat(path, &info)) == held) return;
        nanosleep(&pause, NULL);
    }
    fprintf(stderr, "history claim did not reach held=%d\n", held);
    abort();
}

static void offer(struct cg_transport *transport, uint64_t generation, unsigned kind,
                  const void *body, unsigned size)
{
    for (unsigned attempt = 0; attempt < 1000; ++attempt) {
        if (cg_transport_sink(transport, generation, 9, kind, body, size))
            return;
        assert(!cg_transport_failed(transport));
        nanosleep(&pause, NULL);
    }
    fprintf(stderr, "fixture did not enqueue %04x\n", kind);
    abort();
}

static void dump(const char *directory, uint64_t boot)
{
    const char *suffixes[] = {".history", ".history.status"};
    for (unsigned i = 0; i < sizeof suffixes / sizeof suffixes[0]; ++i) {
        char path[256];
        int n = snprintf(path, sizeof path, "%s/aa-companion-guidance-%016llx%s",
                         directory, (unsigned long long)boot, suffixes[i]);
        assert(n > 0 && (size_t)n < sizeof path);
        FILE *file = fopen(path, "rb");
        assert(file);
        printf("GUIDANCE_HISTORY_DUMP %s ", suffixes[i]);
        unsigned count = 0;
        int byte;
        while ((byte = fgetc(file)) != EOF) {
            assert(++count <= 16384);
            printf("%02x", (unsigned)byte);
        }
        assert(!ferror(file));
        fclose(file);
        putchar('\n');
    }
}

int main(int argc, char **argv)
{
    int dump_output = argc == 6 && !strcmp(argv[5], "--dump");
    if (argc != 5 && !dump_output) {
        fprintf(stderr, "usage: guidance-history-fixture DIRECTORY BOOT OPEN_KIND INPUT [--dump]\n");
        return 2;
    }
    uint64_t boot = strtoull(argv[2], NULL, 16);
    unsigned open_kind = (unsigned)strtoul(argv[3], NULL, 10);
    FILE *input = fopen(argv[4], "rb");
    assert(input);
    struct cg_transport *transport = cg_transport_open(argv[1], boot);
    assert(transport);
    assert(!cg_transport_open(argv[1], boot));
    wait_claim(argv[1], boot, 1);
    uint64_t generation = cg_transport_generation_floor(transport) + 1;
    offer(transport, generation, open_kind, NULL, 0);
    unsigned count = 0;
    for (;;) {
        unsigned char header[4], body[CG_TRANSPORT_BODY];
        size_t bytes = fread(header, 1, sizeof header, input);
        if (!bytes) {
            assert(feof(input));
            break;
        }
        assert(bytes == sizeof header);
        unsigned kind = (unsigned)header[0] << 8 | header[1];
        unsigned size = (unsigned)header[2] << 8 | header[3];
        assert(size <= sizeof body);
        assert(fread(body, 1, size, input) == size);
        offer(transport, generation, kind, body, size);
        ++count;
        nanosleep(&pause, NULL);
    }
    fclose(input);
    offer(transport, generation, 2, NULL, 0);
    assert(cg_transport_close(transport));
    wait_claim(argv[1], boot, 0);
    printf("GUIDANCE_HISTORY_FIXTURE generation=%llu messages=%u\n",
           (unsigned long long)generation, count);
    if (dump_output)
        dump(argv[1], boot);
    return 0;
}
