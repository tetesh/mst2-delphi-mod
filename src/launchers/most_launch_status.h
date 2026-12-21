#ifndef AA_MOST_LAUNCH_STATUS_H
#define AA_MOST_LAUNCH_STATUS_H

#include "../most/common/menu_reboot_hold.h"

#define AA_MOST_STOCK_PATH "/dev/shmem/aa-permanent-native-most-stock"
#define AA_MOST_ADMITTING_PATH "/dev/shmem/aa-permanent-native-most-admitting"
#define AA_MOST_STOCK_MAGIC "MST2_MOST_STOCK_V1 "
#define AA_MOST_ADMITTING_MAGIC "MST2_MOST_ADMIT_V1 "
#define AA_MOST_LAUNCH_RECORD_BYTES 96u

enum aa_most_launch_reason {
    AA_MOST_DISABLED,
    AA_MOST_ENVIRONMENT,
    AA_MOST_MENU,
    AA_MOST_PIN,
    AA_MOST_RUNTIME,
    AA_MOST_ADMISSION,
    AA_MOST_NATIVE
};

struct aa_most_launch_status {
    uint64_t boot;
    uint32_t pid;
    uint64_t start;
    enum aa_most_launch_reason reason;
};

static inline const char *aa_most_launch_reason_name(enum aa_most_launch_reason reason)
{
    static const char *const names[] = {
        "disabled", "environment", "menu", "pin", "runtime", "admission", "native"
    };
    return names[(unsigned)reason <= AA_MOST_NATIVE ? reason : AA_MOST_ADMISSION];
}

static inline int aa_most_launch_parse(const char *text, size_t size, int admitting,
                                      struct aa_most_launch_status *out)
{
    struct aa_menu_reboot_reader r = {text, text + size};
    if (!aa_menu_reboot_literal(&r, admitting ? AA_MOST_ADMITTING_MAGIC : AA_MOST_STOCK_MAGIC) ||
        !aa_menu_reboot_hex(&r, &out->boot) ||
        r.at == r.end || *r.at == '0' ||
        !aa_menu_reboot_dec(&r, &out->pid, ' ') || !out->pid || out->pid > INT32_MAX ||
        !aa_menu_reboot_hex(&r, &out->start)) return 0;
    for (unsigned reason = admitting ? AA_MOST_NATIVE : AA_MOST_DISABLED;
         reason <= (admitting ? AA_MOST_NATIVE : AA_MOST_ADMISSION); ++reason) {
        struct aa_menu_reboot_reader tail = r;
        if (aa_menu_reboot_literal(&tail, aa_most_launch_reason_name(reason)) &&
            aa_menu_reboot_literal(&tail, "\n") && tail.at == tail.end) {
            out->reason = reason;
            return 1;
        }
    }
    return 0;
}

#endif
