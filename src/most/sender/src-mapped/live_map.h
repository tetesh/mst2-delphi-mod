#ifndef AA_LIVE_MAP_H
#define AA_LIVE_MAP_H

#include <stdint.h>

#define AA_MAP_ROOT "/dev/shmem/aa-live-map-"
#define AA_MAP_ENV "AAVIDEO_LIVE_MAP"
#define AA_MAP_PATH_CAP 96u
#define AA_MAP_TTL_MS 1800ull
#define AA_MAP_MAGIC 0x41414331u
#define AA_MAP_VERSION 1u

enum aa_map_state { AA_MAP_EMPTY, AA_MAP_GO, AA_MAP_PAUSE, AA_MAP_REVOKED };
enum aa_map_denial {
    AA_MAP_ALLOW, AA_MAP_DENY_EMPTY, AA_MAP_DENY_ABI, AA_MAP_DENY_NONCE,
    AA_MAP_DENY_GENERATION, AA_MAP_DENY_OWNER, AA_MAP_DENY_STOP,
    AA_MAP_DENY_TRANSIENT, AA_MAP_DENY_CLOCK, AA_MAP_DENY_EXPIRY,
    AA_MAP_DENY_PAUSE, AA_MAP_DENY_REVOKED, AA_MAP_DENY_READY
};

struct aa_map_record {
    uint32_t magic, version, bytes, creator, generation_lo, generation_hi;
    uint32_t nonce[6];
    uint32_t stop, seq, publisher, state, heartbeat_lo, heartbeat_hi;
};

struct aa_map_handle {
    struct aa_map_record *record;
    unsigned long long dev, ino;
    char path[AA_MAP_PATH_CAP];
    int created;
};

struct aa_map_cursor {
    unsigned long long last_now, last_heartbeat;
    uint32_t last_seq;
    int invalid_clock;
    unsigned owner_checks, retries;
    enum aa_map_denial denial;
};

typedef char aa_map_abi_size[(sizeof(struct aa_map_record) == 72) ? 1 : -1];
#if __GCC_ATOMIC_INT_LOCK_FREE != 2 || __GCC_ATOMIC_LONG_LOCK_FREE != 2
#error Shared control requires lock-free 32-bit atomics
#endif

static inline unsigned aa_map_nonce_word(const char *nonce, unsigned word)
{
    unsigned value = 0;
    for (unsigned at = 0; at < 24u && nonce[at]; at++)
        if (at / 4u == word) value |= (unsigned)(unsigned char)nonce[at] << (8u * (at % 4u));
    return value;
}

