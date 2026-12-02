#ifndef AA_QNX_OPEN_FLAGS_H
#define AA_QNX_OPEN_FLAGS_H

/* aavideo is freestanding. Check these constants with the pinned QNX SDK. */
#define Q_RDONLY   0x0000u
#define Q_WRONLY   0x0001u
#define Q_APPEND   0x0008u
#define Q_NONBLOCK 0x0080u
#define Q_CREAT    0x0100u
#define Q_TRUNC    0x0200u
#define Q_EXCL     0x0400u

#define Q_ENOENT   2
#define Q_EAGAIN   11

#ifdef AA_CHECK_QNX_OPEN_FLAGS
#include <errno.h>
#include <fcntl.h>
_Static_assert(Q_RDONLY == O_RDONLY, "QNX O_RDONLY");
_Static_assert(Q_WRONLY == O_WRONLY, "QNX O_WRONLY");
_Static_assert(Q_APPEND == O_APPEND, "QNX O_APPEND");
_Static_assert(Q_NONBLOCK == O_NONBLOCK, "QNX O_NONBLOCK");
_Static_assert(Q_CREAT == O_CREAT, "QNX O_CREAT");
_Static_assert(Q_TRUNC == O_TRUNC, "QNX O_TRUNC");
_Static_assert(Q_EXCL == O_EXCL, "QNX O_EXCL");
_Static_assert(Q_ENOENT == ENOENT, "QNX ENOENT");
_Static_assert(Q_EAGAIN == EAGAIN && Q_EAGAIN == EWOULDBLOCK, "QNX EAGAIN");
#endif

#endif
