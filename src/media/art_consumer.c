/* WS-033 artwork consumer — implementation (R1 remediation).
 *
 * Changes vs R0:
 *   - CRC and full signature/dimension validation moved OUT of the
 *     callback into art_validate_full() (worker stage) — R5.
 *   - JPEG SOF / PNG IHDR dimension bounds — R6.
 *   - wire_seq field carries the owning type-1 frame serial — R4.
 *   - real locking under ART_LOCK_IMPL (pthread) — R3; the no-op default
 *     is host-test only and NOT a safe production configuration.
 *   - bytes_inflight tracks all owned bytes incl. caller/worker-held — R6.
 */
#include "art_consumer.h"
/* Freestanding (QNX target builds with -nostdlib): declare libc calls
 * explicitly instead of hosted headers.                             */
extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern int   memcmp(const void *, const void *, size_t);
extern void *malloc(size_t);
extern void  free(void *);

void *(*art_alloc)(size_t) = malloc;
void  (*art_free)(void *) = free;

/* Locking — always real, everywhere. GCC/Clang __sync builtins, the same
 * mechanism already deployed on the target in logging/bounded_log.h
 * (aa_log_busy). No pthread ABI dependency, identical on host and QNX
 * freestanding builds.
 *
 * R3#3 — two entry disciplines, because QNX fixed-priority scheduling
 * makes an unbounded busy spin unsafe: a higher-priority waiter can
 * starve the holder on one core.
 *   art_lock_try()  — a SINGLE attempt. Callback-context paths only:
 *                     the AA protocol thread never waits on the lock;
 *                     contention degrades to a dropped artwork item.
 *   art_lock_yield()— try + sched backoff. Non-callback paths (worker,
 *                     attach/detach, stats): the waiter sleeps ~1ms per
 *                     round, so the holder is always runnable — bounded
 *                     by section length, never a busy spin.
 * Statistics are mutated with __sync_fetch_and_add/sub so they are
 * consistent from any context without holding the lock.              */
extern int usleep(unsigned);
static volatile unsigned art_mu_word;
static int  art_lock_try(void)  { return !__sync_lock_test_and_set(&art_mu_word, 1); }
static void art_lock_yield(void){ while (!art_lock_try()) usleep(1000); }
static void art_unlock(void)    { __sync_lock_release(&art_mu_word); }

#define STAT_ADD(f, d) ((void)__sync_fetch_and_add(&(f), (d)))
#define STAT_SUB(f, d) ((void)__sync_fetch_and_sub(&(f), (d)))

/* ---------------------------------------------------------------- state */

static uint32_t cur_session;      /* 0 = no session */
static uint32_t cur_track_gen;    /* 0 = none */
static art_item_t *pending_item;  /* owned, at most one */
static art_stats_t stats;

static void node_free(art_item_t *item);   /* forward */

/* CRC32 (zlib, poly 0xEDB88320) — exported for the service-side file
 * integrity re-check. WORKER stage only inside the adapter.           */
uint32_t art_crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

/* -------------------------------------------------- stage 1: head magic */

art_format_t art_probe_head(const uint8_t *b, uint32_t n)
{
    if (!b || n < 4) return ART_FMT_NONE;
    if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return ART_FMT_JPEG;
    if (n >= 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G' &&
        b[4] == 0x0D && b[5] == 0x0A && b[6] == 0x1A && b[7] == 0x0A)
        return ART_FMT_PNG;
    return ART_FMT_UNKNOWN;
}

/* --------------------------------------------- stage 2: full validation */

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t *p)
    { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
           | ((uint32_t)p[2] << 8) | p[3]; }

/* Walk segments and entropy markers in the accepted input, including
 * additional progressive scans. APP segments may contain embedded JPEGs.
 * Skip them by length so their EOI cannot terminate the main image. */
