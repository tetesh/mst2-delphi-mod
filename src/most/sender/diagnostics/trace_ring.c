#include "trace_ring.h"
/* WS-042: 512 records x (~54B meta + 256 raw) ~= 160KiB static — under
 * the 256KiB budget. Publication order: fields first, seq last (seq==0
 * means unpublished); seq is a MONOTONIC claim id, so the drain can
 * reconstruct chronological order after wrap and deduplicate a sticky
 * copy against its ring twin. Sticky slots (first record / first
 * failure / terminal) are single-publication and never overwritten. */
struct trace_rec {
    volatile uint32_t seq;
    struct trace_meta m;
    uint16_t original_length;
    uint16_t captured_length;
    uint8_t truncated;
    uint8_t raw[TRC_RAW_MAX];
};
static struct trace_rec g_ring[TRC_RING_MAX];
static volatile unsigned g_next, g_dropped;
static struct trace_rec g_first, g_fail, g_term;
static volatile int g_have_first, g_have_fail, g_have_term;

static void rec_fill(struct trace_rec *e, const struct trace_meta *m,
                     const uint8_t *raw, unsigned olen) {
    e->m = *m;
    e->original_length = (uint16_t)(olen > 0xffffu ? 0xffffu : olen);
    e->truncated = olen > TRC_RAW_MAX;
    unsigned n = olen < TRC_RAW_MAX ? olen : TRC_RAW_MAX;
    e->captured_length = (uint16_t)n;
    if (raw) for (unsigned i = 0; i < n; i++) e->raw[i] = raw[i];
}
static void rec_publish(struct trace_rec *e, uint32_t seq) {
    __sync_synchronize();
    e->seq = seq;
}
/* Wire-error severity is derived from the VALIDATED packet op/payload,
 * not only from the producer's result field — a real CM refusal
 * ({sender,0x20,0x11} op09) arrives with result==0 at the client
 * delivery point, yet must still win the first-failure slot. Pure
 * state records (no envelope) never qualify. */
