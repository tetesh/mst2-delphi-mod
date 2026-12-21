#ifndef MST2_MENU_REBOOT_HANDOFF_H
#define MST2_MENU_REBOOT_HANDOFF_H

#include "../src/most/common/menu_reboot_hold.h"
#include "../src/most/common/owner_lease.h"
#include "../src/most/common/process_identity.h"
#include "../src/launchers/most_launch_status.h"
#ifdef __QNXNTO__
#include <devctl.h>
#include <sys/procfs.h>
#endif

#define MENU_REBOOT_BOOT "/dev/shmem/aa-permanent-boot.identity"
#define MENU_REBOOT_DISPATCH "/dev/shmem/mst2-menu-reboot.dispatch."

/* SHM records are immutable, exclusively created and read back. QNX SHM has
 * neither rename nor usable fsync. Persistent settings still use their journal. */
static int menu_ram_read(Run *run, const char *relative, void *bytes, size_t capacity,
                         size_t *length, struct stat *observed)
{
    char path[PATH_MAX];
    struct stat before, opened, after;
    if (!join(path, run->root, relative)) return -1;
    if (lstat(path, &before)) return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(before.st_mode) || before.st_uid != geteuid() ||
        (before.st_mode & 07777) != 0600 || before.st_size <= 0 ||
        (uint64_t)before.st_size > capacity) return -1;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return -1;
    size_t used = 0;
    int ok = !fstat(fd, &opened) && same_snapshot(&before, &opened);
    while (ok && used < (size_t)opened.st_size) {
        ssize_t got = read(fd, (char *)bytes + used, (size_t)opened.st_size - used);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { ok = 0; break; }
        used += (size_t)got;
    }
    char extra;
    if (ok && read(fd, &extra, 1) != 0) ok = 0;
    if (close(fd) || lstat(path, &after) || !same_snapshot(&opened, &after)) ok = 0;
    if (!ok) return -1;
    *length = used;
    if (observed) *observed = after;
    return 1;
}

static int menu_ram_publish(Run *run, const char *relative, const void *bytes, size_t length)
{
    char path[PATH_MAX], check[AA_MENU_REBOOT_RECORD_BYTES];
    size_t count;
    struct stat created, named;
    if (!length || length > sizeof check || !join(path, run->root, relative)) return 0;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NONBLOCK, 0600);
    if (fd < 0) return 0;
    int ok = !fstat(fd, &created) && S_ISREG(created.st_mode) &&
             created.st_uid == geteuid() && (created.st_mode & 07777) == 0600;
    if (ok && write(fd, bytes, length) != (ssize_t)length) ok = 0;
    if (close(fd)) ok = 0;
    /* A partial record is deliberately not removed: readers must inhibit TX. */
    return ok && menu_ram_read(run, relative, check, sizeof check, &count, &named) == 1 &&
           created.st_dev == named.st_dev && created.st_ino == named.st_ino &&
           count == length && !memcmp(check, bytes, length);
}

static int menu_ram_unlink(Run *run, const char *relative, const void *expected, size_t length)
{
    char path[PATH_MAX], bytes[AA_MENU_REBOOT_RECORD_BYTES];
    size_t count;
    struct stat readback, named;
    if (menu_ram_read(run, relative, bytes, sizeof bytes, &count, &readback) != 1 ||
        count != length || memcmp(bytes, expected, length) ||
        !join(path, run->root, relative) || lstat(path, &named) ||
        !same_snapshot(&readback, &named)) return 0;
    return !unlink(path);
}

static int menu_read_boot_id(Run *run, uint64_t *value)
{
    char boot[17];
    size_t bytes;
    int result = menu_ram_read(run, MENU_REBOOT_BOOT, boot, sizeof boot, &bytes, NULL);
    if (result != 1)
        return result;
    if (bytes != sizeof boot || boot[16] != '\n')
        return -1;
    boot[16] = ' ';
    struct aa_menu_reboot_reader reader = {boot, boot + sizeof boot};
    return aa_menu_reboot_hex(&reader, value) && reader.at == reader.end ? 1 : -1;
}