static art_result_t jpeg_check(const uint8_t *b, uint32_t n)
{
    uint32_t pos = 2;
    unsigned components = 0;
    int scan = 0, saw_scan = 0;
    while (pos < n) {
        if (scan) {
            while (pos < n && b[pos] != 0xff) ++pos;
        } else if (b[pos] != 0xff) {
            return ART_ERR_SIGNATURE;
        }
        while (pos < n && b[pos] == 0xff) ++pos;
        if (pos == n) break;
        unsigned marker = b[pos++];
        if (marker == 0xd9)
            return saw_scan ? ART_OK : components ? ART_ERR_JPEG_SOS : ART_ERR_JPEG_SOF;
        if (marker == 0x01 || (scan && (marker == 0 || (marker >= 0xd0 && marker <= 0xd7))))
            continue;
        if (marker == 0 || marker == 0xd8 || (marker >= 0xd0 && marker <= 0xd7))
            return ART_ERR_SIGNATURE;
        if (n - pos < 2) return ART_ERR_SEGMENT;
        uint32_t seg = be16(b + pos);
        if (seg < 2 || seg > n - pos) return ART_ERR_SEGMENT;
        if (marker >= 0xc0 && marker <= 0xc2) {
            if (seg < 8 || components) return ART_ERR_SEGMENT;
            components = b[pos + 7];
            if (!components || seg != 8 + 3 * components) return ART_ERR_SEGMENT;
            unsigned h = be16(b + pos + 3), w = be16(b + pos + 5);
            if (!w || !h || w > ART_MAX_DIM || h > ART_MAX_DIM || w * h > ART_MAX_PIXELS)
                return ART_ERR_DIMENSIONS;
        } else if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4) {
            return ART_ERR_JPEG_SOF;
        }
        if (marker == 0xda) {
            if (!components) return ART_ERR_JPEG_SOF;
            if (seg < 8 || !b[pos + 2] || b[pos + 2] > components ||
                seg != 6u + 2u * b[pos + 2]) return ART_ERR_SEGMENT;
            saw_scan = 1;
        }
        scan = marker == 0xda || (scan && marker == 0xdc);
        pos += seg;
    }
    return saw_scan ? ART_ERR_JPEG_EOI : components ? ART_ERR_JPEG_SOS : ART_ERR_JPEG_SOF;
}

/* PNG: signature + first chunk must be IHDR (len 13) with bounded dims,
 * valid depth/colour/compression/filter/interlace, then IEND trailer. */
static art_result_t png_dims(const uint8_t *b, uint32_t n,
                             uint32_t *w, uint32_t *h)
{
    static const uint8_t sig[8] = {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A};
    static const uint8_t iend[8] = {0,0,0,0,'I','E','N','D'};
    if (n < 33) return ART_ERR_TRUNCATED;
    if (memcmp(b, sig, 8)) return ART_ERR_SIGNATURE;
    if (be32(b + 8) != 13 || memcmp(b + 12, "IHDR", 4))
        return ART_ERR_MALFORMED;
    *w = be32(b + 16); *h = be32(b + 20);
    uint8_t depth = b[24], color = b[25];
    if (!*w || !*h || *w > ART_MAX_DIM || *h > ART_MAX_DIM ||
        (uint64_t)(*w) * *h > ART_MAX_PIXELS)
        return ART_ERR_DIMENSIONS;
    if (!(depth == 1 || depth == 2 || depth == 4 || depth == 8 ||
          depth == 16))
        return ART_ERR_MALFORMED;
    if (!(color == 0 || color == 2 || color == 3 || color == 4 ||
          color == 6))
        return ART_ERR_MALFORMED;
    if (b[26] != 0 || b[27] != 0 || b[28] > 1)
        return ART_ERR_MALFORMED;
    /* IEND trailer within last 13 bytes */
    if (memcmp(b + n - 12, iend, 8) && memcmp(b + n - 13, iend, 8))
        return ART_ERR_PNG_IEND;
    return ART_OK;
}

/* Shared buffer validation: head magic + trailer + dimension bounds.
 * Used by the adapter worker (pre-publish) and the service (post-read).
 * Returns ART_OK and the detected format, or an error code.           */
