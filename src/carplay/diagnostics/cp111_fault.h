#ifndef CP111_FAULT_H
#define CP111_FAULT_H

#include "cp111_trace.h"

#define CP111_FAULT_MEDIA_LIMIT 768u

/* Formatted structured fields with no captured bytes. The buffer can be
 * copied by value into the single asynchronous writer's snapshot. */
struct cp111_fault_media {
    char text[CP111_FAULT_MEDIA_LIMIT];
};

/* The boot identity is stable across CarPlay process and phone reconnects.
 * The owner routes calls to one diagnostics writer outside the media/TX
 * thread. The directory must exist and be owned by this process, mode 0700.
 * This function returns zero after saving the first fault for boot_id or
 * discovering one already on disk. A failure is an errno value. */
int cp111_fault_store(const char *private_dir, uint64_t boot_id,
                      uint32_t session_generation, const struct cp111_stage_record *fault);

int cp111_fault_store_media(const char *private_dir, uint64_t boot_id,
                            uint32_t session_generation, const struct cp111_stage_record *fault,
                            const struct cp111_fault_media *media);

#endif
