#include "inic_scm.h"

#include <string.h>

#define MOST150_BANDWIDTH_QUADLETS 93

bool inic_scm_init(struct inic_scm *scm, uint8_t assignable_quadlets, bool wide_label)
{
    if (!scm || assignable_quadlets > MOST150_BANDWIDTH_QUADLETS)
        return false;
    *scm = (struct inic_scm){
        .assignable_quadlets = assignable_quadlets,
        .wide_label = wide_label,
        .next_handle = 1,
    };
    return true;
}

void inic_scm_set_link(struct inic_scm *scm, bool network_on, bool timing_master)
{
    if (!network_on) {
        scm->medialb_open = false;
        memset(scm->packet_handles, 0, sizeof scm->packet_handles);
        scm->source_handle = 0;
        scm->source_width = 0;
        scm->network_handle = 0;
        scm->connection_handle = 0;
        scm->allocation = (struct inic_scm_allocation){0};
    }
    scm->network_on = network_on;
    scm->timing_master = timing_master;
}

void inic_scm_bandwidth(const struct inic_scm *scm, uint8_t payload[5])
{
    unsigned current = scm->network_on ? scm->assignable_quadlets : 0;
    unsigned reserved = scm->network_handle ? scm->allocation.width : 0;
    unsigned free_bytes = 4 * current - reserved;

    payload[0] = scm->timing_master ? scm->assignable_quadlets : 0xff;
    payload[1] = current;
    payload[2] = MOST150_BANDWIDTH_QUADLETS;
    payload[3] = free_bytes >> 8;
    payload[4] = free_bytes & 0xff;
}

bool inic_scm_active(const struct inic_scm *scm, struct inic_scm_allocation *allocation)
{
    if (!scm->connection_handle)
        return false;
    if (allocation)
        *allocation = scm->allocation;
    return true;
}

/* Retain unique handles within this controller lifetime. Exhaustion stops new
 * allocations rather than allowing a stale command to release a live socket. */
static bool can_allocate_handle(const struct inic_scm *scm)
{
    return scm->next_handle < 0xff;
}

static enum inic_scm_result create_socket(struct inic_scm *scm, const uint8_t *payload,
                                          size_t length, struct inic_scm_response *response)
{
    static const uint8_t startup_channels[] = {8, 6};
    static const uint8_t source_tail[] = {0, 12, 0, 188, 1};
    static const uint8_t network_tail[] = {0, 188, 0};

    if (!can_allocate_handle(scm))
        return INIC_SCM_REJECTED;

    /* The two native MediaLB packet sockets use the startup packet path
     * without a separate OpenPort or any allocation of MOST stream capacity. */
    if (length == 7 && payload[0] == 0 && payload[2] == 1) {
        unsigned direction = payload[1];
        if (direction >= sizeof startup_channels || payload[3] != 0 ||
            payload[4] != 64 || payload[5] != 0 ||
            payload[6] != startup_channels[direction] || scm->packet_handles[direction])
            return INIC_SCM_REJECTED;

        scm->packet_handles[direction] = scm->next_handle++;
        response->bytes[0] = scm->packet_handles[direction];
        response->length = 1;
        return INIC_SCM_STATUS;
    }

    if (!scm->medialb_open || length < 5 || payload[2] != 3)
        return INIC_SCM_REJECTED;

    unsigned width = (unsigned)payload[3] * 256 + payload[4];
    if (width < 4 || width > 4 * MOST150_BANDWIDTH_QUADLETS || width % 4)
        return INIC_SCM_REJECTED;

    if (payload[0] == 0 && payload[1] == 0) {
        if (length != 5 + sizeof source_tail || scm->source_handle ||
            memcmp(payload + 5, source_tail, sizeof source_tail) != 0)
            return INIC_SCM_REJECTED;

        scm->source_handle = scm->next_handle++;
        scm->source_width = width;
        response->bytes[0] = scm->source_handle;
        response->length = 1;
        return INIC_SCM_STATUS;
    }

    if (payload[0] != 2 || payload[1] != 1 || length != 5 + sizeof network_tail ||
        memcmp(payload + 5, network_tail, sizeof network_tail) != 0 ||
        !scm->source_handle || scm->network_handle || width != scm->source_width ||
        width > 4u * scm->assignable_quadlets)
        return INIC_SCM_REJECTED;

    scm->network_handle = scm->next_handle++;
    scm->allocation.width = width;
    /* Both wire encodings refer to the same modeled network label. The
     * stock CM accepts only 0x000d through 0x017e in the CD Allocate result. */
    scm->allocation.label = 0x00af;
    response->bytes[0] = scm->network_handle;
    if (scm->wide_label) {
        response->bytes[2] = scm->allocation.label >> 8;
        response->bytes[3] = scm->allocation.label & 0xff;
        response->length = 4;
    } else {
        response->bytes[2] = scm->allocation.label;
        response->length = 3;
    }
    response->bandwidth_changed = true;
    return INIC_SCM_STATUS;
}

enum inic_scm_result inic_scm_command(struct inic_scm *scm, uint16_t function,
                                     uint8_t operation, const uint8_t *payload,
                                     size_t length, struct inic_scm_response *response)
{
    static const uint8_t open_medialb[] = {0, 0xff, 0, 3};
    if (!response)
        return INIC_SCM_REJECTED;
    *response = (struct inic_scm_response){0};

    if (operation != 2 || (function != 0x400 && function != 0x403 &&
                           function != 0x404 && function != 0x405 && function != 0x406))
        return INIC_SCM_UNHANDLED;
    if (!scm || !scm->network_on || !payload)
        return INIC_SCM_REJECTED;

    switch (function) {
    case 0x400:
        /* Most repeats the same OpenPort after its source is deallocated.
         * Accept the same setup only while no video endpoint owns the port. */
        if (scm->source_handle || scm->network_handle || length != sizeof open_medialb ||
            memcmp(payload, open_medialb, sizeof open_medialb) != 0)
            return INIC_SCM_REJECTED;
        scm->medialb_open = true;
        break;
    case 0x403:
        return create_socket(scm, payload, length, response);
    case 0x404:
        if (length != 1 || !payload[0])
            return INIC_SCM_REJECTED;
        for (size_t i = 0; i < sizeof scm->packet_handles; ++i) {
            if (payload[0] == scm->packet_handles[i]) {
                scm->packet_handles[i] = 0;
                return INIC_SCM_STATUS;
            }
        }
        if (scm->connection_handle)
            return INIC_SCM_REJECTED;
        if (payload[0] == scm->network_handle) {
            scm->network_handle = 0;
            scm->allocation = (struct inic_scm_allocation){0};
            response->bandwidth_changed = true;
        } else if (payload[0] == scm->source_handle && !scm->network_handle) {
            scm->source_handle = 0;
            scm->source_width = 0;
        } else {
            return INIC_SCM_REJECTED;
        }
        break;
    case 0x405:
        if (length != 3 || payload[2] != 0 || !scm->source_handle ||
            !scm->network_handle || scm->connection_handle || !can_allocate_handle(scm) ||
            payload[0] != scm->source_handle || payload[1] != scm->network_handle ||
            scm->last_generation == UINT64_MAX)
            return INIC_SCM_REJECTED;
        scm->connection_handle = scm->next_handle++;
        scm->allocation.generation = ++scm->last_generation;
        response->bytes[0] = scm->connection_handle;
        response->length = 1;
        break;
    case 0x406:
        if (length != 1 || !scm->connection_handle || payload[0] != scm->connection_handle)
            return INIC_SCM_REJECTED;
        scm->connection_handle = 0;
        break;
    }
    return INIC_SCM_STATUS;
}