art_result_t art_check_image(const uint8_t *b, uint32_t len,
                             art_format_t *fmt_out)
{
    if (!len) return ART_ERR_ABSENT;
    if (len > ART_MAX_INPUT_BYTES) return ART_ERR_OVERSIZE;
    art_format_t f = art_probe_head(b, len);
    uint32_t w = 0, h = 0;
    art_result_t r;
    if (f == ART_FMT_JPEG) r = jpeg_check(b, len);
    else if (f == ART_FMT_PNG)  r = png_dims(b, len, &w, &h);
    else return ART_ERR_SIGNATURE;
    if (r == ART_OK && fmt_out) *fmt_out = f;
    return r;
}

art_result_t art_check_publishable(const uint8_t *b, uint32_t n, art_format_t *fmt_out)
{
    art_format_t format;
    art_result_t result = art_check_image(b, n, &format);
    if (result != ART_OK) return result;
    if (format == ART_FMT_PNG) {
        unsigned offset = 8;
        int ended = 0;
        while (n - offset >= 12) {
            uint32_t len = be32(b + offset);
            if (len > n - offset - 12) return ART_ERR_SEGMENT;
            if (art_crc32(b + offset + 4, len + 4) != be32(b + offset + 8 + len))
                return ART_ERR_PNG_CRC;
            ended = !memcmp(b + offset + 4, "IEND", 4) && !len;
            offset += len + 12;
            if (ended) break;
        }
        if (!ended || offset != n) return ART_ERR_PNG_IEND;
    }
    if (fmt_out) *fmt_out = format;
    return ART_OK;
}

art_result_t art_validate_full(art_item_t *it)
{
    if (!it || !it->bytes) { STAT_ADD(stats.rejected_malformed, 1); return ART_ERR_MALFORMED; }
    art_result_t r = art_check_image(it->bytes, it->len, 0);
    if (r != ART_OK) {
        if (r == ART_ERR_SIGNATURE)  STAT_ADD(stats.rejected_signature, 1);
        if (r == ART_ERR_DIMENSIONS) STAT_ADD(stats.rejected_dimensions, 1);
        if (r == ART_ERR_TRUNCATED || r == ART_ERR_SEGMENT || r == ART_ERR_JPEG_SOF ||
            r == ART_ERR_JPEG_SOS || r == ART_ERR_JPEG_EOI || r == ART_ERR_PNG_IEND)
            STAT_ADD(stats.rejected_truncated, 1);
        return r;
    }
    it->crc32 = art_crc32(it->bytes, it->len);  /* digest AFTER validation */
    return ART_OK;
}

/* ---------------------------------------------------------- extraction */

/* Test seam: on the 32-bit QNX target the +4 word IS the data pointer.
 * On a 64-bit host a real pointer cannot fit the 32-bit object word, so
 * test builds compile with -DART_TEST_PTR and store a token resolved
 * through art_test_ptr(). All validation logic is identical either way.  */
#ifdef ART_TEST_PTR
extern const uint8_t *art_test_ptr(uint32_t v);
#define art_ss_dataptr(v) art_test_ptr(v)
#else
#define art_ss_dataptr(v) ((const uint8_t *)(uintptr_t)(v))
#endif

static const uint8_t *ss_data(const uint32_t *w, uint32_t len, uint32_t cap)
{
    if (cap <= ART_INLINE_CAP)
        return len ? (const uint8_t *)(w + 1) : 0;   /* inline bytes at +4 */
    return art_ss_dataptr(w[1]);                     /* heap pointer at +4 */
}

