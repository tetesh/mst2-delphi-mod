/* QNX/ARM stand-only logging for screen-cda fatal signals. */
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

typedef uintptr_t (*map_io_fn)(size_t, uint64_t);
typedef void *(*map_memory_fn)(void *, size_t, int, int, uint64_t);

static struct sigaction previous_bus;
static struct sigaction previous_segv;
static struct sigaction default_action;
static sigset_t bus_signal;
static sigset_t segv_signal;
static unsigned active_fatal_signal;
static unsigned map_samples_left = 32;
static map_io_fn original_map_io;
static map_memory_fn original_map_memory;
static const char hex_digits[] = "0123456789abcdef";

static char *append_text(char *out, const char *text)
{
    while (*text)
        *out++ = *text++;
    return out;
}

static char *append_word_digits(char *out, uint32_t value)
{
    for (unsigned shift = 32; shift != 0; ) {
        shift -= 4;
        *out++ = hex_digits[(value >> shift) & 15u];
    }
    return out;
}

static char *append_hex(char *out, const char *label, uint32_t value)
{
    out = append_text(out, label);
    out = append_text(out, "0x");
    return append_word_digits(out, value);
}

static void emit_line(char *buffer, char *end)
{
    *end++ = '\n';
    (void)write(STDERR_FILENO, buffer, (size_t)(end - buffer));
}