static int rec_is_failure(const struct trace_meta *m, const uint8_t *raw,
                          unsigned n) {
    if (m->boundary == TRC_BND_ADMIT)
        return m->operation == TRC_ADMIT_DENIED;
    if (!raw && !m->fb && !m->function) return 0;    /* pure state rec */
    if (m->result) return 1;                        /* transport failure */
    if (!raw || n < 21) return 0;
    /* MOST error-class ops on envelope boundaries: 0x09 (method Error,
     * e.g. CM {sender,0x20,0x11} and D6 0xCCE/0xCCF) and 0x0f (property
     * Error, e.g. D6 0x321/0x400/0x402) — production OP_ERR_METH /
     * OP_ERROR_PROP. LOWER_TX reuses m.operation as the bus selector,
     * so the error-class check stays on envelope boundaries only. */
    if (m->boundary >= TRC_BND_SRC && m->boundary <= TRC_BND_D6 &&
        (m->operation == 0x09 || m->operation == 0x0f)) return 1;
    /* F0A/F0B lease completion: op12 result whose payload[0] status byte
     * is nonzero = allocate/deallocate refused (nav_lease_receive's own
     * status semantics). Other F0 funcs (F00 reg, F09 position) use
     * payload[0] differently — never failure evidence. */
    if (m->boundary == TRC_BND_LEASE && m->operation == 0x0c &&
        (m->function == 0xf0a || m->function == 0xf0b) &&
        n > 21 && raw[21] != 0) return 1;
    return 0;
}
static void rec_slot(unsigned c, uint32_t seq, const struct trace_meta *m,
                     const uint8_t *raw, unsigned olen) {
    struct trace_rec *e = &g_ring[c % TRC_RING_MAX];
    e->seq = 0;                            /* withdraw for rewrite */
    rec_fill(e, m, raw, olen);
    rec_publish(e, seq);
}
void trace_put(const struct trace_meta *m, const uint8_t *raw,
               unsigned original_length) {
    if (!m) return;
    unsigned c = __sync_fetch_and_add(&g_next, 1u);
    uint32_t seq = c + 1u;
    if (c >= TRC_RING_MAX) __sync_fetch_and_add(&g_dropped, 1u);
    if (!g_have_first && !__sync_lock_test_and_set(&g_have_first, 1)) {
        rec_fill(&g_first, m, raw, original_length);
        rec_publish(&g_first, seq);
    }
    if (rec_is_failure(m, raw, original_length) &&
        !g_have_fail && !__sync_lock_test_and_set(&g_have_fail, 1)) {
        rec_fill(&g_fail, m, raw, original_length);
        rec_publish(&g_fail, seq);
    }
    rec_slot(c, seq, m, raw, original_length);
}
void trace_terminal(const struct trace_meta *m, const uint8_t *raw,
                    unsigned original_length) {
    /* Terminal claims its own seq and lands in the ring too — the
     * sticky copy and its ring twin share the seq so a decoder can
     * deduplicate them instead of counting the event twice. */
    unsigned c = __sync_fetch_and_add(&g_next, 1u);
    uint32_t seq = c + 1u;
    if (c >= TRC_RING_MAX) __sync_fetch_and_add(&g_dropped, 1u);
    if (!g_have_term && !__sync_lock_test_and_set(&g_have_term, 1)) {
        rec_fill(&g_term, m, raw, original_length);
        rec_publish(&g_term, seq);
    }
    rec_slot(c, seq, m, raw, original_length);
}
unsigned trace_count(void) { return g_next; }
unsigned trace_dropped(void) { return g_dropped; }
static int read_sticky(const struct trace_rec *e, struct trace_meta *m,
                       uint8_t *raw, unsigned *olen, unsigned *orig_len) {
    if (!e->seq) return 0;
    __sync_synchronize();
    *m = e->m;
    unsigned n = e->captured_length;
    for (unsigned i = 0; i < n && i < TRC_RAW_MAX; i++) raw[i] = e->raw[i];
    *olen = n;
    *orig_len = e->original_length;
    return 1;
}
int trace_first_failure(struct trace_meta *m, uint8_t *raw, unsigned *olen,
                        unsigned *orig_len) {
    return read_sticky(&g_fail, m, raw, olen, orig_len);
}
int trace_terminal_rec(struct trace_meta *m, uint8_t *raw, unsigned *olen,
                       unsigned *orig_len) {
    return read_sticky(&g_term, m, raw, olen, orig_len);
}
int trace_rec(unsigned i, struct trace_meta *m, uint8_t *raw, unsigned *olen,
              unsigned *orig_len) {
    if (i >= TRC_RING_MAX || !g_ring[i].seq) return 0;
    __sync_synchronize();
    *m = g_ring[i].m;
    unsigned n = g_ring[i].captured_length;
    for (unsigned j = 0; j < n && j < TRC_RAW_MAX; j++) raw[j] = g_ring[i].raw[j];
    *olen = n;
    *orig_len = g_ring[i].original_length;
    return 1;
}
unsigned trace_seq_of(unsigned i) {
    if (i >= TRC_RING_MAX) return 0;
    return g_ring[i].seq;
}
void trace_reset(void) {
    g_next = g_dropped = 0;
    g_have_first = g_have_fail = g_have_term = 0;
    g_first.seq = g_fail.seq = g_term.seq = 0;
    for (unsigned i = 0; i < TRC_RING_MAX; i++) g_ring[i].seq = 0;
}
/* ---- one-shot dump (explicit little-endian layout) ----
 * header: 'TRC1', u32 count, u32 dropped
 * per record: present u8, seq u32, ms u32, session u64, bnd u8, dir u8,
 *   node u16, fb u8, inst u8, fn u16, op u8, hndl u16, ctx u32, lk u8,
 *   lkd u32, result u8, orig u16, cap u16, trunc u8, raw[cap] */
