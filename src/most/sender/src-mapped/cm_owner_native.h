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
enum cmown_result {
    CMOWN_REFUSED = -1,
    CMOWN_BUSY = 0,       /* Mutex contention before the requested operation. */
    CMOWN_DONE = 1,
    CMOWN_NOTICE = 2,    /* Refresh produced a release-only response. */
    CMOWN_WAITING = 3    /* A prerequisite is absent; no uncertain call to repeat. */
};
enum cmown_result cmown_install(const struct cmown_diag_io *diag);
int cmown_installed(void);
enum cmown_result cmown_prepare(uint32_t *epoch);
enum cmown_result cmown_bind(const struct cmoc_record *identity);
/* Arm before the first F0A. Refresh returns DONE for the original epoch or
 * NOTICE for a response on the release-only channel. */
enum cmown_result cmown_watch(const struct cmoc_record *identity, uint32_t epoch, uint32_t registrations);
enum cmown_result cmown_refresh(const struct cmoc_record *identity, struct cmoc_record *out);
/* Called by the single owner worker after validating the existing controller
 * and allocator ledgers. release_acked is never inferred from this channel. */
enum cmown_result cmown_service(const struct cmoc_record *request, int release_acked,
                               struct cmoc_record *response);
/* Close a PREPARE without a graph. No outstanding native allocation
 * may cross this barrier. The controller checks the wire ledgers first. */
enum cmown_result cmown_disarm(const struct cmoc_record *id);
/* Prove and drop an empty watch after the controller fences TX and checks
 * the mutation ledger. expected_epoch is the server-side PREPARE epoch. */
enum cmown_result cmown_cancel_empty(const struct cmoc_record *id,
                                    uint32_t expected_epoch, int armed);
/* Observe a processed F0A when its reply is missing and no graph was built.
 * submitted_handle is UINT32_MAX until an exact old F0B is submitted. */
enum cmown_result cmown_cancel_allocation(const struct cmoc_record *id, uint32_t submitted_handle,
                                         struct cmoc_record *out);
/* Finish an exact old graph after original CM completion and release of its
 * native allocator pair. The controller supplies the actual F0B ledger. */
enum cmown_result cmown_cancel_graph(const struct cmoc_record *id,
                                    int release_submitted, int release_acked,
                                    unsigned *permission);
enum cmown_result cmown_close(const struct cmoc_record *identity);
enum cmown_result cmown_deactivate(void);
#endif
