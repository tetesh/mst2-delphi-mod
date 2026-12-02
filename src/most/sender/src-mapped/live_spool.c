#include "live_spool.h"

static unsigned long long get_le(const unsigned char *bytes, unsigned count)
{
    unsigned long long value = 0;
    for (unsigned i = 0; i < count; i++)
        value |= (unsigned long long)bytes[i] << (8u * i);
    return value;
}

void live_spool_init(live_spool_t *s, const live_spool_io_t *io,
                     unsigned long long expected_generation)
{
    *s = (live_spool_t){.io = io, .generation = expected_generation,
                        .journal = -1, .data = -1};
}

void live_spool_close(live_spool_t *s)
{
    if (s->data >= 0) s->io->close(s->data, s->io->ctx);
    if (s->journal >= 0) s->io->close(s->journal, s->io->ctx);
    s->data = s->journal = -1;
}

static int record_apply(live_spool_t *s)
{
    const unsigned char *p = s->record;
    unsigned kind = (unsigned)get_le(p + 4, 4);
    unsigned long long gen = get_le(p + 8, 8);
    unsigned long long committed = get_le(p + 16, 8);
    if (p[0] != 'A' || p[1] != 'A' || p[2] != 'T' || p[3] != '1' ||
        !gen || committed > AA_LIVE_CAP_BYTES ||
        (unsigned)committed % PUMP_LIVE_BLOCK_BYTES)
        return PUMP_SOURCE_ERROR;
    if (s->generation && s->generation != gen) return PUMP_SOURCE_CHANGE;
    if (s->terminal) return PUMP_SOURCE_ERROR;
    if (kind == AA_LIVE_COMMIT && committed > s->committed) {
        s->generation = gen;
        s->committed = (unsigned)committed;
        return 1;
    }
    if (kind == AA_LIVE_END && s->committed && committed == s->committed) {
        s->terminal = AA_LIVE_END;
        return 1;
    }
    /* ERROR is terminal even when codec startup produced zero blocks. */
    return PUMP_SOURCE_ERROR;
}

static int open_data(live_spool_t *s)
{
    static const char hex[] = "0123456789abcdef";
    char path[] = AA_LIVE_DATA_PREFIX "0000000000000000" AA_LIVE_DATA_SUFFIX;
    for (unsigned i = 0; i < 16u; i++)
        path[sizeof(AA_LIVE_DATA_PREFIX) - 1u + i] = hex[(s->generation >> (60u - 4u * i)) & 15u];
    return s->io->open_read(path, s->io->ctx);
}

/* The codec only appends. A fresh pathname snapshot checks both revocation
 * and growth, so an unchanged prefix needs no extra EOF read. After reading
 * growth, resnapshot to catch replacement or new records during the read. */
static int journal_refresh(live_spool_t *s)
{
    const unsigned cap = (AA_LIVE_CAP_BYTES / PUMP_LIVE_BLOCK_BYTES + 1u) *
                         AA_LIVE_RECORD_BYTES;
    unsigned char batch[1024];
    for (;;) {
        live_spool_snapshot_t named;
        int rc = s->io->journal_snapshot(-1, &named, s->io->ctx);
        if (rc < 0) return PUMP_SOURCE_ERROR;
        if (!rc || named.device != s->opened.device || named.inode != s->opened.inode ||
            named.bytes < s->journal_read)
            return PUMP_SOURCE_CHANGE;
        if (named.bytes > cap) return PUMP_SOURCE_ERROR;
        if (named.bytes == s->journal_read) break;
        while (s->journal_read < named.bytes) {
            unsigned limit = (unsigned)named.bytes - s->journal_read;
            if (limit > sizeof batch) limit = sizeof batch;
            int n = s->io->read(s->journal, batch, limit, s->io->ctx);
            if (n <= 0 || (unsigned)n > limit) return PUMP_SOURCE_ERROR;
            s->journal_read += (unsigned)n;
            for (unsigned at = 0; at < (unsigned)n; at++) {
                s->record[s->record_used++] = batch[at];
                if (s->record_used != AA_LIVE_RECORD_BYTES) continue;
                rc = record_apply(s);
                if (rc != 1) return rc;
                s->record_used = 0;
            }
        }
    }
    return s->terminal && s->record_used ? PUMP_SOURCE_ERROR : 1;
}

int live_spool_current(void *ctx)
{
    live_spool_t *s = ctx;
    if (s->failure) return s->failure;
    if (s->journal < 0) {
        s->journal = s->io->open_read(AA_LIVE_JOURNAL, s->io->ctx);
        if (s->journal == -1) return PUMP_SOURCE_WAIT;
        if (s->journal < 0 ||
            s->io->journal_snapshot(s->journal, &s->opened, s->io->ctx) != 1)
            return s->failure = PUMP_SOURCE_ERROR;
    }
    int rc = journal_refresh(s);
    if (rc != 1) return s->failure = rc;
    if (!s->committed) return PUMP_SOURCE_WAIT;
    if (s->data < 0) {
        s->data = open_data(s);
        /* A complete COMMIT is published after data creation and write. */
        if (s->data < 0) return s->failure = PUMP_SOURCE_ERROR;
    }
    return 1;
}

int live_spool_read(void *ctx, unsigned char *dst, unsigned limit)
{
    live_spool_t *s = ctx;
    if (s->failure) return s->failure;
    if (s->consumed == s->committed)
        return s->terminal == AA_LIVE_END ? PUMP_SOURCE_END : PUMP_SOURCE_WAIT;
    unsigned remaining = s->committed - s->consumed;
    if (limit > remaining) limit = remaining;
    int n = s->io->read(s->data, dst, limit, s->io->ctx);
    if (n <= 0 || (unsigned)n > limit) return s->failure = PUMP_SOURCE_ERROR;
    s->consumed += (unsigned)n;
    return n;
}