static int dump_rec(void *ctx, trace_write_fn wr, unsigned present,
                    unsigned seq, const struct trace_meta *m,
                    const uint8_t *raw, unsigned olen, unsigned orig) {
    uint8_t b[64 + TRC_RAW_MAX];
    unsigned q = 0, k;
    b[q++] = (uint8_t)(present ? 1 : 0);
    b[q++] = (uint8_t)seq; b[q++] = (uint8_t)(seq >> 8);
    b[q++] = (uint8_t)(seq >> 16); b[q++] = (uint8_t)(seq >> 24);
    b[q++] = (uint8_t)m->ms; b[q++] = (uint8_t)(m->ms >> 8);
    b[q++] = (uint8_t)(m->ms >> 16); b[q++] = (uint8_t)(m->ms >> 24);
    for (k = 0; k < 8; k++) b[q++] = (uint8_t)(m->session >> (8 * k));
    b[q++] = m->boundary; b[q++] = m->direction;
    b[q++] = (uint8_t)m->node; b[q++] = (uint8_t)(m->node >> 8);
    b[q++] = m->fb; b[q++] = m->instance;
    b[q++] = (uint8_t)m->function; b[q++] = (uint8_t)(m->function >> 8);
    b[q++] = m->operation;
    b[q++] = (uint8_t)m->sender_handle; b[q++] = (uint8_t)(m->sender_handle >> 8);
    for (k = 0; k < 4; k++) b[q++] = (uint8_t)(m->local_context >> (8 * k));
    b[q++] = m->lookup_kind;
    for (k = 0; k < 4; k++) b[q++] = (uint8_t)(m->lookup_destination >> (8 * k));
    b[q++] = m->result;
    b[q++] = (uint8_t)orig; b[q++] = (uint8_t)(orig >> 8);
    b[q++] = (uint8_t)olen; b[q++] = (uint8_t)(olen >> 8);
    b[q++] = (uint8_t)(orig > TRC_RAW_MAX);
    for (k = 0; k < olen && k < TRC_RAW_MAX; k++) b[q++] = raw[k];
    return wr(ctx, b, q) == (long)q ? 0 : -1;
}
int trace_dump(void *ctx, trace_write_fn wr) {
    struct trace_meta m;
    uint8_t raw[TRC_RAW_MAX];
    unsigned olen, orig;
    int present;
    if (!wr) return -1;
    {
        uint8_t h[12];
        unsigned n = trace_count(), d = trace_dropped();
        h[0] = 'T'; h[1] = 'R'; h[2] = 'C'; h[3] = '1';
        for (int i = 0; i < 4; i++) { h[4+i] = (uint8_t)(n >> (8*i)); h[8+i] = (uint8_t)(d >> (8*i)); }
        if (wr(ctx, h, 12) != 12) return -1;
    }
    /* Absent sticky slots still occupy one fixed record (present=0,
     * zeroed meta, cap=0) — the stream must stay aligned for a bounded
     * sequential decoder. Sticky copies are dumped with their REAL
     * claim seq so a decoder can deduplicate them against ring twins. */
    { unsigned char *z = (unsigned char *)&m; for (unsigned i = 0; i < sizeof m; i++) z[i] = 0; }
    olen = orig = 0;
    if ((present = g_fail.seq)) { unsigned s = g_fail.seq;
        present = trace_first_failure(&m, raw, &olen, &orig);
        if (dump_rec(ctx, wr, present, s, &m, raw, olen, orig)) return -1;
    } else if (dump_rec(ctx, wr, 0, 0, &m, raw, 0, 0)) return -1;
    { unsigned char *z = (unsigned char *)&m; for (unsigned i = 0; i < sizeof m; i++) z[i] = 0; }
    olen = orig = 0;
    if ((present = g_term.seq)) { unsigned s = g_term.seq;
        present = trace_terminal_rec(&m, raw, &olen, &orig);
        if (dump_rec(ctx, wr, present, s, &m, raw, olen, orig)) return -1;
    } else if (dump_rec(ctx, wr, 0, 0, &m, raw, 0, 0)) return -1;
    for (unsigned i = 0; i < TRC_RING_MAX; i++) {
        unsigned seq = trace_seq_of(i);
        if (!seq) continue;
        if (!trace_rec(i, &m, raw, &olen, &orig)) continue;
        if (dump_rec(ctx, wr, 1, seq, &m, raw, olen, orig)) return -1;
    }
    return 0;
}

/* ---- bounded publication ---- */
struct pub_w { const struct trace_io *io; int fd; };
static long pub_wr(void *ctx, const void *p, unsigned n) {
    const struct pub_w *w = ctx;
    return w->io->write(w->fd, p, n);
}
static void pub_marker(const struct trace_io *io, const char *err_marker,
                       int stage) {
    if (!err_marker) return;
    int mfd = io->open_w(err_marker);
    if (mfd < 0) return;
    char mb[40]; unsigned n = 0;
    const char *t = "publish-fail stage=";
    while (*t) mb[n++] = *t++;
    mb[n++] = (char)('0' + stage); mb[n++] = '\n';
    io->write(mfd, mb, n);
    io->close(mfd);
}
static int pub_fail(const struct trace_io *io, const char *tmp,
                    const char *final, const char *stale,
                    const char *err_marker, int stage) {
    /* A prior complete final file is never truncated by our failure —
     * it is renamed aside as stale evidence; the partial temp is ours
     * and removed; the marker records the failed stage for collect. */
    if (stale) io->rename(final, stale);       /* no-op if absent */
    io->unlink(tmp);
    pub_marker(io, err_marker, stage);
    return -stage;
}
int trace_publish(const char *tmp, const char *final, const char *stale,
                  const char *err_marker, const struct trace_io *io) {
    struct pub_w w;
    int fd = io->open_w(tmp);
    if (fd < 0) return pub_fail(io, tmp, final, stale, err_marker, 1);
    w.io = io; w.fd = fd;
    if (trace_dump(&w, pub_wr)) {
        /* exactly one close on the dump fd; its result must not mask
         * the primary dump-stage error */
        io->close(fd);
        return pub_fail(io, tmp, final, stale, err_marker, 2);
    }
    if (io->close(fd))
        return pub_fail(io, tmp, final, stale, err_marker, 3);
    if (io->rename(tmp, final))
        return pub_fail(io, tmp, final, stale, err_marker, 4);
    return 0;
}