static int menu_apply_same_boot(Run *run, const Journal *journal)
{
    char record[AA_MENU_REBOOT_RECORD_BYTES];
    struct aa_menu_reboot_hold hold;
    size_t bytes;
    uint64_t boot;
    int marker = menu_boot_marker(run, journal, 0);
    if (marker != 0)
        return marker;
    int result = menu_read_boot_id(run, &boot);
    if (result < 0 || (result == 1 && boot == journal->apply_boot))
        return result;
    /* A missing configure marker alone cannot release a still-present
     * hold from the boot that started file application. */
    result = menu_ram_read(run, AA_MENU_REBOOT_HOLD_PATH, record, sizeof record, &bytes, NULL);
    if (result != 1)
        return result;
    if (!aa_menu_reboot_parse_hold(record, bytes, &hold))
        return -1;
    return hold.boot == journal->apply_boot;
}

static int menu_reboot_ticket(Run *run, Journal *journal, const char *stage,
                               const char *token, struct aa_menu_reboot_hold *ticket)
{
    char record[AA_MENU_REBOOT_RECORD_BYTES];
    uint64_t boot;
    if (menu_read_boot_id(run, &boot) != 1)
        return 0;
    int n = snprintf(record, sizeof record, AA_MENU_REBOOT_HOLD_MAGIC "%016" PRIx64 " %s %s %s\n",
                     boot, journal->transaction, stage, token);
    return n > 0 && (size_t)n < sizeof record &&
           aa_menu_reboot_parse_hold(record, (size_t)n, ticket);
}

static int menu_reboot_request(Run *run, const struct aa_menu_reboot_hold *ticket,
                                int create, char record[AA_MENU_REBOOT_RECORD_BYTES], size_t *size)
{
    int n = snprintf(record, AA_MENU_REBOOT_RECORD_BYTES,
                     AA_MENU_REBOOT_HOLD_MAGIC "%016" PRIx64 " %s %u %s\n",
                     ticket->boot, ticket->txn, ticket->stage, ticket->token);
    if (n <= 0 || n >= (int)AA_MENU_REBOOT_RECORD_BYTES) return 1;
    *size = (size_t)n;
    char current[AA_MENU_REBOOT_RECORD_BYTES];
    size_t length;
    int read = menu_ram_read(run, AA_MENU_REBOOT_HOLD_PATH, current, sizeof current, &length, NULL);
    if (!read && create)
        return menu_ram_publish(run, AA_MENU_REBOOT_HOLD_PATH, record, *size) ? 0 : 11;
    if (read != 1) return read == 0 ? 13 : 1;
    struct aa_menu_reboot_hold found;
    if (!aa_menu_reboot_parse_hold(current, length, &found)) return 1;
    return aa_menu_reboot_equal(ticket, &found) ? 0 : 13;
}

static int menu_reboot_authority(Run *run, uint64_t boot, struct aa_owner_lease *owner)
{
    char bytes[AA_MENU_REBOOT_RECORD_BYTES];
    size_t length;
    int result = menu_ram_read(run, "/dev/shmem/aa-permanent-native-controller.successor",
                               bytes, sizeof bytes, &length, NULL);
    if (!result)
        result = menu_ram_read(run, "/dev/shmem/aa-permanent-native-controller.authority",
                               bytes, sizeof bytes, &length, NULL);
    if (result != 1 || length != sizeof(*owner)) return 0;
    memcpy(owner, bytes, sizeof(*owner));
    return owner->magic == UINT32_C(0x3732574f) &&
           owner->boot_lo == (uint32_t)boot && owner->boot_hi == (uint32_t)(boot >> 32) &&
           owner->pid && (owner->start_hi || owner->start_lo) &&
           (owner->epoch == 1 || owner->epoch == 2);
}

static int menu_reboot_owner_live(Run *run, uint32_t pid, uint64_t start)
{
#ifdef MST2_MENU_FIXTURE_ROOT
    /* Explicit fixture evidence, unavailable in the production helper. */
    char relative[128], bytes[AA_MENU_REBOOT_RECORD_BYTES], expected[32];
    size_t n;
    snprintf(relative, sizeof relative, "/dev/shmem/mst2-menu-process-%u.identity", pid);
    int found = menu_ram_read(run, relative, bytes, sizeof bytes, &n, NULL);
    int length = snprintf(expected, sizeof expected, "%016" PRIx64 "\n", start);
    if (found) return found == 1 && n == (size_t)length && !memcmp(bytes, expected, n);
#else
    (void)run;

#endif
    return process_identity_check(pid, start) == PROCESS_LIVE_SAME;
}

