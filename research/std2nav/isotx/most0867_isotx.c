#include "most0867_isotx.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

enum { TS_PACKET_BYTES = 188, MOST_BLOCK_BYTES = 34 * TS_PACKET_BYTES };

static int fail(int cause)
{
    errno = cause;
    return -1;
}

static int fault(struct most0867_isotx *sink, int cause)
{
    sink->fault = cause;
    return fail(cause);
}

int most0867_isotx_open(struct most0867_isotx *sink, uint32_t generation,
                        most0867_grant_is_current grant_is_current, void *context)
{
    if (!sink || !generation || !grant_is_current)
        return fail(EINVAL);
    if (sink->fd >= 0)
        return fail(EBUSY);
    if (sink->cleanup_unknown)
        return fail(EIO);
    if (sink->generation == generation)
        return fail(EALREADY);
    if (grant_is_current(context, generation) != 1)
        return fail(ECANCELED);

    int fd = open("/dev/transport_server/spawn/isoTX", O_WRONLY | O_NONBLOCK);
    if (fd < 0)
        return -1;
    sink->fd = fd;
    sink->generation = generation;
    sink->grant_is_current = grant_is_current;
    sink->context = context;
    sink->fault = 0;

    int cause = 0;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
        cause = errno;
    else if (grant_is_current(context, generation) != 1)
        cause = ECANCELED;
    if (!cause)
        return 0;

    if (most0867_isotx_close(sink) < 0)
        return -1;
    return fail(cause);
}

int most0867_isotx_submit(const void *data, unsigned short length, void *context)
{
    struct most0867_isotx *sink = context;
    if (!sink || sink->fd < 0)
        return fail(EBADF);
    if (sink->fault)
        return fail(sink->fault);
    if (!data || !length || length > MOST_BLOCK_BYTES || length % TS_PACKET_BYTES)
        return fault(sink, EINVAL);

    const unsigned char *packets = data;
    for (unsigned offset = 0; offset < length; offset += TS_PACKET_BYTES)
        if (packets[offset] != 0x47)
            return fault(sink, EINVAL);

    if (sink->grant_is_current(sink->context, sink->generation) != 1)
        return fault(sink, ECANCELED);
    ssize_t written = write(sink->fd, data, length);
    if (written == length)
        return 1;
    if (written == 0 || (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)))
        return 0;
    return fault(sink, written > 0 ? EIO : errno);
}

int most0867_isotx_close(struct most0867_isotx *sink)
{
    if (!sink)
        return fail(EINVAL);
    if (sink->cleanup_unknown)
        return fail(EIO);
    if (sink->fd < 0)
        return 0;

    int fd = sink->fd;
    sink->fd = -1;
    sink->grant_is_current = 0;
    sink->context = 0;
    if (close(fd) < 0) {
        sink->cleanup_unknown = 1;
        return -1;
    }
    return 0;
}
