#ifndef LIVE_SPOOL_H
#define LIVE_SPOOL_H

#include "pump_core.h"

#define AA_LIVE_JOURNAL "/dev/shmem/aa-live-ts.journal"
#define AA_LIVE_DATA_PREFIX "/dev/shmem/aa-live-ts-"
#define AA_LIVE_DATA_SUFFIX ".bin"
#define AA_LIVE_RECORD_BYTES 32u
#define AA_LIVE_CAP_BYTES (24u * 1024u * 1024u)
#define AA_LIVE_COMMIT 1u
#define AA_LIVE_END 2u
#define AA_LIVE_ERROR 3u

typedef struct {
    unsigned long long device, inode, bytes;
} live_spool_snapshot_t;

typedef struct {
    /* open returns -1 for absent, -2 for error, or a nonnegative handle. */
    int (*open_read)(const char *path, void *ctx);
    /* read returns positive size, 0 for no bytes yet, or negative on error. */
    int (*read)(int fd, unsigned char *dst, unsigned limit, void *ctx);
    void (*close)(int fd, void *ctx);
    void *ctx;
    /* Check the named journal (fd == -1) or an open handle. Returns
     * 1 for a regular journal, 0 if absent, and -1 for other errors. */
    int (*journal_snapshot)(int fd, live_spool_snapshot_t *out, void *ctx);
} live_spool_io_t;

typedef struct {
    const live_spool_io_t *io;
    unsigned long long generation;
    live_spool_snapshot_t opened;
    unsigned journal_read, committed, consumed, record_used, terminal;
    int journal, data, failure;
    unsigned char record[AA_LIVE_RECORD_BYTES];
} live_spool_t;

void live_spool_init(live_spool_t *spool, const live_spool_io_t *io,
                     unsigned long long expected_generation);
void live_spool_close(live_spool_t *spool);
int live_spool_current(void *ctx);
/* Read only after live_spool_current has returned 1. */
int live_spool_read(void *ctx, unsigned char *dst, unsigned limit);

#endif