static uint64_t menu_reboot_current_start(Run *run, uint32_t pid)
{
#ifdef MST2_MENU_FIXTURE_ROOT
    char relative[128], bytes[AA_MENU_REBOOT_RECORD_BYTES];
    size_t size;
    snprintf(relative, sizeof relative, "/dev/shmem/mst2-menu-process-%u.identity", pid);
    int found = menu_ram_read(run, relative, bytes, sizeof bytes, &size, NULL);
    if (found) {
        uint64_t value = 0;
        if (found != 1 || size != 17 || bytes[16] != '\n') return 0;
        for (size_t i = 0; i < 16; ++i) {
            unsigned digit = (unsigned char)bytes[i];
            if (digit >= '0' && digit <= '9') digit -= '0';
            else if (digit >= 'a' && digit <= 'f') digit = digit - 'a' + 10;
            else return 0;
            value = value << 4 | digit;
        }
        return value;
    }
#else
    (void)run;
#endif
    return process_identity_start(pid);
}

static int menu_reboot_stock_image(Run *run, uint32_t pid)
{
    char path[PATH_MAX], image[PATH_MAX];
#ifdef MST2_MENU_FIXTURE_ROOT
    size_t size;
    snprintf(path, sizeof path, "/dev/shmem/mst2-menu-process-%u.image", pid);
    int found = menu_ram_read(run, path, image, sizeof image, &size, NULL);
    if (found) return found == 1 && size == sizeof("/ifs2/Most\n") - 1 &&
                      !memcmp(image, "/ifs2/Most\n", size);
#else
    (void)run;
#endif
    snprintf(path, sizeof path, "/proc/%u/exefile", pid);
    ssize_t bytes = readlink(path, image, sizeof image - 1);
    if (bytes > 0) {
        image[bytes] = 0;
        return !strcmp(image, "/ifs2/Most");
    }
#ifdef __QNXNTO__
    snprintf(path, sizeof path, "/proc/%u/as", pid);
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    union { uint64_t aligned; unsigned char bytes[sizeof(procfs_debuginfo) + PATH_MAX]; } data;
    memset(&data, 0, sizeof data);
    int status = devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &data, sizeof data, NULL);
    int closed = close(fd);
    /* QNX appends its path to the variable-size record. Take the
     * offset in our backing buffer, not the SDK's one-byte path member.
     * MAPDEBUG_BASE can omit the leading slash for this IFS image. */
    const unsigned char *mapped = data.bytes + offsetof(procfs_debuginfo, path);
    return !status && !closed &&
           (!memcmp(mapped, "ifs2/Most", sizeof("ifs2/Most")) ||
            !memcmp(mapped, "/ifs2/Most", sizeof("/ifs2/Most")));
#else
    return 0;
#endif
}

/* A launcher receipt proves this incarnation chose a path that cannot load
 * our module. It is not inferred from missing controller files. Any evidence
 * that native admission may have happened defeats this narrow idle proof. */
static int menu_reboot_stock_idle(Run *run, const struct aa_menu_reboot_hold *ticket)
{
    static const char *const forbidden[] = {
        AA_MOST_ADMITTING_PATH,
        "/dev/shmem/aa-permanent-native-controller.takeover",
        "/dev/shmem/aa-permanent-native-controller.authority",
        "/dev/shmem/aa-permanent-native-controller.successor",
        "/dev/shmem/aa-permanent-native-controller.started",
        "/dev/shmem/aa-permanent-native-controller.spawn-intent",
        "/dev/shmem/aa-permanent-native-controller.page"
    };
    char text[AA_MENU_REBOOT_RECORD_BYTES], again[AA_MENU_REBOOT_RECORD_BYTES];
    size_t bytes, repeated;
    struct aa_most_launch_status idle;
    struct stat status;
    if (menu_ram_read(run, AA_MOST_STOCK_PATH, text, sizeof text, &bytes, NULL) != 1 ||
        !aa_most_launch_parse(text, bytes, 0, &idle) || idle.boot != ticket->boot) return 0;
    /* QNX changes procfs start time across exec. The launcher time is only
     * diagnostic; the positive idle proof instead uses this boot-wide
     * monotonic no-native-admission contract and a stable actual OEM image. */
    uint64_t live_start = menu_reboot_current_start(run, idle.pid);
    if (!live_start || !menu_reboot_stock_image(run, idle.pid)) return 0;
    for (size_t i = 0; i < sizeof forbidden / sizeof forbidden[0]; ++i) {
        char path[PATH_MAX];
        if (!join(path, run->root, forbidden[i]) || !lstat(path, &status) || errno != ENOENT)
            return 0;
    }
    return menu_ram_read(run, AA_MOST_STOCK_PATH, again, sizeof again, &repeated, NULL) == 1 &&
           repeated == bytes && !memcmp(text, again, bytes) &&
           menu_reboot_stock_image(run, idle.pid) &&
           menu_reboot_current_start(run, idle.pid) == live_start;
}

