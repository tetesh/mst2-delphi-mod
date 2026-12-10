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
/* Called by the single owner worker after validating the existing controller
 * and allocator ledgers. release_acked is never inferred from this channel. */
int cmown_service(const struct cmoc_record *request, int release_acked,
                 struct cmoc_record *response);
int cmown_close(const struct cmoc_record *identity);
void cmown_deactivate(void);
#endif
