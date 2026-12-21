#ifndef AA_MENU_REBOOT_HOLD_H
#define AA_MENU_REBOOT_HOLD_H

#include <stddef.h>
#include <stdint.h>

#define AA_MENU_REBOOT_HOLD_PATH "/dev/shmem/mst2-menu-reboot.hold"
#define AA_MENU_REBOOT_HELD_PREFIX "/dev/shmem/mst2-menu-reboot.held."
#define AA_MENU_REBOOT_HOLD_MAGIC "MST2_REBOOT_HOLD_V1 "
#define AA_MENU_REBOOT_HELD_MAGIC "MST2_REBOOT_HELD_V1 "
#define AA_MENU_REBOOT_TOKEN_BYTES 64u
#define AA_MENU_REBOOT_PATH_BYTES (sizeof(AA_MENU_REBOOT_HELD_PREFIX) + 2u + AA_MENU_REBOOT_TOKEN_BYTES)
#define AA_MENU_REBOOT_RECORD_BYTES 256u

enum aa_menu_reboot_state {
    AA_MENU_REBOOT_CLEAN = 1,
    AA_MENU_REBOOT_IDLE_VERIFIED = 2
};

struct aa_menu_reboot_hold {
    uint64_t boot;
    char txn[AA_MENU_REBOOT_TOKEN_BYTES];
    uint32_t stage;
    char token[AA_MENU_REBOOT_TOKEN_BYTES];
};

struct aa_menu_reboot_held {
    struct aa_menu_reboot_hold hold;
    uint32_t owner_pid;
    uint64_t owner_start;
    uint32_t leg;
    enum aa_menu_reboot_state state;
    uint32_t stamp_ms;
};

struct aa_menu_reboot_reader { const char *at, *end; };

static inline int aa_menu_reboot_literal(struct aa_menu_reboot_reader *r, const char *word)
{
    while (*word) {
        if (r->at == r->end || *r->at++ != *word++) return 0;
    }
    return 1;
}

static inline int aa_menu_reboot_token_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
}

static inline int aa_menu_reboot_token(struct aa_menu_reboot_reader *r, char *out, char end)
{
    unsigned n = 0;
    while (r->at != r->end && aa_menu_reboot_token_char(*r->at)) {
        if (n == AA_MENU_REBOOT_TOKEN_BYTES - 1u) return 0;
        out[n++] = *r->at++;
    }
    out[n] = 0;
    return n && r->at != r->end && *r->at++ == end;
}

static inline int aa_menu_reboot_hex(struct aa_menu_reboot_reader *r, uint64_t *out)
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 16u; ++i) {
        if (r->at == r->end) return 0;
        char c = *r->at++;
        if (c >= '0' && c <= '9') value = (value << 4) | (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') value = (value << 4) | (unsigned)(c - 'a' + 10);
        else return 0;
    }
    *out = value;
    return value && aa_menu_reboot_literal(r, " ");
}

static inline int aa_menu_reboot_dec(struct aa_menu_reboot_reader *r, uint32_t *out, char end)
{
    if (r->at == r->end || *r->at < '0' || *r->at > '9') return 0;
    uint32_t value = 0;
    while (r->at != r->end && *r->at >= '0' && *r->at <= '9') {
        unsigned digit = (unsigned)(*r->at++ - '0');
        if (value > (UINT32_MAX - digit) / 10u) return 0;
        value = value * 10u + digit;
    }
    *out = value;
    return r->at != r->end && *r->at++ == end;
}

static inline int aa_menu_reboot_fields(struct aa_menu_reboot_reader *r,
                                        struct aa_menu_reboot_hold *out, char end)
{
    return aa_menu_reboot_hex(r, &out->boot) &&
           aa_menu_reboot_token(r, out->txn, ' ') &&
           aa_menu_reboot_dec(r, &out->stage, ' ') && (out->stage == 1u || out->stage == 2u) &&
           aa_menu_reboot_token(r, out->token, end);
}

static inline int aa_menu_reboot_parse_hold(const char *text, size_t bytes,
                                            struct aa_menu_reboot_hold *out)
{
    struct aa_menu_reboot_reader r = {text, text + bytes};
    return aa_menu_reboot_literal(&r, AA_MENU_REBOOT_HOLD_MAGIC) &&
           aa_menu_reboot_fields(&r, out, '\n') && r.at == r.end;
}

static inline int aa_menu_reboot_parse_held(const char *text, size_t bytes,
                                            struct aa_menu_reboot_held *out)
{
    struct aa_menu_reboot_reader r = {text, text + bytes};
    if (!aa_menu_reboot_literal(&r, AA_MENU_REBOOT_HELD_MAGIC) ||
        !aa_menu_reboot_fields(&r, &out->hold, ' ') ||
        !aa_menu_reboot_dec(&r, &out->owner_pid, ' ') || !out->owner_pid ||
        !aa_menu_reboot_hex(&r, &out->owner_start) ||
        !aa_menu_reboot_dec(&r, &out->leg, ' ')) return 0;
    if (out->leg) {
        if (!aa_menu_reboot_literal(&r, "CLEAN ")) return 0;
        out->state = AA_MENU_REBOOT_CLEAN;
    } else {
        if (!aa_menu_reboot_literal(&r, "IDLE_VERIFIED ")) return 0;
        out->state = AA_MENU_REBOOT_IDLE_VERIFIED;
    }
    return aa_menu_reboot_dec(&r, &out->stamp_ms, '\n') && out->stamp_ms && r.at == r.end;
}

static inline int aa_menu_reboot_equal(const struct aa_menu_reboot_hold *a,
                                       const struct aa_menu_reboot_hold *b)
{
    if (a->boot != b->boot || a->stage != b->stage) return 0;
    for (unsigned i = 0; a->txn[i] || b->txn[i]; ++i)
        if (a->txn[i] != b->txn[i]) return 0;
    for (unsigned i = 0; a->token[i] || b->token[i]; ++i)
        if (a->token[i] != b->token[i]) return 0;
    return 1;
}

static inline void aa_menu_reboot_held_path(char out[AA_MENU_REBOOT_PATH_BYTES],
                                           const struct aa_menu_reboot_hold *hold)
{
    const char prefix[] = AA_MENU_REBOOT_HELD_PREFIX;
    unsigned n = 0;
    while (prefix[n]) { out[n] = prefix[n]; ++n; }
    out[n++] = (char)('0' + hold->stage);
    out[n++] = '.';
    for (unsigned i = 0; i < AA_MENU_REBOOT_TOKEN_BYTES; ++i) {
        out[n++] = hold->token[i];
        if (!hold->token[i]) break;
    }
}

#endif
