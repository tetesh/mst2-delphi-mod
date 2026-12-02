#ifndef BOOT_GATE_H
#define BOOT_GATE_H
#include <stddef.h>
struct boot_snapshot {
    unsigned self, parent, child, rows, seen_self, seen_parent, seen_kernel;
    unsigned counts[16];
    int header, bad;
    const char *mode;
};
void boot_snapshot_init(struct boot_snapshot *, unsigned, unsigned, unsigned, const char *);
int boot_snapshot_line(struct boot_snapshot *, const char *);
int boot_snapshot_ok(const struct boot_snapshot *);
int boot_snapshot_live(unsigned,unsigned,const char *,char **,void (*)(const char *));
#endif
