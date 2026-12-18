#ifndef AID_WIDGET_ROUTE_H
#define AID_WIDGET_ROUTE_H

#include "widget_data.h"

struct aid_widget_route_reader {
    uint64_t boot, generation, serial, at_ms;
    uint64_t opened_at_ms, heartbeat_at_ms, renewal_at_ms;
    uint64_t route_at_ms, turn_at_ms, distance_at_ms;
    uint64_t destination_key, road_key, instruction_key;
    unsigned channel, destinations;
    int opened, modern, authorized, pending_allowed, type, angle;
    int live_seen, live_broken, live_closed;
    struct aid_widget_route current;
};

/* Call serially from the widget worker, using the existing output boot
 * identity and CLOCK_MONOTONIC in milliseconds. Returns 1 on a display
 * change. A zero-initialized reader starts with no navigation authority. */
int aid_widget_route_poll(struct aid_widget_route_reader *reader, struct aid_widget_route *output,
                          const char *directory, uint64_t boot, uint64_t now_ms);

#endif
