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
    REC_FAULT_MAP
};

struct recovery_fault_record {
    uint32_t boot_hi, boot_lo, origin_leg, leg, origin_ms, sampled_ms;
    uint32_t origin_media, origin_control, last_control, last_media;
    uint32_t stage, tx_done, cleanup, disconnect_state, disconnect_result;
};

int recovery_fault_writer_start(void);
void recovery_fault_writer_stop(void);
unsigned recovery_fault_stage_for_status(const char *status);
void recovery_fault_report(const struct recovery_fault_record *record);
int recovery_fault_writer_error(void);

#endif
