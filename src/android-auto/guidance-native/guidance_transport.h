#ifndef COMPANION_GUIDANCE_TRANSPORT_H
#define COMPANION_GUIDANCE_TRANSPORT_H
#include <stdint.h>
#include <stddef.h>
#define CG_TRANSPORT_BODY 8192u
#define CG_TRANSPORT_HEADER 44u
#define CG_TRANSPORT_STRIDE 8240u
#define CG_TRANSPORT_SLOTS 8u
struct cg_transport;
/* Flat /dev/shmem or an existing private fixture directory. A kernel
 * O_EXCL claim selects one writer per boot. Valid same-boot claims left by
 * dead processes can be reclaimed under a separate exclusive guard.
 * Quiesce callbacks before close. File I/O and joins never run in the sink. */
struct cg_transport *cg_transport_open(const char *directory, uint64_t boot);
uint64_t cg_transport_generation_floor(struct cg_transport *transport);
int cg_transport_sink(void *opaque, uint64_t generation, unsigned channel,
                      unsigned kind, const void *body, size_t size);
int cg_transport_close(struct cg_transport *transport);
int cg_transport_failed(struct cg_transport *transport);
#endif
