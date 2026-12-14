#ifndef AA_RECOVERY_FAULT_RECORD_H
#define AA_RECOVERY_FAULT_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define AA_RECOVERY_FAULT_DIRECTORY "/persistence/mst2-delphi-mod"
#define AA_RECOVERY_FAULT_SOURCE AA_RECOVERY_FAULT_DIRECTORY "/recovery.latest"
#define AA_RECOVERY_FAULT_SLOT_0 "recovery-0.txt"
#define AA_RECOVERY_FAULT_SLOT_1 "recovery-1.txt"
#define AA_RECOVERY_FAULT_TEMP "recovery.new"
#define AA_RECOVERY_FAULT_LIMIT 1024u
#define AA_RECOVERY_FAULT_HEADER "MST2_RECOVERY_1\nseq="
#define AA_RECOVERY_FAULT_SUFFIX "crc32="

static inline uint32_t aa_recovery_fault_crc(const void *buffer, size_t length)
{
    const unsigned char *data = buffer;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return ~crc;
}

static inline bool aa_recovery_fault_hex(const unsigned char *data, size_t digits, uint64_t *value)
{
    *value = 0;
    for (size_t i = 0; i < digits; ++i) {
        unsigned digit = data[i];
        if (digit >= '0' && digit <= '9')
            digit -= '0';
        else if (digit >= 'a' && digit <= 'f')
            digit = digit - 'a' + 10u;
        else
            return false;
        *value = (*value << 4) | digit;
    }
    return true;
}

static inline bool aa_recovery_fault_validate(const unsigned char *data, size_t size, uint64_t *sequence)
{
    const size_t header = sizeof(AA_RECOVERY_FAULT_HEADER) - 1;
    const size_t suffix = sizeof(AA_RECOVERY_FAULT_SUFFIX) - 1;
    uint64_t expected;
    if (size > AA_RECOVERY_FAULT_LIMIT || size < header + 17 + suffix + 10)
        return false;
    const size_t body = size - suffix - 9;
    return !memcmp(data, AA_RECOVERY_FAULT_HEADER, header) &&
           aa_recovery_fault_hex(data + header, 16, sequence) && *sequence &&
           data[header + 16] == '\n' && data[body - 1] == '\n' && data[size - 1] == '\n' &&
           !memcmp(data + body, AA_RECOVERY_FAULT_SUFFIX, suffix) &&
           aa_recovery_fault_hex(data + body + suffix, 8, &expected) &&
           aa_recovery_fault_crc(data, body) == expected;
}

#endif
