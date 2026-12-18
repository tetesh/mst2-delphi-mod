#ifndef MU0867_NATIVE_WRITER_STATE_H
#define MU0867_NATIVE_WRITER_STATE_H

#include <stdint.h>

#define MU0867_NATIVE_WRITER_MAGIC UINT32_C(0x4e573831)
#define NATIVE_WRITER_OPEN_PC UINT32_C(0x1eda30)
#define NATIVE_WRITER_WRITE_PC UINT32_C(0x22b258)
#define NATIVE_WRITER_CLOSE_PC UINT32_C(0x1ed5dc)

enum native_writer_status {
    NATIVE_WRITER_IDLE,
    NATIVE_WRITER_OPENING,
    NATIVE_WRITER_OPEN,
    NATIVE_WRITER_CLOSING,
    NATIVE_WRITER_CLOSED,
    NATIVE_WRITER_OPEN_FAILED,
    NATIVE_WRITER_UNKNOWN
};

enum native_writer_fault {
    NATIVE_WRITER_FAULT_ALIAS = 1u << 0,
    NATIVE_WRITER_FAULT_UNSUPPORTED = 1u << 1,
    NATIVE_WRITER_FAULT_CLOSE = 1u << 2,
    NATIVE_WRITER_FAULT_OVERLAP = 1u << 3,
    NATIVE_WRITER_FAULT_CONTENTION = 1u << 4,
    NATIVE_WRITER_FAULT_SEQUENCE = 1u << 5,
    NATIVE_WRITER_FAULT_RESULT = 1u << 6
};

/* File ABI. Only one NavigationServer process owns a newly created file.
 * Counters are cumulative modulo 2^32, including across known reopens.
 * Compare to a current-process baseline with a bounded delta below 2 GiB. */
struct native_writer_state {
    uint32_t magic, pid, seq, status, generation;
    int32_t fd;
    uint32_t inflight, total_bytes, closed_bytes, fault;
};

_Static_assert(sizeof(struct native_writer_state) == 40, "native writer file ABI");
_Static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0), "need 32-bit atomics");

static inline int native_writer_snapshot(const struct native_writer_state *shared,
                                         struct native_writer_state *out)
{
    uint32_t magic = __atomic_load_n(&shared->magic, __ATOMIC_SEQ_CST);
    if (magic != MU0867_NATIVE_WRITER_MAGIC)
        return 0;
    uint32_t before = __atomic_load_n(&shared->seq, __ATOMIC_SEQ_CST);
    if (before & 1u)
        return 0;
    out->magic = magic;
    out->pid = __atomic_load_n(&shared->pid, __ATOMIC_SEQ_CST);
    out->seq = before;
    out->status = __atomic_load_n(&shared->status, __ATOMIC_SEQ_CST);
    out->generation = __atomic_load_n(&shared->generation, __ATOMIC_SEQ_CST);
    out->fd = __atomic_load_n(&shared->fd, __ATOMIC_SEQ_CST);
    out->inflight = __atomic_load_n(&shared->inflight, __ATOMIC_SEQ_CST);
    out->total_bytes = __atomic_load_n(&shared->total_bytes, __ATOMIC_SEQ_CST);
    out->closed_bytes = __atomic_load_n(&shared->closed_bytes, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&shared->seq, __ATOMIC_SEQ_CST) != before)
        return 0;
    /* Sticky out-of-band poison includes writers unable to acquire the sequence. */
    out->fault = __atomic_load_n(&shared->fault, __ATOMIC_SEQ_CST);
    if (out->fault)
        out->status = NATIVE_WRITER_UNKNOWN;
    return 1;
}

static inline int native_writer_is_closed(const struct native_writer_state *sample)
{
    return sample->magic == MU0867_NATIVE_WRITER_MAGIC && sample->pid &&
           sample->generation && !sample->inflight && !sample->fault &&
           sample->status == NATIVE_WRITER_CLOSED &&
           sample->closed_bytes == sample->total_bytes;
}

enum native_writer_caller {
    NATIVE_WRITER_OTHER_CALL,
    NATIVE_WRITER_OPEN_CALL,
    NATIVE_WRITER_WRITE_CALL,
    NATIVE_WRITER_CLOSE_CALL
};

enum native_writer_caller native_writer_pin(uintptr_t pc, uint32_t call, uint32_t next);
int native_writer_endpoint(const char *path);
void native_writer_init(struct native_writer_state *s, uint32_t pid);
void native_writer_poison(struct native_writer_state *s, uint32_t fault);
int native_writer_open_begin(struct native_writer_state *s);
void native_writer_open_end(struct native_writer_state *s, int fd);
void native_writer_other_open(struct native_writer_state *s, int fd, int is_endpoint);
int native_writer_write_begin(struct native_writer_state *s, int fd, int exact_caller);
void native_writer_write_end(struct native_writer_state *s, long result, uint32_t requested);
int native_writer_close_begin(struct native_writer_state *s, int fd, int exact_caller);
void native_writer_close_end(struct native_writer_state *s, int result);
void native_writer_untracked_fd_call(struct native_writer_state *s, int fd);

#endif
