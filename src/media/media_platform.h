#ifndef COMPANION_MEDIA_PLATFORM_H
#define COMPANION_MEDIA_PLATFORM_H
#include <stddef.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef pthread_t media_tid;
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#endif