static int menu_reboot_ack(Run *run, const struct aa_menu_reboot_hold *ticket)
{
    char path[AA_MENU_REBOOT_PATH_BYTES], record[AA_MENU_REBOOT_RECORD_BYTES];
    size_t size;
    struct aa_menu_reboot_held held;
    struct aa_owner_lease before, after;
    aa_menu_reboot_held_path(path, ticket);
    if (!menu_reboot_authority(run, ticket->boot, &before) ||
        menu_ram_read(run, path, record, sizeof record, &size, NULL) != 1 ||
        !aa_menu_reboot_parse_held(record, size, &held) ||
        !aa_menu_reboot_equal(ticket, &held.hold) || held.owner_pid != before.pid ||
        held.owner_start != ((uint64_t)before.start_hi << 32 | before.start_lo) ||
        !menu_reboot_owner_live(run, held.owner_pid, held.owner_start) ||
        !menu_reboot_authority(run, ticket->boot, &after) || memcmp(&before, &after, sizeof before))
        return 0;
    return 1;
}

static void menu_reboot_dispatch_path(char path[128], const struct aa_menu_reboot_hold *ticket)
{
    snprintf(path, 128, MENU_REBOOT_DISPATCH "%u.%s", ticket->stage, ticket->token);
}

/* Journal and RAM proof are protected by the same state lock. Publish
 * the persistent intent before the first destination can be replaced. */
static int menu_apply_projection(Run *run, Journal *journal, const struct aa_menu_reboot_hold *ticket)
{
    if (!menu_valid_delta(run, journal, 1))
        return journal->apply_intent == NO_APPLY ? 1 : MENU_APPLY_RECOVERY;
    if (!sync_directory(run->state))
        return error(run, "STATE_WRITE", STATE_PATH), MENU_APPLY_RECOVERY;
    if (journal->apply_intent == NO_APPLY) {
        clear_restart(journal);
        journal->apply_intent = APPLY_IN_PROGRESS;
        journal->apply_boot = ticket->boot;
        strcpy(journal->apply_token, ticket->token);
        if (!persist(run, journal))
            return error(run, "STATE_WRITE", STATE_PATH), MENU_APPLY_RECOVERY;
    }
    return execute(run, journal, 1) ? 12 : MENU_APPLY_RECOVERY;
}

static int menu_applied_receipt(Run *run, const Journal *journal)
{
    struct projection_settings settings;
    /* Also make a prior, potentially interrupted final journal rename
     * durable before an idempotent apply or dispatch acknowledges it. */
    if (!sync_directory(run->state))
        return error(run, "STATE_WRITE", STATE_PATH);
    return menu_settings_pin(run, &journal->current, 1, &settings) &&
           menu_video_id(settings.active_video_profile) != NULL;
}

