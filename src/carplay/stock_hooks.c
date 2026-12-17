#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "stock_hooks.h"
#include "live_receiver.h"

#include <pthread.h>
#include <string.h>

struct stock_entrypoints {
    cp_ref (*info)(void *, cp_ref, void *, void *);
    int (*setup)(void *, cp_ref, cp_ref *);
    void (*teardown)(void *, cp_ref, int, unsigned char *);
    int (*security)(void *, const uint8_t *, const uint8_t *);
};

enum callback_role { SETUP_CALL, SECURITY_CALL, FULL_TEARDOWN_CALL };

/* Each intercepted call owns one stack record until the original returns.
 * The lock protects the list and the single optional auth/video owner. Since
 * records are live only while a call is in progress, invalidations require no
 * bounded cache of pointers to dead or potentially reused sessions. */
struct callback {
    struct callback *next;
    void *session;
    enum callback_role role;
    int revoked;
};

static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static struct stock_entrypoints stock;
static struct cp_cf plist;
static struct cp_aid10 offer;
static struct callback *pending;
static void *auth_owner;
static cp_ref streams_key;
static pthread_key_t internal_command;
static int extended;
static int (*command_sender)(void *, cp_ref, void *, void *);

/* The worker can call OEM SendCommand without the state lock. Synchronous
 * reentry on that thread uses the stock callbacks without optional effects,
 * so it cannot block a joining owner on state_lock or join itself. */
static int send_from_worker(void *session, cp_ref command, void *completion, void *context)
{
    void *previous = pthread_getspecific(internal_command);
    int status;
    if (pthread_setspecific(internal_command, &internal_command) != 0)
        return -1;
    status = command_sender(session, command, completion, context);
    pthread_setspecific(internal_command, previous);
    return status;
}

static struct cp111_backend verified_backend;
static int provider_ready;

/* Verifying stock identity enables auth even if the ring provider cannot yet
 * start. The provider can be installed later without a second auth identity. */
static int prepare_extension(const struct cp_cf *cf, const struct cp111_backend *backend)
{
    if (!cf || !backend || !cf->string || !cf->release)
        return 0;
    plist = *cf;
    streams_key = plist.string(NULL, "streams", 0x08000100u);
    if (!streams_key)
        return 0;
    if (pthread_key_create(&internal_command, NULL) != 0) {
        plist.release(streams_key);
        streams_key = NULL;
        return 0;
    }
    verified_backend = *backend;
    command_sender = verified_backend.send_command;
    if (command_sender)
        verified_backend.send_command = send_from_worker;
    offer.cf = &plist;
    extended = 1;
    return 1;
}

static int start_provider(const char *ring_path, const char *fault_dir, uint64_t boot)
{
    const struct cp_aid10_receiver *provider;
    if (!provider_ready && cp111_live_init(&verified_backend, &plist, ring_path, fault_dir, boot) &&
        (provider = cp111_live_receiver())) {
        offer.receiver = *provider;
        provider_ready = 1;
    }
    return provider_ready;
}

#if defined(CP111_MODULE_TEST)
static void resolve_stock(void)
{
    /* Test entry points are installed before callbacks begin. */
}

static void ensure_provider(void)
{
    /* Tests explicitly install a backend and paths through cp111_test_start. */
}

int cp111_test_start(const struct cp_cf *cf, const struct cp111_backend *backend,
                     cp_ref (*info)(void *, cp_ref, void *, void *),
                     int (*setup)(void *, cp_ref, cp_ref *),
                     void (*teardown)(void *, cp_ref, int, unsigned char *),
                     int (*security)(void *, const uint8_t *, const uint8_t *),
                     const char *ring_path, const char *fault_dir, uint64_t boot)
{
    int ready = 0;
    pthread_mutex_lock(&state_lock);
    if (!extended) {
        stock = (struct stock_entrypoints){info, setup, teardown, security};
        prepare_extension(cf, backend);
    }
    if (extended && !provider_ready)
        ready = start_provider(ring_path, fault_dir, boot);
    pthread_mutex_unlock(&state_lock);
    return ready;
}
#else
#include "cp111_most_wire.h"
#include "recovery_fault_record.h"
#include "ring_posix.h"
#include "sha256.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int same_file(const struct stat *a, const struct stat *b)
{
    return S_ISREG(b->st_mode) && a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           a->st_size == b->st_size && a->st_mode == b->st_mode && a->st_uid == b->st_uid &&
           a->st_gid == b->st_gid && a->st_ctime == b->st_ctime && a->st_mtime == b->st_mtime;
}

struct pinned_symbol {
    const char *name;
    uint32_t va;
};