art_result_t art_extract(const void *str_obj,
                         uint32_t session, uint32_t track_gen,
                         art_item_t *out)
{
    const uint32_t *w = (const uint32_t *)str_obj;
    uint32_t len, cap;
    const uint8_t *data;

    if (!w || !out) { STAT_ADD(stats.rejected_malformed, 1); return ART_ERR_MALFORMED; }
    memset(out, 0, sizeof(*out));

    len = w[5];   /* +20 */
    cap = w[6];   /* +24 */

    /* Structural validation — mirrors the original layout exactly:
     *   - cap < len is impossible
     *   - inline mode (cap<=15) implies len<=15
     *   - heap mode (cap>15) implies a non-NULL data pointer at +4         */
    if (cap < len || (cap <= ART_INLINE_CAP && len > ART_INLINE_CAP)) {
        STAT_ADD(stats.rejected_malformed, 1);
        return ART_ERR_MALFORMED;
    }
    if (len == 0) {
        STAT_ADD(stats.rejected_absent, 1);
        return ART_ERR_ABSENT;   /* absent vs explicit-empty: see header */
    }
    if (len > ART_MAX_INPUT_BYTES) {
        STAT_ADD(stats.rejected_oversize, 1);
        return ART_ERR_OVERSIZE;
    }

    data = ss_data(w, len, cap);
    if (!data) { STAT_ADD(stats.rejected_malformed, 1); return ART_ERR_MALFORMED; }

    /* Head-magic gate ONLY (<=8B reads) — the cheap callback-stage filter.
     * Full trailer/dims/CRC validation is worker-side (art_validate_full). */
    art_format_t fmt = art_probe_head(data, len);
    if (fmt != ART_FMT_JPEG && fmt != ART_FMT_PNG) {
        STAT_ADD(stats.rejected_signature, 1);
        return ART_ERR_SIGNATURE;
    }

    /* Owned copy — allocation failure must not disturb text path */
    uint8_t *copy = (uint8_t *)art_alloc(len);
    if (!copy) { STAT_ADD(stats.rejected_alloc, 1); return ART_ERR_ALLOC; }
    memcpy(copy, data, len);

    out->bytes = copy;
    out->len = len;
    out->format = fmt;
    out->source = cap <= ART_INLINE_CAP ? ART_SRC_INLINE : ART_SRC_HEAP;
    out->session = session;
    out->track_gen = track_gen;     /* committed occurrence serial */
    out->occ_rev = 0;               /* caller fills before offer */
    out->text_hash = 0;             /* caller fills (consistency) */
    out->kind = ART_KIND_ART;
    STAT_ADD(stats.extracted_ok, 1);
    STAT_ADD(stats.bytes_inflight, len);
    return ART_OK;
}

/* ------------------------------------------------------------ lifecycle */

void art_session_open(uint32_t session)
{
    art_lock_yield();                     /* non-callback context */
    cur_session = session;
    cur_track_gen = 0;
    if (pending_item) { STAT_SUB(stats.bytes_stored, pending_item->len);
                        node_free(pending_item); pending_item = 0; }
    art_unlock();
}

void art_session_close(void)
{
    art_lock_yield();                     /* non-callback context */
    cur_session = 0;
    cur_track_gen = 0;
    if (pending_item) { STAT_SUB(stats.bytes_stored, pending_item->len);
                        node_free(pending_item); pending_item = 0; }
    art_unlock();
}

/* Occurrence identity: the caller supplies the committed occurrence
 * serial (wire serial of the type-1 frame that committed this track's
 * text). Repeated callbacks for the same occurrence (text republish /
 * transport replay) do NOT invalidate an in-flight item.            */
/* R3#3: this is callback context — ONE lock attempt. On contention the
 * occurrence is not committed and 0 is returned; the caller treats it
 * like a rejection and the next metadata callback retries. The AA
 * protocol thread never waits on the worker.                        */
uint32_t art_track_identity(uint32_t session, uint32_t identity)
{
    if (!art_lock_try())
        return 0;                     /* lock busy → degrade, no wait  */
    if (session != cur_session || !identity) {
        art_unlock();
        return 0;
    }
    if (identity != cur_track_gen) {
        cur_track_gen = identity;
        if (pending_item) {           /* stale pending never executes */
            STAT_SUB(stats.bytes_stored, pending_item->len);
            STAT_ADD(stats.stale_dropped, 1);
            node_free(pending_item);
            pending_item = 0;
        }
    }
    uint32_t g = cur_track_gen;
    art_unlock();
    return g;
}

