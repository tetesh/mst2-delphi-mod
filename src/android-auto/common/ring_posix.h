#ifndef AA_RING_POSIX_H
#define AA_RING_POSIX_H

#include "bounded_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

struct aa_ring_mapping {
    struct aa_ring *ring;
    size_t length;
};

#define AA_RING_MAPPING_INIT {0, 0}

/* Returns 0 on success, -1 with errno on failure. POSIX adapter opens fixed regular
 * paths with strict 0600 permissions and matching uid. Input and output data
 * files are never replaced by any attach or generation transition. */
int aa_ring_create(struct aa_ring_mapping *mapping, const char *path, uint64_t boot,
                   uint32_t slots, uint32_t max_payload);
int aa_ring_attach(struct aa_ring_mapping *mapping, const char *path, uint64_t boot,
                   uint32_t slots, uint32_t max_payload);
void aa_ring_detach(struct aa_ring_mapping *mapping);

/* ESRCH is the only negative liveness result; operation errors fail closed. */
int aa_ring_producer_alive(uint32_t producer_pid);
uint32_t aa_ring_now_ms(void);

/* Exact opt-in value format is 16 lowercase hex digits without leading syntax.
 * The boot receipt on disk contains the same 16 bytes and one newline. */
int aa_ring_read_boot(const char *path, uint64_t *boot);

#ifdef __cplusplus
}
#endif
#endif