static int take_map_sample(void)
{
    unsigned available = __atomic_load_n(&map_samples_left, __ATOMIC_RELAXED);
    while (available) {
        if (__atomic_compare_exchange_n(&map_samples_left, &available, available - 1, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return 1;
    }
    return 0;
}

static void emit_mapping(const char *kind, uint64_t physical, size_t length,
                         uintptr_t result, int result_errno)
{
    if (!take_map_sample())
        return;
    char line[128];
    char *out = append_text(line, "SCREEN_MMAP ");
    out = append_text(out, kind);
    out = append_hex(out, " paddr=", (uint32_t)(physical >> 32));
    out = append_word_digits(out, (uint32_t)physical);
    out = append_hex(out, " len=", (uint32_t)length);
    out = append_hex(out, " va=", (uint32_t)result);
    out = append_hex(out, " errno=", (uint32_t)result_errno);
    emit_line(line, out);
}

uintptr_t mmap_device_io(size_t length, uint64_t physical)
{
    map_io_fn next = __atomic_load_n(&original_map_io, __ATOMIC_RELAXED);
    if (!next) {
        int saved_errno = errno;
        next = dlsym(RTLD_NEXT, "mmap_device_io");
        errno = saved_errno;
    }
    if (!next) {
        errno = ENOSYS;
        return (uintptr_t)MAP_DEVICE_FAILED;
    }
    uintptr_t result = next(length, physical);
    int result_errno = errno;
    emit_mapping("io", physical, length, result, result_errno);
    errno = result_errno;
    return result;
}

void *mmap_device_memory(void *hint, size_t length, int prot, int flags, uint64_t physical)
{
    map_memory_fn next = __atomic_load_n(&original_map_memory, __ATOMIC_RELAXED);
    if (!next) {
        int saved_errno = errno;
        next = dlsym(RTLD_NEXT, "mmap_device_memory");
        errno = saved_errno;
    }
    if (!next) {
        errno = ENOSYS;
        return MAP_FAILED;
    }
    void *result = next(hint, length, prot, flags, physical);
    int result_errno = errno;
    emit_mapping("memory", physical, length, (uintptr_t)result, result_errno);
    errno = result_errno;
    return result;
}

static _Noreturn void terminate_fault(int signo, int saved_errno, int forward_previous)
{
    const struct sigaction *previous = signo == SIGBUS ? &previous_bus : &previous_segv;
    const sigset_t *unblock = signo == SIGBUS ? &bus_signal : &segv_signal;
    if (forward_previous && sigaction(signo, previous, NULL) == 0) {
        (void)sigprocmask(SIG_UNBLOCK, unblock, NULL);
        errno = saved_errno;
        (void)raise(signo);
    }

    /* A returning or ignored prior action must not resume the faulted code. */
    if (sigaction(signo, &default_action, NULL) == 0) {
        (void)sigprocmask(SIG_UNBLOCK, unblock, NULL);
        (void)raise(signo);
    }
    _exit(128 + signo);
}

static void emit_fault_code(uintptr_t pc, uintptr_t fault_address, uintptr_t reported_pc)
{
    const uintptr_t page_mask = ~(uintptr_t)0xfff;
    pc &= ~(uintptr_t)1;
    if (pc < 4096 || pc != (reported_pc & ~(uintptr_t)1) ||
        (pc & page_mask) == (fault_address & page_mask))
        return;

    /* Keep all 32 bytes on the page of the instruction already executed. */
    uintptr_t start = pc & ~(uintptr_t)31;
    const volatile unsigned char *code = (const volatile unsigned char *)start;
    char line[128];
    char *out = append_text(line, "SCREEN_FAULT_CODE");
    out = append_hex(out, " start=", (uint32_t)start);
    out = append_text(out, " bytes=");
    for (unsigned i = 0; i < 32; ++i) {
        unsigned byte = code[i];
        *out++ = hex_digits[byte >> 4];
        *out++ = hex_digits[byte & 15u];
    }
    emit_line(line, out);
}

static void observe_fault(int signo, siginfo_t *info, void *raw_context)
{
    int saved_errno = errno;
    unsigned no_fatal_signal = 0;
    if (!__atomic_compare_exchange_n(&active_fatal_signal, &no_fatal_signal,
                                     (unsigned)signo, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        terminate_fault((int)no_fatal_signal, saved_errno, 0);

    const ucontext_t *context = raw_context;
    const ARM_CPU_REGISTERS *cpu = context ? &context->uc_mcontext.cpu : NULL;
    int code = info ? info->si_code : SI_NOINFO;
    int has_fault_info = info && code > 0 && code != SI_NOINFO;
    char line[192];
    char *out = append_text(line, "SCREEN_FAULT");
    out = append_hex(out, " sig=", (uint32_t)signo);
    out = append_hex(out, " code=", (uint32_t)code);
    out = append_hex(out, " addr=", has_fault_info ? (uint32_t)(uintptr_t)info->si_addr : 0);
    out = append_hex(out, " pc=", cpu ? cpu->gpr[ARM_REG_PC] : 0);
    out = append_hex(out, " lr=", cpu ? cpu->gpr[ARM_REG_LR] : 0);
    out = append_hex(out, " sp=", cpu ? cpu->gpr[ARM_REG_SP] : 0);
    out = append_hex(out, " spsr=", cpu ? cpu->spsr : 0);
    out = append_hex(out, " fault_pc=", has_fault_info ? (uint32_t)(uintptr_t)info->si_fltip : 0);
    out = append_hex(out, " fault_no=", has_fault_info ? (uint32_t)info->si_fltno : 0);
    emit_line(line, out);

    if (cpu && has_fault_info)
        emit_fault_code(cpu->gpr[ARM_REG_PC], (uintptr_t)info->si_addr, (uintptr_t)info->si_fltip);
    terminate_fault(signo, saved_errno, 1);
}

static void emit_base(const char *label, void *symbol)
{
    Dl_info info;
    if (!symbol || dladdr(symbol, &info) == 0)
        return;
    char line[96];
    char *out = append_text(line, "SCREEN_FAULT_BASE ");
    out = append_text(out, label);
    out = append_hex(out, " base=", (uint32_t)(uintptr_t)info.dli_fbase);
    out = append_hex(out, " symbol=", (uint32_t)(uintptr_t)symbol);
    emit_line(line, out);
}

__attribute__((constructor))
static void install_observer(void)
{
    int saved_errno = errno;
    __atomic_store_n(&original_map_io, (map_io_fn)dlsym(RTLD_NEXT, "mmap_device_io"), __ATOMIC_RELAXED);
    __atomic_store_n(&original_map_memory, (map_memory_fn)dlsym(RTLD_NEXT, "mmap_device_memory"),
                     __ATOMIC_RELAXED);
    default_action.sa_handler = SIG_DFL;
    (void)sigemptyset(&default_action.sa_mask);
    (void)sigemptyset(&bus_signal);
    (void)sigemptyset(&segv_signal);
    (void)sigaddset(&bus_signal, SIGBUS);
    (void)sigaddset(&segv_signal, SIGSEGV);

    struct sigaction action;
    action.sa_sigaction = observe_fault;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    (void)sigemptyset(&action.sa_mask);
    (void)sigaddset(&action.sa_mask, SIGPIPE);
    int bus = sigaction(SIGBUS, &action, &previous_bus);
    int segv = sigaction(SIGSEGV, &action, &previous_segv);
    char line[96];
    char *out = append_text(line, "SCREEN_FAULT_OBSERVER_INSTALLED");
    out = append_hex(out, " bus=", (uint32_t)bus);
    out = append_hex(out, " segv=", (uint32_t)segv);
    emit_line(line, out);

    emit_base("observer", (void *)observe_fault);
    emit_base("main", dlsym(RTLD_DEFAULT, "main"));
    emit_base("screen_create_context", dlsym(RTLD_DEFAULT, "screen_create_context"));
    emit_base("wfdCreateDevice", dlsym(RTLD_DEFAULT, "wfdCreateDevice"));
    emit_base("DTS_Client_Get_Frontend", dlsym(RTLD_DEFAULT, "DTS_Client_Get_Frontend"));
    emit_base("write", (void *)write);
    errno = saved_errno;
}
