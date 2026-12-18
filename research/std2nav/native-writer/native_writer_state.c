#include "native_writer_state.h"

#include <string.h>

#define LOAD(field) __atomic_load_n(&s->field, __ATOMIC_SEQ_CST)
#define STORE(field, value) __atomic_store_n(&s->field, (value), __ATOMIC_SEQ_CST)

enum native_writer_caller native_writer_pin(uintptr_t pc, uint32_t call, uint32_t next)
{
    if (pc == NATIVE_WRITER_OPEN_PC && call == UINT32_C(0xebfcd785) &&
        next == UINT32_C(0xe5840128))
        return NATIVE_WRITER_OPEN_CALL;
    if (pc == NATIVE_WRITER_WRITE_PC && call == UINT32_C(0xebfbdf8c) &&
        next == UINT32_C(0xe1a08000))
        return NATIVE_WRITER_WRITE_CALL;
    if (pc == NATIVE_WRITER_CLOSE_PC && call == UINT32_C(0xebfcd92d) &&
        next == UINT32_C(0xe3e02000))
        return NATIVE_WRITER_CLOSE_CALL;
    return NATIVE_WRITER_OTHER_CALL;
}

int native_writer_endpoint(const char *path)
{
    return path && strcmp(path, "/dev/transport_server/spawn/isoTX") == 0;
}

void native_writer_init(struct native_writer_state *s, uint32_t pid)
{
    STORE(pid, pid);
    STORE(fd, -1);
    STORE(magic, MU0867_NATIVE_WRITER_MAGIC);
}

void native_writer_poison(struct native_writer_state *s, uint32_t fault)
{
    __atomic_fetch_or(&s->fault, fault, __ATOMIC_SEQ_CST);
}

/* Never delay the OEM's operation waiting for an observer lock. If concurrent
 * observer bookkeeping cannot be serialized immediately, stick at UNKNOWN. */
static int begin_update(struct native_writer_state *s)
{
    uint32_t seq = LOAD(seq);
    if (seq >= UINT32_MAX - 1) {
        native_writer_poison(s, NATIVE_WRITER_FAULT_SEQUENCE);
        return 0;
    }
    if ((seq & 1u) || !__atomic_compare_exchange_n(&s->seq, &seq, seq + 1, 0,
                                                  __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        native_writer_poison(s, NATIVE_WRITER_FAULT_CONTENTION);
        return 0;
    }
    return 1;
}

static void end_update(struct native_writer_state *s)
{
    STORE(seq, LOAD(seq) + 1);
}

static int fd_is_live(struct native_writer_state *s, int fd)
{
    uint32_t status = LOAD(status);
    return fd >= 0 && (status == NATIVE_WRITER_OPEN || status == NATIVE_WRITER_CLOSING)
           && fd == LOAD(fd);
}

int native_writer_open_begin(struct native_writer_state *s)
{
    if (LOAD(fault) || !begin_update(s))
        return 0;
    uint32_t status = LOAD(status);
    int known = status == NATIVE_WRITER_IDLE || status == NATIVE_WRITER_CLOSED ||
                status == NATIVE_WRITER_OPEN_FAILED;
    if (known) {
        STORE(generation, LOAD(generation) + 1);
        STORE(fd, -1);
        STORE(status, NATIVE_WRITER_OPENING);
    } else {
        native_writer_poison(s, NATIVE_WRITER_FAULT_ALIAS);
    }
    end_update(s);
    return known;
}

void native_writer_open_end(struct native_writer_state *s, int fd)
{
    if (!begin_update(s))
        return;
    if (fd >= 0) {
        STORE(fd, fd);
        STORE(status, NATIVE_WRITER_OPEN);
    } else {
        STORE(status, NATIVE_WRITER_OPEN_FAILED);
    }
    end_update(s);
}

void native_writer_other_open(struct native_writer_state *s, int fd, int is_endpoint)
{
    if (fd < 0 || (!is_endpoint && !fd_is_live(s, fd)))
        return;
    /* Re-acquiring a live writer number, or opening this endpoint from any
     * other site, can invalidate ownership of the original stream. */
    native_writer_poison(s, NATIVE_WRITER_FAULT_ALIAS);
}

int native_writer_write_begin(struct native_writer_state *s, int fd, int exact_caller)
{
    if (LOAD(fault) || (!exact_caller && !fd_is_live(s, fd)) ||
        (fd < 0 && LOAD(status) == NATIVE_WRITER_OPEN_FAILED))
        return 0;
    if (!begin_update(s))
        return 0;
    int tracked = exact_caller && fd >= 0 && LOAD(status) == NATIVE_WRITER_OPEN && fd == LOAD(fd);
    if (tracked)
        STORE(inflight, LOAD(inflight) + 1);
    else if (exact_caller || fd_is_live(s, fd))
        native_writer_poison(s, NATIVE_WRITER_FAULT_UNSUPPORTED);
    end_update(s);
    return tracked;
}

void native_writer_write_end(struct native_writer_state *s, long result, uint32_t requested)
{
    if (!begin_update(s))
        return;
    if (result > 0) {
        if ((unsigned long)result > requested)
            native_writer_poison(s, NATIVE_WRITER_FAULT_RESULT);
        else if (!LOAD(fault))
            STORE(total_bytes, LOAD(total_bytes) + (uint32_t)result);
    }
    STORE(inflight, LOAD(inflight) - 1);
    end_update(s);
}

int native_writer_close_begin(struct native_writer_state *s, int fd, int exact_caller)
{
    if (LOAD(fault) || (!exact_caller && !fd_is_live(s, fd)) ||
        (fd < 0 && LOAD(status) == NATIVE_WRITER_OPEN_FAILED))
        return 0;
    if (!begin_update(s))
        return 0;
    int tracked = exact_caller && fd >= 0 && LOAD(status) == NATIVE_WRITER_OPEN && fd == LOAD(fd);
    if (tracked) {
        STORE(status, NATIVE_WRITER_CLOSING);
        if (LOAD(inflight))
            native_writer_poison(s, NATIVE_WRITER_FAULT_OVERLAP);
    } else if (exact_caller || fd_is_live(s, fd)) {
        native_writer_poison(s, NATIVE_WRITER_FAULT_CLOSE);
    }
    end_update(s);
    return tracked;
}

void native_writer_close_end(struct native_writer_state *s, int result)
{
    if (!begin_update(s))
        return;
    if (result != 0)
        native_writer_poison(s, NATIVE_WRITER_FAULT_CLOSE);
    if (!LOAD(fault) && !LOAD(inflight)) {
        STORE(closed_bytes, LOAD(total_bytes));
        STORE(status, NATIVE_WRITER_CLOSED);
    } else {
        STORE(status, NATIVE_WRITER_UNKNOWN);
    }
    end_update(s);
}

void native_writer_untracked_fd_call(struct native_writer_state *s, int fd)
{
    if (fd_is_live(s, fd))
        native_writer_poison(s, NATIVE_WRITER_FAULT_UNSUPPORTED);
}
