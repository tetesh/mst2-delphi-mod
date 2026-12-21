#ifndef AA_PARK_INTENT_H
#define AA_PARK_INTENT_H

#include <stddef.h>
#include <stdint.h>

#define AA_PARK_BYTES 32u
#define AA_PARK_INTENT_BYTES 40u
#define AA_PARK_TTL_MS 1500u

struct aa_park_intent {
    uint32_t leg, revision, selection;
    uint64_t stamp;
};

static inline uint32_t aa_park_u32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (unsigned)p[2] << 8 | p[3];
}

static inline uint64_t aa_park_u64(const unsigned char *p)
{
    return (uint64_t)aa_park_u32(p) << 32 | aa_park_u32(p + 4);
}

static inline void aa_park_put32(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}

static inline void aa_park_put64(unsigned char *p, uint64_t value)
{
    aa_park_put32(p, (uint32_t)(value >> 32));
    aa_park_put32(p + 4, (uint32_t)value);
}

static inline uint32_t aa_park_crc(const unsigned char *p, size_t n)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return ~crc;
}

static inline void aa_park_record(unsigned char p[AA_PARK_BYTES], uint64_t nonce,
                                  uint32_t leg, uint64_t now)
{
    aa_park_put32(p, UINT32_C(0x41504b31)); /* APK1 */
    aa_park_put64(p + 4, nonce);
    aa_park_put32(p + 12, leg);
    aa_park_put64(p + 16, now);
    aa_park_put32(p + 24, 0);
    aa_park_put32(p + 28, aa_park_crc(p, 28));
}

static inline int aa_park_decode_intent(struct aa_park_intent *intent, const unsigned char *p,
                                       size_t n, uint64_t nonce, uint32_t leg, uint64_t now)
{
    if (n != AA_PARK_INTENT_BYTES || !nonce || !leg ||
        aa_park_u32(p) != UINT32_C(0x41504931) || aa_park_u64(p + 4) != nonce ||
        aa_park_u32(p + 12) != leg || aa_park_u32(p + 32) ||
        aa_park_crc(p, 36) != aa_park_u32(p + 36))
        return 0;
    uint64_t stamp = aa_park_u64(p + 24);
    uint32_t revision = aa_park_u32(p + 16), selection = aa_park_u32(p + 20);
    if (!revision || (selection != 0 && selection != 3) ||
        !stamp || now < stamp || now - stamp > AA_PARK_TTL_MS)
        return 0;
    *intent = (struct aa_park_intent){leg, revision, selection, stamp};
    return 1;
}

static inline int aa_park_new_selection(const struct aa_park_intent *intent,
                                        uint32_t last_revision, uint64_t parked_since)
{
    return intent->selection == 3 && intent->revision > last_revision &&
           parked_since && intent->stamp >= parked_since;
}

static inline void aa_park_ack(unsigned char p[AA_PARK_INTENT_BYTES], uint64_t nonce,
                               uint32_t cleaned, uint32_t leg, uint32_t revision,
                               uint32_t token, uint64_t now)
{
    aa_park_put32(p, UINT32_C(0x41504131)); /* APA1 */
    aa_park_put64(p + 4, nonce);
    aa_park_put32(p + 12, cleaned);
    aa_park_put32(p + 16, leg);
    aa_park_put32(p + 20, revision);
    aa_park_put32(p + 24, token);
    aa_park_put64(p + 28, now);
    aa_park_put32(p + 36, aa_park_crc(p, 36));
}

static inline uint64_t aa_park_nonce(const char *text)
{
    if (!text) return 0;
    uint64_t nonce = 0;
    unsigned n = 0;
    for (; n < 16 && text[n]; ++n) {
        unsigned c = (unsigned char)text[n];
        if (c >= '0' && c <= '9') c -= '0';
        else if (c >= 'a' && c <= 'f') c = c - 'a' + 10;
        else return 0;
        nonce = nonce << 4 | c;
    }
    return text[n] || nonce >> 63 ? 0 : nonce;
}

static inline void aa_park_path(char path[80], const char *base, uint64_t nonce, const char *slot)
{
    char reversed[16];
    unsigned n = 0, digits = 0;
    while (*base) path[n++] = *base++;
    do {
        reversed[digits++] = "0123456789abcdef"[nonce & 15u];
        nonce >>= 4;
    } while (nonce);
    while (digits) path[n++] = reversed[--digits];
    path[n++] = '-';
    while (*slot) path[n++] = *slot++;
    path[n] = '\0';
}
#endif