/* ------------------------------------------------------- worker queue */

/* R3#3: callback context — ONE lock attempt. On contention the item is
 * refused (0) and the caller drops it; artwork is best-effort and the
 * AA protocol thread must never spin waiting on the worker.         */
int art_offer_pending(art_item_t *item)
{
    /* control items (kind==INVALID) legitimately carry no bytes */
    if (!item || (item->kind == ART_KIND_ART && !item->bytes)) return 0;
    art_item_t *node = (art_item_t *)art_alloc(sizeof(*node));
    if (!node) return 0;         /* caller keeps bytes — degrades art only */
    *node = *item;
    if (!art_lock_try()) {
        /* R4: node is a SHALLOW copy — freeing it via node_free would
         * free the caller's bytes too; the caller still owns them and
         * will art_item_clear() on refusal. Free the node struct only. */
        art_free(node);
        return 0;
    }
    if (pending_item) {   /* newer pending supersedes stale pending */
        STAT_SUB(stats.bytes_stored, pending_item->len);
        STAT_ADD(stats.stale_dropped, 1);
        node_free(pending_item);
    }
    pending_item = node;
    STAT_ADD(stats.offered, 1);
    STAT_ADD(stats.bytes_stored, node->len);
    art_unlock();
    return 1;
}

void art_item_forget(art_item_t *item)
{
    if (item) { item->bytes = 0; item->len = 0; }
}

void art_item_clear(art_item_t *item)
{
    if (!item) return;
    if (item->bytes) {
        STAT_SUB(stats.bytes_inflight, item->len);
        art_free(item->bytes);
        item->bytes = 0;
        item->len = 0;
    }
}

/* Worker context — yield-lock is safe (the waiter sleeps, holder runs). */
art_item_t *art_take_active(void)
{
    art_lock_yield();
    art_item_t *it = pending_item;
    pending_item = 0;
    if (it) { STAT_ADD(stats.taken, 1); STAT_SUB(stats.bytes_stored, it->len); }
    art_unlock();
    return it;
}

int art_item_is_current(const art_item_t *it)
{
    if (!it) return 0;
    art_lock_yield();
    int ok = it->session == cur_session &&
             it->track_gen == cur_track_gen &&
             cur_session != 0 && cur_track_gen != 0;
    art_unlock();
    return ok;
}

/* Internal node free — adjusts bytes_inflight atomically; bytes_stored is
 * adjusted by the CALLER (offer+ / take- / drop-). */
static void node_free(art_item_t *item)
{
    if (!item) return;
    if (item->bytes) { STAT_SUB(stats.bytes_inflight, item->len); art_free(item->bytes); }
    art_free(item);
}

void art_item_release(art_item_t *item)
{
    /* Worker-taken items were already removed from pending and their bytes
     * subtracted from bytes_stored at take time — plain free here.       */
    node_free(item);
}

void art_stats(art_stats_t *out)
{
    art_lock_yield();                     /* diagnostic context */
    if (out) *out = stats;
    art_unlock();
}

/* R3#3 test seam: a helper thread can hold the lock for `ms` to prove
 * the callback paths (art_track_identity/art_offer_pending) return
 * without waiting. Test builds only (-DART_TEST_SAL).               */
#ifdef ART_TEST_SAL
void art_test_hold_consumer_lock(unsigned ms)
{
    art_lock_yield();
    usleep(ms * 1000);
    art_unlock();
}
/* R4 deterministic contention seams — hold the consumer lock from the
 * test thread itself (no timing), then exercise offer/callback paths. */
void art_test_consumer_lock_acquire(void) { art_lock_yield(); }
void art_test_consumer_lock_release(void) { art_unlock(); }
#endif
