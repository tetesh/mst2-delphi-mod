#ifndef AA_OWNER_LEASE_H
#define AA_OWNER_LEASE_H

#include <stdint.h>

struct aa_owner_lease {
    uint32_t magic, boot_lo, boot_hi, pid, start_lo, start_hi, epoch;
};

int aa_owner_publish(const char *path, uint64_t boot, uint32_t pid, uint64_t start, uint32_t epoch);
int aa_owner_read(const char *path, uint64_t boot, struct aa_owner_lease *);
int aa_owner_absent(const char *path);
int aa_owner_no_spawn(const struct aa_owner_lease *, const char *intent,
                      const char *control_page, const char *focus_page);

#endif
