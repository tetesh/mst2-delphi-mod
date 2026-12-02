#ifndef LIVE_POSIX_H
#define LIVE_POSIX_H

#include "live_spool.h"

int live_file_snapshot(const char *path, int fd, live_spool_snapshot_t *out);
int live_owner_running(int pid);

#endif