static const struct pinned_symbol airplay_symbols[] = {
    {"AirPlayCopyServerInfo", 65452},
    {"AirPlayReceiverSessionSetup", 91616},
    {"AirPlayReceiverSessionTearDown", 89272},
    {"AirPlayReceiverSessionSetSecurityInfo", 100688},
    {"AirPlayReceiverSessionSendCommand", 96792},
    {"AirPlay_DeriveAESKeySHA512ForScreen", 115524}
};

static const struct pinned_symbol support_symbols[] = {
    {"ServerSocketOpen", 463532},
    {"AES_CTR_Init", 125792},
    {"AES_CTR_Final", 124520},
    {"AES_CTR_Update", 124604}
};

static uint32_t u16le(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

static uint32_t u32le(const unsigned char *p)
{
    return u16le(p) | u16le(p + 2) << 16;
}

/* Translate the symbol's ELF32 virtual address through an executable PT_LOAD,
 * independent of whether the linker gave that segment equal file and VAs. */
static const unsigned char *entry_image(const unsigned char *file, size_t size, uint32_t va)
{
    uint32_t table, stride, count;
    if (size < 52 || memcmp(file, "\177ELF\1\1\1", 7) ||
        u16le(file + 16) != 3 || u16le(file + 18) != 40)
        return NULL;
    table = u32le(file + 28);
    stride = u16le(file + 42);
    count = u16le(file + 44);
    if (table > size || stride != 32 || count > (size - table) / stride)
        return NULL;

    for (uint32_t i = 0; i < count; ++i) {
        const unsigned char *segment = file + table + i * stride;
        uint32_t offset = u32le(segment + 4), start = u32le(segment + 8);
        uint32_t length = u32le(segment + 16);
        if (u32le(segment) == 1 && (u32le(segment + 24) & 1) &&
            offset <= size && length <= size - offset && va >= start &&
            length >= 16 && va - start <= length - 16)
            return file + offset + (va - start);
    }
    return NULL;
}

static int digest_matches(const unsigned char *file, size_t size, const char *expected)
{
    static const char hex[] = "0123456789abcdef";
    Sha256 sha;
    unsigned char digest[32];
    sha256_init(&sha);
    sha256_update(&sha, file, size);
    sha256_final(&sha, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i) {
        if (expected[i * 2] != hex[digest[i] >> 4] || expected[i * 2 + 1] != hex[digest[i] & 15])
            return 0;
    }
    return 1;
}

static void *stock_symbol(void *library, const char *name)
{
    Dl_info this_module, original;
    void *const found = library ? dlsym(library, name) : NULL;
    if (!found || !dladdr((void *)stock_symbol, &this_module) || !dladdr(found, &original) ||
        !original.dli_fbase || !this_module.dli_fbase ||
        original.dli_fbase == this_module.dli_fbase)
        return NULL;
    return found;
}

static int verify_library(void *library, size_t size, const char *digest,
                          const struct pinned_symbol *symbols, unsigned count)
{
    Dl_info loaded, symbol_info;
    struct stat expected, current;
    unsigned char *file = NULL;
    int fd = -1, verified = 0, flags = O_RDONLY | O_NONBLOCK;
    void *first = stock_symbol(library, symbols[0].name);

    if (!first || !dladdr(first, &loaded) || !loaded.dli_fname || loaded.dli_fname[0] != '/' ||
        stat(loaded.dli_fname, &expected) != 0 || !S_ISREG(expected.st_mode) ||
        expected.st_size != (off_t)size)
        return 0;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    fd = open(loaded.dli_fname, flags);
    if (fd < 0 || fstat(fd, &current) != 0 || !same_file(&expected, &current))
        goto done;
    file = malloc(size);
    if (!file)
        goto done;
    for (size_t read_bytes = 0; read_bytes < size;) {
        ssize_t got = read(fd, file + read_bytes, size - read_bytes);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            goto done;
        read_bytes += (size_t)got;
    }
    if (!digest_matches(file, size, digest))
        goto done;

    for (unsigned i = 0; i < count; ++i) {
        void *address = stock_symbol(library, symbols[i].name);
        const unsigned char *entry = entry_image(file, size, symbols[i].va);
        if (!address || !entry || !dladdr(address, &symbol_info) ||
            symbol_info.dli_fbase != loaded.dli_fbase || !symbol_info.dli_fname ||
            stat(symbol_info.dli_fname, &current) != 0 || !same_file(&expected, &current) ||
            (uintptr_t)address - (uintptr_t)loaded.dli_fbase != symbols[i].va ||
            memcmp(address, entry, 16))
            goto done;
    }
    verified = fstat(fd, &current) == 0 && same_file(&expected, &current) &&
               stat(loaded.dli_fname, &current) == 0 && same_file(&expected, &current);
done:
    free(file);
    if (fd >= 0 && close(fd) != 0)
        verified = 0;
    return verified;
}

static int session_peer(void *session, struct sockaddr_storage *storage)
{
    const unsigned char *raw;
    if (!session || !storage)
        return 0;
    raw = (const unsigned char *)session + 72;
    memset(storage, 0, sizeof(*storage));
    if (raw[1] == AF_INET && raw[0] == sizeof(struct sockaddr_in)) {
        struct sockaddr_in ip;
        memcpy(&ip, raw, sizeof(ip));
        if (ip.sin_addr.s_addr == INADDR_ANY)
            return 0;
        ip.sin_port = 0;
        memcpy(storage, &ip, sizeof(ip));
    } else if (raw[1] == AF_INET6 && raw[0] == sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 ip;
        memcpy(&ip, raw, sizeof(ip));
        if (IN6_IS_ADDR_UNSPECIFIED(&ip.sin6_addr))
            return 0;
        ip.sin6_port = 0;
        ip.sin6_flowinfo = 0;
        memcpy(storage, &ip, sizeof(ip));
    } else {
        return 0;
    }
    return 1;
}

static void initialize_stock(void)
{
    struct cp_cf cf;
    struct cp111_backend backend = {0};
#ifdef RTLD_NOLOAD
    backend.airplay = dlopen("libAirPlay.so", RTLD_LAZY | RTLD_NOLOAD);
    backend.support = dlopen("libAirPlaySupport.so", RTLD_LAZY | RTLD_NOLOAD);
#endif
    stock.info = (__typeof__(stock.info))stock_symbol(backend.airplay, airplay_symbols[0].name);
    stock.setup = (__typeof__(stock.setup))stock_symbol(backend.airplay, airplay_symbols[1].name);
    stock.teardown = (__typeof__(stock.teardown))stock_symbol(backend.airplay, airplay_symbols[2].name);
    stock.security = (__typeof__(stock.security))stock_symbol(backend.airplay, airplay_symbols[3].name);
    if (!stock.info || !stock.setup || !stock.teardown || !stock.security || !backend.support ||
        !verify_library(backend.airplay, 160384,
                        "ff1f00e43394c451c8578e4f7e237d0a58ebe9916a8d7b3e25e6132ff8392791",
                        airplay_symbols, sizeof(airplay_symbols) / sizeof(airplay_symbols[0])) ||
        !verify_library(backend.support, 671036,
                        "464877138ba69efe1e4c0818bcdf508717a8c07d5b8d022abad2d094f0acea82",
                        support_symbols, sizeof(support_symbols) / sizeof(support_symbols[0])) ||
        cp_bind_cf(&cf, backend.support) != 0)
        return;
    backend.listen = (__typeof__(backend.listen))stock_symbol(backend.support, support_symbols[0].name);
    backend.send_command = (__typeof__(backend.send_command))stock_symbol(backend.airplay, airplay_symbols[4].name);
    backend.peer = session_peer;
    if (backend.listen && backend.send_command)
        prepare_extension(&cf, &backend);
}

static void ensure_provider(void)
{
    uint64_t boot;
    if (!provider_ready && aa_ring_read_boot(AA_RING_BOOT_PATH, &boot) == 0)
        start_provider(CP111_MOST_OUTPUT_PATH, AA_RECOVERY_FAULT_DIRECTORY, boot);
}

static void resolve_stock(void)
{
    static pthread_once_t resolve_once = PTHREAD_ONCE_INIT;
    pthread_once(&resolve_once, initialize_stock);
}
#endif

static int use_extension(void)
{
    return extended && !pthread_getspecific(internal_command);
}

static void invalidate(void *session, int all)
{
    for (struct callback *call = pending; call; call = call->next) {
        if (call->session == session &&
            (call->role == SETUP_CALL || (all && call->role == SECURITY_CALL)))
            call->revoked = 1;
    }
}

static void link_call(struct callback *call, void *session, enum callback_role role)
{
    *call = (struct callback){.next = pending, .session = session, .role = role};
    for (struct callback *other = pending; other; other = other->next) {
        if (other->session != session)
            continue;
        if (other->role == FULL_TEARDOWN_CALL)
            call->revoked = 1;
        if (role == SECURITY_CALL && other->role == SECURITY_CALL)
            other->revoked = 1;
    }
    pending = call;
}

static void unlink_call(struct callback *call)
{
    struct callback **link = &pending;
    while (*link != call)
        link = &(*link)->next;
    *link = call->next;
}

/* A terminal worker or a prior live auth transition has already released
 * its endpoint. Clear only the answer retained for SETUP duplicates. */
static void clear_answer(void)
{
    offer.session = NULL;
    offer.connection_id = 0;
    offer.port = 0;
}

static void reap_worker(void)
{
    if (cp111_live_finished())
        clear_answer();
}

static void forget_auth(void *session)
{
    if (auth_owner && auth_owner == session) {
        cp111_live_forget(session);
        clear_answer();
        auth_owner = NULL;
    }
}

cp_ref AirPlayCopyServerInfo(void *server, cp_ref properties, void *peer, void *status)
{
    cp_ref info;
    resolve_stock();
    if (!stock.info)
        return NULL;
    info = stock.info(server, properties, peer, status);
    if (info && use_extension()) {
        pthread_mutex_lock(&state_lock);
        ensure_provider();
        reap_worker();
        cp_aid10_offer(&offer, NULL, info);
        pthread_mutex_unlock(&state_lock);
    }
    return info;
}

int AirPlayReceiverSessionSetup(void *session, cp_ref request, cp_ref *response)
{
    struct callback call;
    int status, optional;
    resolve_stock();
    if (!stock.setup)
        return -1;
    optional = use_extension();
    if (optional) {
        pthread_mutex_lock(&state_lock);
        link_call(&call, session, SETUP_CALL);
        pthread_mutex_unlock(&state_lock);
    }
    status = stock.setup(session, request, response);
    if (optional) {
        pthread_mutex_lock(&state_lock);
        unlink_call(&call);
        if (!call.revoked && status == 0 && response && *response) {
            ensure_provider();
            reap_worker();
            cp_aid10_setup(&offer, session, request, *response);
        }
        pthread_mutex_unlock(&state_lock);
    }
    return status;
}

static int is_full_stop(cp_ref request)
{
    cp_ref streams;
    if (!request)
        return 1;
    if (plist.type(request) != plist.dict_type())
        return 0;
    streams = plist.get(request, streams_key);
    return !streams || (plist.type(streams) == plist.array_type() && plist.count(streams) == 0);
}

void AirPlayReceiverSessionTearDown(void *session, cp_ref request, int reason, unsigned char *done)
{
    struct callback call;
    int full = 0;

    resolve_stock();
    if (use_extension()) {
        pthread_mutex_lock(&state_lock);
        full = is_full_stop(request);
        if (full) {
            link_call(&call, session, FULL_TEARDOWN_CALL);
            invalidate(session, 1);
            forget_auth(session);
        } else {
            reap_worker();
            cp_aid10_teardown(&offer, session, request);
        }
        pthread_mutex_unlock(&state_lock);
    }
    if (stock.teardown)
        stock.teardown(session, request, reason, done);
    if (full) {
        pthread_mutex_lock(&state_lock);
        unlink_call(&call);
        pthread_mutex_unlock(&state_lock);
    }
}

static void wipe_key(uint8_t key[16])
{
    volatile uint8_t *out = key;
    for (unsigned i = 0; i < 16; ++i)
        out[i] = 0;
}

int AirPlayReceiverSessionSetSecurityInfo(void *session, const uint8_t *key, const uint8_t *iv)
{
    struct callback call;
    uint8_t saved[16] = {0};
    int status, optional;

    resolve_stock();
    if (!stock.security)
        return -1;
    optional = use_extension();
    if (optional) {
        if (key)
            memcpy(saved, key, sizeof(saved));
        pthread_mutex_lock(&state_lock);
        link_call(&call, session, SECURITY_CALL);
        pthread_mutex_unlock(&state_lock);
    }
    status = stock.security(session, key, iv);
    if (optional) {
        pthread_mutex_lock(&state_lock);
        unlink_call(&call);
        if (!call.revoked) {
            if (status != 0) {
                if (auth_owner && auth_owner == session) {
                    invalidate(session, 1);
                    forget_auth(session);
                }
            } else if (session && key && (!auth_owner || auth_owner == session)) {
                ensure_provider();
                if (cp111_live_security(session, saved) > 0) {
                    invalidate(session, 0);
                    clear_answer();
                    auth_owner = session;
                }
            }
        }
        pthread_mutex_unlock(&state_lock);
    }
    wipe_key(saved);
    return status;
}

int cp111_first_fault(struct cp111_stage_record *out)
{
    int found = 0;
    resolve_stock();
    if (use_extension()) {
        pthread_mutex_lock(&state_lock);
        found = cp111_live_first_fault(out);
        pthread_mutex_unlock(&state_lock);
    }
    return found;
}
