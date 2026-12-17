#ifndef CP111_MEDIA_DIAGNOSTIC_H
#define CP111_MEDIA_DIAGNOSTIC_H

#include "cp111_fault.h"
#include "cp111_media_diagnostic_format.h"
#include "media/cp111_media_diag.h"

#define CP111_FAULT_WRITE_STATUS_PATH "/dev/shmem/cp111-fault-write.status"
#define CP111_FLOW_STATUS_PATH "/dev/shmem/cp111-flow.status"
#define CP111_FLOW_STATUS_HEADER "CP111_FLOW_1\n"
#define CP111_FLOW_STATUS_LIMIT 2048u

/* Accessed only by the receiver thread. Retain the first good configuration
 * fields if the gate later replaces its slot with the first media fault. */
struct cp111_media_publication {
    uint64_t boot, serial;
    uint32_t generation;
    struct cp111_fault_media config;
    char scratch[CP111_MEDIA_DIAGNOSTIC_LIMIT];
};

int cp111_media_describe(const struct cp111_media_diag *, struct cp111_fault_media *);
int cp111_media_publish(struct cp111_media_publication *, const char *path, uint64_t boot,
                        uint32_t generation, const struct cp111_media_diag *);
int cp111_fault_write_status(const char *path, uint64_t boot, uint32_t generation, int error);
int cp111_flow_publish(const char *path, const char *text, size_t length);

#endif
