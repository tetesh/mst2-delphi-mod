#ifndef MU0867_INIC_SCM_H
#define MU0867_INIC_SCM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum inic_scm_result {
    INIC_SCM_UNHANDLED,
    INIC_SCM_REJECTED,
    INIC_SCM_STATUS
};

struct inic_scm_response {
    uint8_t bytes[4];
    size_t length;
    bool bandwidth_changed;
};

struct inic_scm_allocation {
    uint64_t generation;
    uint16_t width;
    uint16_t label;
};

struct inic_scm {
    struct inic_scm_allocation allocation;
    uint64_t last_generation;
    uint16_t next_handle;
    uint16_t source_width;
    uint8_t packet_handles[2];
    uint8_t source_handle;
    uint8_t network_handle;
    uint8_t connection_handle;
    uint8_t assignable_quadlets;
    bool network_on;
    bool timing_master;
    bool medialb_open;
    bool wide_label;
};

/* Single local video source pair on an explicitly modeled MOST150 ring. */
bool inic_scm_init(struct inic_scm *scm, uint8_t assignable_quadlets, bool wide_label);
void inic_scm_set_link(struct inic_scm *scm, bool network_on, bool timing_master);
void inic_scm_bandwidth(const struct inic_scm *scm, uint8_t payload[5]);
bool inic_scm_active(const struct inic_scm *scm, struct inic_scm_allocation *allocation);

/* Pass only a decoded ICM command. STATUS means send opC with the returned
 * payload. When bandwidth_changed is true, publish 040E/Status after opC.
 * REJECTED supplies no status payload or state change. */
enum inic_scm_result inic_scm_command(struct inic_scm *scm, uint16_t function,
                                     uint8_t operation, const uint8_t *payload,
                                     size_t length, struct inic_scm_response *response);

#endif
