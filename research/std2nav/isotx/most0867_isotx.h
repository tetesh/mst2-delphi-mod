#ifndef MOST0867_ISOTX_H
#define MOST0867_ISOTX_H

#include <stdint.h>

typedef int (*most0867_grant_is_current)(void *context, uint32_t generation);

struct most0867_isotx {
    int fd;
    int fault;
    int cleanup_unknown;
    uint32_t generation;
    most0867_grant_is_current grant_is_current;
    void *context;
};

#define MOST0867_ISOTX_INIT { .fd = -1 }

/* One serialized caller for each sink. The controller supplies an AA grant
 * only after it has verified release of the outgoing source and acquired the
 * new allocation. It retains that allocation until this writer has drained
 * and closed. The callback returns exactly 1 for the current grant and an
 * allowed data path. Grant revocation stops new writes and may leave an
 * already-entered write in flight. Opening isoTX does not acquire MOST.
 */
int most0867_isotx_open(struct most0867_isotx *sink, uint32_t generation,
                        most0867_grant_is_current grant_is_current, void *context);

/* Uses the pump_core write callback ABI. permanent_media needs an adapter
 * for its context-first ABI and the existing asynchronous completion fence.
 * 1 = complete server write, 0 = retryable zero-byte write, -1 = terminal.
 * Completion here measures TransportServer ingress, not lower TX or delivery.
 */
int most0867_isotx_submit(const void *data, unsigned short length, void *context);

/* Call after all submits have returned and before releasing the AA grant.
 * The controller separately verifies Most/INIC drain, disconnect and cleanup.
 * A failed close leaves this instance quarantined.
 */
int most0867_isotx_close(struct most0867_isotx *sink);

#endif
