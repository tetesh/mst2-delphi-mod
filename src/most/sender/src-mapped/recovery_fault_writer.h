#ifndef AA_RECOVERY_FAULT_WRITER_H
#define AA_RECOVERY_FAULT_WRITER_H

#include <stdint.h>

enum recovery_fault_stage {
    REC_FAULT_REVOKED = 1,
    REC_FAULT_WAIT_TX,
    REC_FAULT_WAIT_CLEANUP,
    REC_FAULT_QUARANTINED,
    REC_FAULT_CLEAN,
    REC_FAULT_NEGOTIATING,
    REC_FAULT_WAIT_SOURCE,
    REC_FAULT_SLATE,
    REC_FAULT_MAP,
    REC_FAULT_STARTUP_RETRY,
    REC_FAULT_STARTUP_READY,
    REC_FAULT_STARTUP_BLOCKED
};

/* Distinct from existing client-side control reasons (1..12). */
enum recovery_startup_reason {
    REC_CONTROL_IO_UNAVAILABLE = 13,
    REC_STARTUP_CONTROL_PAGE,
    REC_STARTUP_FOCUS_PAGE,
    REC_STARTUP_TX_EXECUTOR,
    REC_STARTUP_SESSION,
    REC_STARTUP_CM_SETUP,
    REC_STARTUP_SPAWN_INTENT,
    REC_STARTUP_SPAWN,
    REC_STARTUP_CLOCK,
    REC_STARTUP_AUTHORITY,
    REC_STARTUP_CM_REFUSED,
};

enum recovery_clean_result {
    REC_CLEAN_NONE, REC_CLEAN_ACCEPTED, REC_CLEAN_TX_UNPROVEN, REC_CLEAN_CHILD_GONE,
    REC_CLEAN_ROUTE_LOST, REC_CLEAN_REPLY_CHANGED, REC_CLEAN_CLOCK_INVALID,
    REC_CLEAN_UNSTAMPED, REC_CLEAN_FUTURE, REC_CLEAN_STALE, REC_CLEAN_REFUSED,
    REC_CLEAN_MISSING, REC_CLEAN_GUARDED, REC_CLEAN_RETIRE_UNPROVEN
};

struct recovery_clean_check {
    uint32_t result, loop_ms, checked_ms, reply_ms, reply_generation;
    uint32_t reply_state, reply_detail, command_flags, client_pid;
};

struct recovery_fault_record {
    uint32_t boot_hi, boot_lo, origin_leg, leg, origin_ms, sampled_ms;
    uint32_t origin_media, origin_control, last_control, last_media;
    uint32_t stage, tx_done, cleanup, disconnect_state, disconnect_result;
    uint32_t aa_frames, carplay_frames, slate_frames;
    uint32_t tx_job, tx_state, tx_error, tx_close_errno;
    struct recovery_clean_check clean_check;
};

int recovery_fault_writer_start(void);
void recovery_fault_writer_stop(void);
unsigned recovery_fault_stage_for_status(const char *status);
const char *recovery_clean_result_name(uint32_t result);
void recovery_fault_report(const struct recovery_fault_record *record);
int recovery_fault_writer_error(void);

#endif
