#ifndef AA_CM_OWNER_NATIVE_H
#define AA_CM_OWNER_NATIVE_H
#include "cm_owner_protocol.h"

#define CMOWN_STATE_BYTES 596u
/* Callback functions must be bounded and nonblocking. State is a synchronous
 * copy of the exact native window; NM fields are diagnostic, not a CM proof. */
struct cmown_diag_io {
    void (*state)(unsigned reason, unsigned origin, unsigned epoch,
                  unsigned serial, const unsigned char *bytes);
    void (*config)(unsigned phase, unsigned caller, const unsigned char *payload,
                   unsigned length, const unsigned char *bytes);
};
int cmown_install(const struct cmown_diag_io *diag);
int cmown_installed(void);
/* 1=ready, 0=not ready/busy, -1=unowned active source or pin failure. */
int cmown_prepare(uint32_t *epoch);
int cmown_bind(const struct cmoc_record *identity);
/* Arm before the first F0A. Refresh returns 1 for the original epoch,
 * 2 for a response on the release-only channel, 0 when a lock is busy
 * and -1 for a permanent identity or observation fault. */
int cmown_watch(const struct cmoc_record *identity, uint32_t epoch, uint32_t registrations);
int cmown_refresh(const struct cmoc_record *identity, struct cmoc_record *out);
/* Called by the single owner worker after validating the existing controller
 * and allocator ledgers. release_acked is never inferred from this channel. */
int cmown_service(const struct cmoc_record *request, int release_acked,
                 struct cmoc_record *response);
/* Close a PREPARE without a graph. No outstanding native allocation
 * may cross this barrier. The controller checks the wire ledgers first. */
int cmown_disarm(const struct cmoc_record *id);
int cmown_close(const struct cmoc_record *identity);
void cmown_deactivate(void);
#endif
