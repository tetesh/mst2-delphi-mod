#ifndef CM_OWNER_POSIX_H
#define CM_OWNER_POSIX_H

#include "cm_owner_channel.h"

struct cmoc_mapping {
    struct cmoc_page *page;
    uint64_t device, inode;
    int owner;
};

/* Start with a zeroed mapping. Creation is exclusive. Join accepts only a
 * regular file with the expected owner identity and private permissions.
 * These functions return 1 on success and preserve the handle on failure. */
int cmoc_map_create(struct cmoc_mapping *mapping, const char *path,
                    const struct cmoc_owner *owner);
int cmoc_map_join(struct cmoc_mapping *mapping, const char *path,
                  const struct cmoc_owner *owner);
int cmoc_map_current(const struct cmoc_mapping *mapping, const char *path,
                     const struct cmoc_owner *owner);

/* Pass a path to remove a matching creator-owned name before unmapping.
 * Close is idempotent. Access to a handle must be serialized with close. */
void cmoc_map_close(struct cmoc_mapping *mapping, const char *path);

#endif