static int menu_reboot_handoff(Run *run, Journal *journal, const char *action,
                                const char *stage, const char *token)
{
    struct aa_menu_reboot_hold ticket;
    char record[AA_MENU_REBOOT_RECORD_BYTES], reservation[128], current[AA_MENU_REBOOT_RECORD_BYTES];
    size_t size, length;
    int aborting = !strcmp(action, "--menu-reboot-abort");
    int reserve = !strcmp(action, "--menu-reboot-reserve");
    int applying = !strcmp(action, "--menu-reboot-apply");
    int preapplied = journal->apply_intent == APPLIED_WAITING_REBOOT;
    /* Old clients may clean up their own stage-two token. New dispatch
     * authority is granted only for the explicit save on this boot. */
    if (!aborting && strcmp(stage, "1"))
        return 0;
    if (!menu_reboot_ticket(run, journal, stage, token, &ticket))
        return error(run, "MENU_REBOOT_IDENTITY", MENU_REBOOT_BOOT), 1;
    if (journal->apply_intent != NO_APPLY &&
        (ticket.stage != 1 || journal->apply_boot != ticket.boot ||
         strcmp(journal->apply_token, ticket.token)))
        return 13;
    if (ticket.stage == 1 &&
        ((!preapplied && journal->operation != CONFIGURE) ||
         menu_boot_marker(run, journal, 0) != 1))
        return journal->apply_intent == NO_APPLY ? 1 : MENU_APPLY_RECOVERY;
    if (aborting && journal->apply_intent != NO_APPLY)
        return MENU_APPLY_RECOVERY;
    int request = menu_reboot_request(run, &ticket,
            !aborting && !reserve && !applying && journal->apply_intent == NO_APPLY, record, &size);
    if (request) return request;
    menu_reboot_dispatch_path(reservation, &ticket);
    int dispatched = menu_ram_read(run, reservation, current, sizeof current, &length, NULL);
    if (dispatched < 0) return 1;
    if (dispatched == 1 && (length != size || memcmp(current, record, size))) return 13;
    if (aborting) {
        /* The Java caller has atomically proved its runnable never entered DSI.
         * A stale caller cannot remove a newer request because token is exact. */
        if (dispatched && !menu_ram_unlink(run, reservation, record, size)) return 1;
        if (!menu_ram_unlink(run, AA_MENU_REBOOT_HOLD_PATH, record, size)) return 1;
        /* ACK cleanup is optional after cancellation. Its publisher may be
         * between O_EXCL and completion; a unique canceled token cannot grant
         * any replacement request, so that race must not keep TX inhibited. */
        char ack_path[AA_MENU_REBOOT_PATH_BYTES];
        aa_menu_reboot_held_path(ack_path, &ticket);
        int ack = menu_ram_read(run, ack_path, current, sizeof current, &length, NULL);
        if (ack == 1) {
            struct aa_menu_reboot_held held;
            if (aa_menu_reboot_parse_held(current, length, &held) &&
                aa_menu_reboot_equal(&ticket, &held.hold)) {
                int removed = menu_ram_unlink(run, ack_path, current, length);
                (void)removed;
            }
        }
        return 0;
    }
    if (applying && preapplied)
        return menu_applied_receipt(run, journal) ? 12 : MENU_APPLY_RECOVERY;
    if (dispatched) return 13;
    if (reserve && !preapplied)
        return journal->apply_intent == NO_APPLY ? 11 : MENU_APPLY_RECOVERY;
    if (!menu_reboot_ack(run, &ticket) && !menu_reboot_stock_idle(run, &ticket)) return 11;
    if (applying)
        return menu_apply_projection(run, journal, &ticket);
    if (!reserve) return 12;
    if (!menu_applied_receipt(run, journal)) return MENU_APPLY_RECOVERY;
    if (!menu_ram_publish(run, reservation, record, size)) return 13;
    return 12;
}
/* Optional diagnostics never participate in authorization or block reboot. */
static void menu_reboot_diagnostic(Run *run, Journal *journal, const char *action,
                                    const char *stage, const char *token, int code)
{
    const char *relative = "/dev/shmem/mst2-menu-reboot.status";
    char path[PATH_MAX], record[512];
    struct stat named, opened;
    struct aa_menu_reboot_hold ticket;
    if (!*run->root || !menu_reboot_ticket(run, journal, stage, token, &ticket) ||
        !join(path, run->root, relative)) return;
    int absent = lstat(path, &named) != 0;
    if ((!absent && (!S_ISREG(named.st_mode) || named.st_uid != geteuid() ||
         (named.st_mode & 07777) != 0600)) || (absent && errno != ENOENT)) return;
    int n = snprintf(record, sizeof record,
                     "boot=%016" PRIx64 " txn=%s stage=%u token=%s action=%s code=%d end=1\n",
                     ticket.boot, ticket.txn, ticket.stage, ticket.token, action, code);
    if (n <= 0 || (size_t)n >= sizeof record) return;
    int fd = open(path, O_WRONLY | O_NONBLOCK | (absent ? O_CREAT | O_EXCL : 0), 0600);
    if (fd < 0) return;
    int ok = !fstat(fd, &opened) && S_ISREG(opened.st_mode) && opened.st_uid == geteuid() &&
             (opened.st_mode & 07777) == 0600 &&
             (absent || (named.st_dev == opened.st_dev && named.st_ino == opened.st_ino));
    if (ok && ftruncate(fd, 0) == 0) {
        ssize_t written = write(fd, record, (size_t)n);
        if (written != n) ok = 0;
    }
    int closed = close(fd);
    (void)closed;
    (void)ok;
}

#endif
