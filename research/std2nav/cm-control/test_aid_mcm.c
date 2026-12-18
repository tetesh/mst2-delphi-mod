#include "aid_mcm.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t connect[] = {0, 0x11, 5, 4, 5, 0x17, 0xd6, 1, 0x11, 0x16, 0, 7,
                                  0x12, 0x34, 20, 0, 32, 0, 0xaf};
static const uint8_t connect_ack[] = {0, 0x0d, 6, 4, 0, 5, 0x17, 0xd6, 1, 0x11, 0x1d, 0, 2,
                                      0x12, 0x34};
static const uint8_t disconnect[] = {0, 0x0d, 5, 4, 5, 0x17, 0xd6, 1, 0x11, 0x26, 0, 3,
                                     0x56, 0x78, 20};
static const uint8_t disconnect_ack[] = {0, 0x0d, 6, 4, 0, 5, 0x17, 0xd6, 1, 0x11, 0x2d, 0, 2,
                                         0x56, 0x78};
static const uint8_t discovery[] = {0, 0x0a, 5, 4, 4, 1, 1, 1, 0, 1, 0, 0};
/* Exact MU0867 row66 request in qnx-vip-mcm-credit-07/qemu.log. */
static const uint8_t discovery_fdh[] = {0, 0x0e, 9, 5, 0x10, 5, 5, 4, 1, 1, 1, 0, 0, 1, 0, 0};
static const uint8_t connect_fdh[] = {0, 0x15, 9, 5, 0x10, 5, 5, 5, 0x17, 0xd6, 1, 0,
                                      0x11, 0x16, 0, 7, 0x12, 0x34, 20, 0, 32, 0, 0xaf};
static const uint8_t discovery_status[] = {0, 0x0f, 6, 4, 0, 5, 0x17, 1, 1, 0, 0x0c, 0, 4,
                                           6, 0x17, 0xd6, 1};

int main(void)
{
    struct aid_mcm_peer peer = {.logical_node = 0x0517, .position_node = 0x0401, .instance = 1};
    struct aid_mcm_allocation stock = {.generation = 7, .sink = 20, .width = 32, .label = 0xaf};
    struct aid_mcm_allocation aa = {.generation = 8, .sink = 20, .width = 32, .label = 0xb0};
    uint8_t reply[AID_MCM_REPLY_CAPACITY];
    uint8_t next_connect[sizeof(connect)];
    memcpy(next_connect, connect, sizeof(next_connect));
    next_connect[18] = 0xb0;

    assert(aid_mcm_receive(&peer, NULL, discovery, sizeof(discovery), reply, sizeof(reply))
           == sizeof(discovery_status));
    assert(memcmp(reply, discovery_status, sizeof(discovery_status)) == 0);
    assert(aid_mcm_receive(&peer, NULL, discovery_fdh, sizeof(discovery_fdh), reply, sizeof(reply))
           == sizeof(discovery_status));
    assert(memcmp(reply, discovery_status, sizeof(discovery_status)) == 0);
    assert(!aid_mcm_receive(&peer, NULL, connect, sizeof(connect), reply, sizeof(reply)));
    assert(!aid_mcm_receive(&peer, &stock, connect, sizeof(connect) - 1, reply, sizeof(reply)));
    assert(!aid_mcm_receive(&peer, &stock, connect, sizeof(connect), reply, sizeof(reply) - 3));
    assert(!aid_mcm_receive(&peer, &aa, connect, sizeof(connect), reply, sizeof(reply)));
    assert(!aid_mcm_receive(&peer, &stock, next_connect, sizeof(next_connect), reply, sizeof(reply)));
    assert(peer.connected_generation == 0);

    assert(aid_mcm_receive(&peer, &stock, connect_fdh, sizeof(connect_fdh), reply, sizeof(reply))
           == sizeof(connect_ack));
    assert(memcmp(reply, connect_ack, sizeof(connect_ack)) == 0);
    assert(peer.connected_generation == 7);
    assert(aid_mcm_receive(&peer, &stock, connect, sizeof(connect), reply, sizeof(reply))
           == sizeof(connect_ack));
    assert(!aid_mcm_receive(&peer, &aa, next_connect, sizeof(next_connect), reply, sizeof(reply)));
    assert(!aid_mcm_receive(&peer, &aa, disconnect, sizeof(disconnect), reply, sizeof(reply)));
    assert(peer.connected_generation == 7);

    assert(aid_mcm_receive(&peer, &stock, disconnect, sizeof(disconnect), reply, sizeof(reply))
           == sizeof(disconnect_ack));
    assert(memcmp(reply, disconnect_ack, sizeof(disconnect_ack)) == 0);
    assert(peer.connected_generation == 0);
    assert(aid_mcm_receive(&peer, &stock, disconnect, sizeof(disconnect), reply, sizeof(reply))
           == sizeof(disconnect_ack));
    assert(!aid_mcm_receive(&peer, &stock, connect, sizeof(connect), reply, sizeof(reply)));
    assert(aid_mcm_receive(&peer, &aa, next_connect, sizeof(next_connect), reply, sizeof(reply))
           == sizeof(connect_ack));
    assert(!aid_mcm_receive(&peer, &stock, disconnect, sizeof(disconnect), reply, sizeof(reply)));
    assert(peer.connected_generation == 8);
    puts("PASS D6 discovery, exact connect/disconnect bytes, malformed inputs, ownership and replay");
    return 0;
}
