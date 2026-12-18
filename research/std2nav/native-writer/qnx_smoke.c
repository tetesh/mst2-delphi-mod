/* Executed QNX fixture. It has no OEM caller addresses. */
#include "native_writer_state.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <unistd.h>

static int read_snapshot(const char *path, uint32_t status, uint32_t fault)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror("native-writer fixture state open");
        return 2;
    }
    struct stat info;
    if (fstat(fd, &info) < 0 || info.st_size != sizeof(struct native_writer_state))
        return 3;
    const struct native_writer_state *shared = mmap(NULL, sizeof *shared, PROT_READ, MAP_SHARED, fd, 0);
    if (shared == MAP_FAILED || close(fd) != 0)
        return 4;
    struct native_writer_state observed;
    if (!native_writer_snapshot(shared, &observed))
        return 5;
    (void)munmap((void *)shared, sizeof *shared);
    printf("NATIVE_WRITER_FIXTURE pid=%u status=%u fault=%u bytes=%u inflight=%u generation=%u\n",
           observed.pid, observed.status, observed.fault,
           observed.total_bytes, observed.inflight, observed.generation);
    return observed.pid && observed.status == status && observed.fault == fault &&
           !observed.total_bytes && !observed.inflight && !observed.generation ? 0 : 6;
}

static int exercise_forwarding(void)
{
    char path[] = "/dev/shmem/native-writer-fixture-out";
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, (mode_t)0600);
    if (fd < 0) {
        perror("native-writer fixture open");
        return 7;
    }
    int alias = fcntl(fd, F_DUPFD, 40);
    if (alias < 40 || fcntl(alias, F_GETFD) != 0)
        return 8;
    char data[] = "abcdef";
    struct iovec pieces[] = {{data, 2}, {data + 2, 4}};
    if (writev(alias, pieces, 2) != 6 || write(fd, data, 3) != 3)
        return 9;
    if (close(alias) != 0 || close(fd) != 0 || close(-1) != -1 || errno != EBADF)
        return 10;
    struct stat info;
    if (stat(path, &info) != 0 || info.st_size != 9 || (info.st_mode & 0777) != 0600)
        return 11;
    fd = open(path, O_RDONLY);
    char bytes[9];
    if (fd < 0 || read(fd, bytes, sizeof bytes) != sizeof bytes || close(fd) != 0)
        return 12;
    for (unsigned i = 0; i < sizeof bytes; ++i)
        if (bytes[i] != data[i % 6])
            return 13;
    return unlink(path) == 0 ? 0 : 14;
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 1;
    if (argv[1][0] == 's') {
        int result = exercise_forwarding();
        if (result)
            return result;
        return read_snapshot(argv[2], NATIVE_WRITER_IDLE, 0);
    }
    return read_snapshot(argv[2], NATIVE_WRITER_UNKNOWN, NATIVE_WRITER_FAULT_ALIAS);
}