static inline unsigned aa_map_nonce_len(const char *nonce)
{
    if (!nonce) return 0;
    unsigned n = 0;
    for (; n < 24u && nonce[n]; n++) {
        char c = nonce[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return n >= 4u && nonce[n] == 0 ? n : 0;
}

static inline int aa_map_name(char out[AA_MAP_PATH_CAP], const char *nonce)
{
    unsigned n = aa_map_nonce_len(nonce);
    if (!n) return 0;
    const char root[] = AA_MAP_ROOT;
    for (unsigned i = 0; i < sizeof(root) - 1; i++) out[i] = root[i];
    for (unsigned i = 0; i < n; i++) out[sizeof(root) - 1 + i] = nonce[i];
    out[sizeof(root) - 1 + n] = 0;
    return 1;
}

static inline unsigned long long aa_map_u64(uint32_t lo, uint32_t hi)
{
    return (unsigned long long)lo | (unsigned long long)hi << 32;
}

static inline uint32_t aa_map_get(const uint32_t *slot)
{
    return __atomic_load_n(slot, __ATOMIC_RELAXED);
}

static inline void aa_map_put(uint32_t *slot, uint32_t value)
{
    __atomic_store_n(slot, value, __ATOMIC_RELAXED);
}

static inline unsigned long long aa_map_generation(const struct aa_map_record *r)
{
    return aa_map_u64(aa_map_get(&r->generation_lo), aa_map_get(&r->generation_hi));
}

static inline enum aa_map_denial aa_map_identity(const struct aa_map_record *r, const char *nonce,
                                                  unsigned long long gen, unsigned creator)
{
    if (!r) return AA_MAP_DENY_EMPTY;
    if (__atomic_load_n(&r->magic, __ATOMIC_ACQUIRE) != AA_MAP_MAGIC ||
        aa_map_get(&r->version) != AA_MAP_VERSION || aa_map_get(&r->bytes) != sizeof *r)
        return AA_MAP_DENY_ABI;
    if (!creator || aa_map_get(&r->creator) != creator) return AA_MAP_DENY_OWNER;
    if (!gen || aa_map_generation(r) != gen) return AA_MAP_DENY_GENERATION;
    if (!aa_map_nonce_len(nonce)) return AA_MAP_DENY_NONCE;
    for (unsigned i = 0; i < 6u; i++)
        if (aa_map_get(&r->nonce[i]) != aa_map_nonce_word(nonce, i)) return AA_MAP_DENY_NONCE;
    return AA_MAP_ALLOW;
}

static inline int aa_map_match(const struct aa_map_record *r, const char *nonce,
                               unsigned long long gen, unsigned creator)
{
    return aa_map_identity(r, nonce, gen, creator) == AA_MAP_ALLOW;
}

static inline void aa_map_stop(struct aa_map_record *r)
{
    if (r) __atomic_store_n(&r->stop, 1u, __ATOMIC_RELEASE);
}

static inline int aa_map_publish(struct aa_map_record *r, unsigned pid, enum aa_map_state state,
                                 unsigned long long now)
{
    if (!r || !pid || !now || state < AA_MAP_GO || state > AA_MAP_REVOKED ||
        __atomic_load_n(&r->stop, __ATOMIC_ACQUIRE)) return 0;
    uint32_t seq = aa_map_get(&r->seq), owner = aa_map_get(&r->publisher);
    unsigned long long previous = aa_map_u64(aa_map_get(&r->heartbeat_lo),
                                             aa_map_get(&r->heartbeat_hi));
    if ((seq & 1u) || seq >= 0xfffffffdu || (owner && owner != pid) || now < previous) return 0;
    __atomic_store_n(&r->seq, seq + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    aa_map_put(&r->publisher, pid);
    aa_map_put(&r->state, state);
    aa_map_put(&r->heartbeat_lo, (uint32_t)now);
    aa_map_put(&r->heartbeat_hi, (uint32_t)(now >> 32));
    __atomic_store_n(&r->seq, seq + 2u, __ATOMIC_RELEASE);
    return 1;
}

struct aa_map_sample {
    unsigned long long heartbeat;
    uint32_t seq;
    enum aa_map_state state;
    int transient;
    enum aa_map_denial denial;
};

static inline struct aa_map_sample aa_map_snapshot(const struct aa_map_record *r, const char *nonce,
                                                    unsigned long long gen, unsigned creator,
                                                    unsigned peer)
{
    const struct aa_map_sample transient = {.transient = 1, .denial = AA_MAP_DENY_TRANSIENT};
    enum aa_map_denial identity = aa_map_identity(r, nonce, gen, creator);
    if (identity) return (struct aa_map_sample){.denial = identity};
    if (!peer) return (struct aa_map_sample){.denial = AA_MAP_DENY_OWNER};
    if (__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE))
        return (struct aa_map_sample){.denial = AA_MAP_DENY_STOP};
    uint32_t seq = __atomic_load_n(&r->seq, __ATOMIC_ACQUIRE);
    if (!seq) return (struct aa_map_sample){.denial = AA_MAP_DENY_EMPTY};
    if (seq & 1u) return transient;
    uint32_t publisher = aa_map_get(&r->publisher), state = aa_map_get(&r->state);
    unsigned long long heartbeat = aa_map_u64(aa_map_get(&r->heartbeat_lo),
                                               aa_map_get(&r->heartbeat_hi));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&r->stop, __ATOMIC_ACQUIRE))
        return (struct aa_map_sample){.denial = AA_MAP_DENY_STOP};
    if (seq != __atomic_load_n(&r->seq, __ATOMIC_RELAXED)) return transient;
    if (publisher != peer) return (struct aa_map_sample){.denial = AA_MAP_DENY_OWNER};
    if (state < AA_MAP_GO || state > AA_MAP_REVOKED)
        return (struct aa_map_sample){.denial = AA_MAP_DENY_ABI};
    return (struct aa_map_sample){.heartbeat = heartbeat, .seq = seq, .state = (enum aa_map_state)state};
}

static inline enum aa_map_state aa_map_fresh(struct aa_map_cursor *cursor,
                                             struct aa_map_sample sample, unsigned long long now)
{
    if (!now || now < cursor->last_now) cursor->invalid_clock = 1;
    if (cursor->invalid_clock) {
        cursor->denial = AA_MAP_DENY_CLOCK;
        return AA_MAP_EMPTY;
    }
    cursor->last_now = now;
    if (!sample.seq) {
        cursor->denial = sample.denial;
        return AA_MAP_EMPTY;
    }
    if (sample.seq < cursor->last_seq || sample.heartbeat < cursor->last_heartbeat)
        cursor->invalid_clock = 1;
    if (cursor->invalid_clock || !sample.heartbeat || sample.heartbeat > now) {
        cursor->denial = AA_MAP_DENY_CLOCK;
        return AA_MAP_EMPTY;
    }
    if (now - sample.heartbeat >= AA_MAP_TTL_MS) {
        cursor->denial = AA_MAP_DENY_EXPIRY;
        return AA_MAP_EMPTY;
    }
    cursor->last_seq = sample.seq;
    cursor->last_heartbeat = sample.heartbeat;
    cursor->denial = sample.state == AA_MAP_GO ? AA_MAP_ALLOW :
                     (sample.state == AA_MAP_PAUSE ? AA_MAP_DENY_PAUSE : AA_MAP_DENY_REVOKED);
    return sample.state;
}

static inline enum aa_map_state aa_map_read(const struct aa_map_record *r, struct aa_map_cursor *cursor,
                                            const char *nonce, unsigned long long gen,
                                            unsigned creator, unsigned peer, unsigned long long now)
{
    return aa_map_fresh(cursor, aa_map_snapshot(r, nonce, gen, creator, peer), now);
}

int aa_map_create(struct aa_map_handle *map, const char *path, const char *nonce,
                  unsigned long long generation, unsigned creator_pid);
int aa_map_join(struct aa_map_handle *map, const char *path, const char *nonce, unsigned creator_pid);
void aa_map_close(struct aa_map_handle *map);
unsigned long long aa_map_now(void);

#endif
