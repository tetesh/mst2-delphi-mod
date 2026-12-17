#ifndef COMPANION_MEDIA_H
#define COMPANION_MEDIA_H

#include <stdint.h>

#define COMPANION_MEDIA_TEXT_MAX 512u
#define COMPANION_MEDIA_ART_MAX 524288u
#define COMPANION_MEDIA_PATH_MAX 192u
#define COMPANION_MEDIA_HEADER 56u
#define COMPANION_MEDIA_DEFAULT_ROOT "/dev/shmem/aa-companion-media"
#define COMPANION_MEDIA_CARPLAY_ROOT "/dev/shmem/cp-companion-media"

struct companion_media_span {
    const unsigned char *data;
    uint32_t length;
};
struct companion_media_fields {
    struct companion_media_span title, artist, album, art;
};

/* One producer per trusted boot-local namespace. Prefixes under /dev/shmem
 * (or ending .flat) create fixed sibling files without mkdir or rename.
 * Other roots refer to pre-created private fixture directories. Set
 * managed_art only with a real native consumer adapter and known coding/peer
 * capability. Configure/shutdown manage the optional joinable worker; the
 * parent must quiesce callbacks before shutdown. Test/stand may call step
 * serially on its own worker instead of start_worker. The receiver callbacks
 * never block or do I/O. Metadata/playback admission returns 0 if busy.
 * Open/close use monotonic lock-free control admission. The lifecycle should be
 * serialized with other lifecycle transitions by the receiver owner. */
int companion_media_configure(const char *root, int managed_art);
enum companion_media_picture_gate {
    COMPANION_MEDIA_PICTURE_DISABLED = 0,
    COMPANION_MEDIA_PICTURE_READY = 1,
    COMPANION_MEDIA_PICTURE_CODING_UNKNOWN = 2,
    COMPANION_MEDIA_PICTURE_CODING_OFF = 3,
    COMPANION_MEDIA_PICTURE_PEER_UNCONFIRMED = 4,
    COMPANION_MEDIA_PICTURE_CLAIM_MISSING = 5
};
/* Coordinator-supplied observation. Only READY admits a new live image.
 * Revocation drops pending/active image on the worker; text remains live. */
int companion_media_set_picture_gate(enum companion_media_picture_gate gate);
int companion_media_start_worker(void);
int companion_media_open(uint32_t generation);
void companion_media_close(uint32_t generation);
int companion_media_step(void);
void companion_media_shutdown(void);

/* Verified static layout for original stock P0879D e14aa58d7867955d968d291fd43b941223fb5072ca7184d8885ef40f2323c92d
 * and R26 parent 94597da96c4851b894788d6ecb1ffb02abc71174730a055472953e2c922121a8.
 * Both metadata handler instruction streams match modulo relocated BL targets.
 * Transient original CAP16 callback record: Dinkumware Ss title+0, album+28,
 * artist+56, inline image bytes+84. Each Ss: ARM32 data/inline+4, length+20,
 * capacity+24, <=15 inline. Original owner must guarantee all live pointers
 * until return. Text >512 bytes drops the invalid field. Art >512 KiB clears
 * art only. Occurrence is caller-issued, rising per distinct real event,
 * never inferred from title/artist equality. Revisions are nonzero and rise
 * within an occurrence; the playback revision has its own monotonic lane. */
int companion_media_metadata(uint32_t generation, uint32_t occurrence,
                             uint32_t revision, const void *original_record);
int companion_media_offer(uint32_t generation, uint32_t occurrence,
                          uint32_t revision, const struct companion_media_fields *fields);
int companion_media_playback(uint32_t generation, uint32_t revision, int original_state);
/* Optional slow-producer liveness, independent of the immutable image pages.
 * Writes only a 24-byte AMH1 record to alternating root/heartbeat-0 and -1
 * (root-heartbeat-0 and -1 for flat shmem roots): big-endian epoch,
 * generation, counter, complemented counter,
 * CRC32 of the preceding 20 bytes. A reader must match epoch/generation and
 * observe a changing counter within its timeout. Does not refresh metadata
 * or re-copy artwork. Call serially from the producer's publication worker. */
int companion_media_heartbeat(uint32_t generation);
/* Worker-only preflight using the same bounded image envelope as publication.
 * Does not decode or publish. Invalid/incomplete files may be retried after
 * their owner finishes writing instead of being cached as accepted artwork. */
int companion_media_validate_art(const void *data, uint32_t size);

/* CS consumer only. Begin pins a single immutable inode before admitting the
 * native work item. No art read/CRC occurs in begin. Read copies verified bytes
 * into a caller-owned buffer in the consumer worker. Keep the pin until
 * DecodeAndSave has finished using its own raw-path staging. Max 2 live leases
 * per sole native consumer process. Never copy or concurrently access a lease.
 * A locator that becomes stale before begin is rejected. */
struct companion_media_lease {
    int fd;
    uint32_t length, crc, offset, held;
};
int companion_media_claim_begin(const char *root, const char *locator,
                                struct companion_media_lease *lease);
uint32_t companion_media_claim_read(struct companion_media_lease *lease,
                                    void *buffer, uint32_t capacity);
void companion_media_claim_end(struct companion_media_lease *lease);
/* Native consumer worker only. Stage copies validated lease content into
 * one of two exclusively reserved boot-local raw files. Pass out->path to
 * original DecodeAndSave; no URI/scheme. Call unstage only after synchronous
 * decoder completion. If the consumer dies before completion, its reserved
 * file persists and the next process goes to the next free slot or fails
 * closed. Owner-proven decoder quiescence is required to remove such residue.
 * Never copy or reuse an active stage handle. */
struct companion_media_staging {
    char path[COMPANION_MEDIA_PATH_MAX];
};
int companion_media_stage(const char *root, struct companion_media_lease *lease,
                           void *scratch, uint32_t capacity,
                           struct companion_media_staging *out);
int companion_media_unstage(struct companion_media_staging *stage);
#endif
