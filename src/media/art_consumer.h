/* WS-033 artwork consumer — input contract (R1 remediation).
 *
 * Provenance: libautoreceiver.so.1 sha256
 * e14aa58d7867955d968d291fd43b941223fb5072ca7184d8885ef40f2323c92d
 * (anchors: collaboration/windsurf/aa-artwork-metadata-contract/anchors.json)
 *   - field4/tag0x22 parsed by WireFormatLite::ReadBytes  @0xe8ea0
 *   - handler copies to callback struct+84 via assign()   @0x7db18
 *   - Dinkumware Ss layout: +4 data/inline, +20 len, +24 cap; cap==15 inline
 *   - destructor frees 5 string buffers after callback returns
 *
 * Two-stage validation split (R5/R6):
 *   callback: structural + head-magic + copy + offer  (bounded, no scan)
 *   worker:   art_validate_full — trailer + dimensions + CRC32 digest
 */
#ifndef ART_CONSUMER_H
#define ART_CONSUMER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tunables */
#define ART_MAX_INPUT_BYTES   524288u   /* 512 KiB input ceiling */
#define ART_INLINE_CAP        15u       /* Dinkumware inline capacity */
#define ART_MAX_DIM           2048u     /* width/height pixel bound */
#define ART_MAX_PIXELS        8388608u  /* 8 MPixel total bound */

typedef enum {
    ART_FMT_NONE = 0,   /* absent/empty input */
    ART_FMT_JPEG = 1,
    ART_FMT_PNG  = 2,
    ART_FMT_UNKNOWN = 3 /* non-empty but unrecognized head magic */
} art_format_t;

typedef enum {
    ART_OK = 0,
    ART_ERR_ABSENT,       /* len==0 */
    ART_ERR_OVERSIZE,     /* len > ceiling */
    ART_ERR_MALFORMED,    /* len/cap/ptr inconsistent */
    ART_ERR_ALLOC,        /* owned copy allocation failed */
    ART_ERR_SIGNATURE,    /* head magic / trailer mismatch */
    ART_ERR_DIMENSIONS,   /* parsed dims outside bounds or unparseable */
    ART_ERR_TRUNCATED,    /* structure cut off inside the payload */
    ART_ERR_SEGMENT,
    ART_ERR_JPEG_SOF,
    ART_ERR_JPEG_SOS,
    ART_ERR_JPEG_EOI,
    ART_ERR_PNG_IEND,
    ART_ERR_PNG_CRC
} art_result_t;

typedef enum {
    ART_SRC_INLINE,       /* short inline string (cap<=15) */
    ART_SRC_HEAP          /* heap-backed string */
} art_source_t;

/* Frame kinds carried on the wire (also used as item->kind). */
#define ART_KIND_ART      3   /* artwork file announcement              */
#define ART_KIND_INVALID  4   /* explicit cover invalidation            */

/* One owned artwork/control item. `bytes` ownership: caller until offer,
 * consumer while queued, worker after take. NULL bytes = control item
 * (kind==ART_KIND_INVALID) — no payload.
 *   track_gen = committed occurrence serial — the wire serial of the
 *               type-1 frame that committed this track's text identity
 *               (republished identical text keeps the same occurrence).
 *   occ_rev   = sender-global artwork revision (monotonic per session,
 *               covers both ART and INVALID — ordering is preserved).
 *   text_hash = title+artist hash — consistency check only, NOT identity. */
typedef struct {
    uint8_t        *bytes;
    uint32_t        len;
    uint32_t        crc32;     /* computed by worker validation, not callback */
    art_format_t    format;
    art_source_t    source;
    uint32_t        session;   /* AA connection generation */
    uint32_t        track_gen; /* committed occurrence serial            */
    uint32_t        occ_rev;   /* artwork/control revision               */
    uint32_t        text_hash; /* consistency check (not identity)       */
    uint8_t         kind;      /* ART_KIND_ART / ART_KIND_INVALID        */
} art_item_t;

