/* Bind only to the OEM GAL loaded by this QNX process. */
#define _QNX_SOURCE 1
#include "receiver_identity.h"
#include "oem_pins.h"
#include "sha256.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct oem_text_pin {
    const char *symbol;
    uintptr_t rva;
    size_t count;
    uint32_t words[8];
};
#include "oem_checks.inc"

static int same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           a->st_size == b->st_size && a->st_mtime == b->st_mtime &&
           a->st_ctime == b->st_ctime;
}

static int exact_image(const char *name)
{
    if (!name || name[0] != '/') return 0;
    struct stat before, after, named;
    int fd = open(name, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return 0;
    unsigned char buffer[4096];
    char digest[65];
    struct sha sha;
    size_t seen = 0;
    int exact = !fstat(fd, &before) && S_ISREG(before.st_mode) &&
                before.st_size == RECEIVER_SIZE;
    r4_sha_init(&sha);
    while (exact && seen <= RECEIVER_SIZE) {
        ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            exact = count == 0 && seen == RECEIVER_SIZE;
            break;
        }
        seen += (size_t)count;
        r4_sha_update(&sha, buffer, (size_t)count);
    }
    r4_sha_final(&sha, digest);
    exact = exact && seen == RECEIVER_SIZE &&
            !memcmp(digest, RECEIVER_HASH, sizeof(digest)) &&
            !fstat(fd, &after) && !stat(name, &named) &&
            same_file(&before, &after) && same_file(&before, &named);
    int closed = close(fd);
    return exact && !closed;
}

uintptr_t aa_oem_receiver_image(void *library, receiver_lookup lookup)
{
    Dl_info info = {0};
    const struct oem_text_pin *first = oem_text_pins;
    void *fn = lookup(library, first->symbol);
    if (!fn || !dladdr(fn, &info) || !info.dli_fbase ||
        (uintptr_t)info.dli_fbase > UINTPTR_MAX - RECEIVER_MAPPED_END ||
        (uintptr_t)fn != (uintptr_t)info.dli_fbase + first->rva ||
        !exact_image(info.dli_fname))
        return 0;
    return (uintptr_t)info.dli_fbase;
}

int aa_oem_receiver_anchors(void *library, receiver_lookup lookup, uintptr_t bias)
{
    if (!bias) return 0;
    for (size_t i = 0; i < sizeof(oem_text_pins) / sizeof(oem_text_pins[0]); ++i) {
        const struct oem_text_pin *pin = &oem_text_pins[i];
        const void *address = (const void *)(bias + pin->rva);
        if ((pin->symbol && lookup(library, pin->symbol) != address) ||
            memcmp(address, pin->words, pin->count * sizeof(pin->words[0])))
            return 0;
    }
    return 1;
}
