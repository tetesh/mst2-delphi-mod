#include "aid_mcm.h"

#include <string.h>

enum {
    NETBLOCK = 0x01,
    GFX_STREAM_SINK = 0xd6,
    SINK_CONNECT = 0x111,
    SINK_DISCONNECT = 0x112,
    START_RESULT_ACK = 6,
    RESULT_ACK = 0x0d,
    OUTBOUND_HEADER = 12,
    OUTBOUND_DELIVERY_HEADER = 16,
    INBOUND_HEADER = 13
};

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static size_t emit(uint8_t *reply, uint16_t source, uint8_t fblock, uint8_t instance,
                   uint16_t function, uint8_t operation, const uint8_t *payload, uint8_t length)
{
    reply[0] = 0;
    reply[1] = INBOUND_HEADER - 2 + length;
    reply[2] = 6;
    reply[3] = 4;
    reply[4] = 0;
    reply[5] = source >> 8;
    reply[6] = source;
    reply[7] = fblock;
    reply[8] = instance;
    reply[9] = function >> 4;
    reply[10] = (uint8_t)((function << 4) | operation);
    reply[11] = 0;
    reply[12] = length;
    memcpy(reply + INBOUND_HEADER, payload, length);
    return INBOUND_HEADER + length;
}

static int matches_sink(const struct aid_mcm_peer *peer,
                        const struct aid_mcm_allocation *allocation)
{
    return peer->connected_width == allocation->width &&
           peer->connected_label == allocation->label &&
           peer->connected_sink == allocation->sink;
}

size_t aid_mcm_receive(struct aid_mcm_peer *peer,
                       const struct aid_mcm_allocation *allocation,
                       const uint8_t *input, size_t bytes,
                       uint8_t *reply, size_t reply_capacity)
{
    if (!peer || !peer->logical_node || !peer->instance || !input || !reply ||
        bytes < OUTBOUND_HEADER || (size_t)read_be16(input) + 2 != bytes)
        return 0;

    size_t route_offset;
    size_t body_offset;
    if (input[2] == 5 && input[3] == 4) {
        route_offset = 4;
        body_offset = OUTBOUND_HEADER;
    } else if (bytes >= OUTBOUND_DELIVERY_HEADER && input[2] == 9 && input[3] == 5 &&
               input[4] == 0x10 && input[11] == 0) {
        /* FDH 0x10 carries two delivery parameters before the destination.
         * The extra byte after FB/instance is padding in the observed form. */
        route_offset = 7;
        body_offset = OUTBOUND_DELIVERY_HEADER;
    } else {
        return 0;
    }
    uint8_t length = input[body_offset - 1];
    if (input[body_offset - 2] != 0 || (size_t)length + body_offset != bytes)
        return 0;

    uint16_t destination = read_be16(input + route_offset);
    uint8_t fblock = input[route_offset + 2];
    uint8_t instance = input[route_offset + 3];
    uint16_t method = read_be16(input + body_offset - 4);
    uint16_t function = method >> 4;
    uint8_t operation = method & 15;
    const uint8_t *body = input + body_offset;
    if (fblock == NETBLOCK && instance == 1 && function == 0 && operation == 1 && !length &&
        (destination == peer->logical_node || (peer->position_node && destination == peer->position_node))) {
        const uint8_t fblocks[] = {6, 0x17, GFX_STREAM_SINK, peer->instance};
        if (reply_capacity < INBOUND_HEADER + sizeof(fblocks))
            return 0;
        return emit(reply, peer->logical_node, NETBLOCK, 1, 0, 0x0c, fblocks, sizeof(fblocks));
    }

    if (destination != peer->logical_node || fblock != GFX_STREAM_SINK ||
        instance != peer->instance || operation != START_RESULT_ACK ||
        !allocation || !allocation->generation || !allocation->width || !allocation->label ||
        length < 3 || body[2] != allocation->sink || reply_capacity < INBOUND_HEADER + 2)
        return 0;

    uint8_t tag[2] = {body[0], body[1]};
    if (function == SINK_CONNECT && length == 7) {
        if (allocation->generation <= peer->disconnected_generation ||
            read_be16(body + 3) != allocation->width || read_be16(body + 5) != allocation->label)
            return 0;
        if (peer->connected_generation &&
            (peer->connected_generation != allocation->generation || !matches_sink(peer, allocation)))
            return 0;
        peer->connected_generation = allocation->generation;
        peer->connected_sink = allocation->sink;
        peer->connected_width = allocation->width;
        peer->connected_label = allocation->label;
    } else if (function == SINK_DISCONNECT && length == 3) {
        if (!matches_sink(peer, allocation))
            return 0;
        if (peer->connected_generation == allocation->generation) {
            peer->connected_generation = 0;
            peer->disconnected_generation = allocation->generation;
            peer->disconnect_tag = read_be16(tag);
        } else if (peer->connected_generation || peer->disconnected_generation != allocation->generation ||
                   peer->disconnect_tag != read_be16(tag)) {
            return 0;
        }
    } else {
        return 0;
    }
    return emit(reply, peer->logical_node, GFX_STREAM_SINK, peer->instance,
                function, RESULT_ACK, tag, sizeof(tag));
}