/* --- session/lifecycle ------------------------------------------------- */

void     art_session_open(uint32_t session);
void     art_session_close(void);
/* Register the committed track-occurrence serial (the wire serial of the
 * type-1 frame that committed the current track). A different serial =
 * new occurrence → stale pending work is dropped; same serial (transport
 * replay of identical text) is a no-op and keeps artwork valid.
 * 0 = rejected. */
uint32_t art_track_identity(uint32_t session, uint32_t occ_serial);

/* --- stage 1: callback extraction (cheap, bounded) --------------------- */

/* Head-magic probe only: FFD8FF or PNG 8-byte signature. <=8 reads. */
art_format_t art_probe_head(const uint8_t *bytes, uint32_t len);

/* Structural validation + head magic + owned copy. No full-payload scan,
 * no CRC — those are worker work. ART_ERR_ABSENT covers absent AND
 * explicit-empty (indistinguishable at this boundary). */
art_result_t art_extract(const void *str_obj,
                         uint32_t session, uint32_t track_gen,
                         art_item_t *out);

/* --- stage 2: worker validation (full, runs off the callback) ---------- */

/* Complete check on the owned copy: signature+trailer, container-specific
 * dimension bounds (JPEG SOF0/1/2 within the accepted input; PNG IHDR),
 * then computes it->crc32. Signature classification stays distinct from
 * dimension validation — ART_FMT_* is still just a magic classifier.   */
art_result_t art_validate_full(art_item_t *it);

/* Shared buffer validation for the service side: head magic + trailer +
 * dimension bounds on an already-owned buffer. Returns ART_OK and the
 * format, or an error. The CRC32 helper is for file-integrity checks. */
art_result_t art_check_image(const uint8_t *b, uint32_t len,
                             art_format_t *fmt_out);
/* Publication also requires valid CRCs for every PNG chunk. */
art_result_t art_check_publishable(const uint8_t *b, uint32_t len,
                                   art_format_t *fmt_out);
uint32_t     art_crc32(const uint8_t *p, uint32_t n);

/* --- worker handoff (1 active + 1 pending) ------------------------------ */

/* Shallow-copies the item into an internal node; bytes ownership moves to
 * the consumer on success — caller then uses art_item_forget(). On
 * failure (alloc) caller keeps bytes. */
int art_offer_pending(art_item_t *item);

void art_item_forget(art_item_t *item);   /* post-offer: bytes moved     */
void art_item_clear(art_item_t *item);    /* caller-owned bytes free     */

/* Pop pending → worker-owned item (consumer drops all references).
 * NULL if empty. Caller must art_item_release() it. */
art_item_t *art_take_active(void);

/* True while item still matches live session+track generation. */
int art_item_is_current(const art_item_t *item);

/* Free a worker-taken item (bytes + struct). Safe on NULL. */
void art_item_release(art_item_t *item);

/* --- diagnostics -------------------------------------------------------- */
typedef struct {
    uint32_t extracted_ok;
    uint32_t rejected_absent, rejected_oversize, rejected_malformed,
             rejected_alloc, rejected_signature, rejected_dimensions,
             rejected_truncated;
    uint32_t offered, superseded, taken, stale_dropped;
    uint32_t bytes_stored;    /* pending-owned bytes */
    uint32_t bytes_inflight;  /* ALL owned bytes (caller+pending+worker) */
} art_stats_t;
void art_stats(art_stats_t *out);

/* --- test/platform seams ------------------------------------------------- */
extern void *(*art_alloc)(size_t);
extern void  (*art_free)(void *);

/* Locking is always real: GCC/Clang __sync builtins — the same mechanism
 * the deployed bridge uses on the target (logging/bounded_log.h). No
 * pthread ABI, no hosted headers, identical on host and QNX builds. */

#ifdef __cplusplus
}
#endif
#endif /* ART_CONSUMER_H */
