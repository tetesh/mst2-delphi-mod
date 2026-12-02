#ifndef AA_R14_FOCUS_POSIX_H
#define AA_R14_FOCUS_POSIX_H

#include "r14_focus_wire.h"

struct r14_focus_mapping {
    struct r14_focus_page *page;
    uint64_t device, inode;
};
int r14_focus_create(struct r14_focus_mapping *, uint64_t boot, uint32_t pid, uint64_t start);
void r14_focus_close(struct r14_focus_mapping *);

#endif
