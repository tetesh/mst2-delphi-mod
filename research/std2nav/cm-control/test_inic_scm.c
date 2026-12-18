#include "inic_scm.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct inic_scm_response response;

static enum inic_scm_result command(struct inic_scm *scm, uint16_t function,
                                    const uint8_t *payload, size_t length)
{
    return inic_scm_command(scm, function, 2, payload, length, &response);
}

static void expect_width(struct inic_scm *scm, const uint8_t expected[5])
{
    uint8_t bandwidth[5];
    inic_scm_bandwidth(scm, bandwidth);
    assert(memcmp(bandwidth, expected, sizeof bandwidth) == 0);
}

static void lifecycle(bool wide_label)
{
    const uint8_t open[] = {0, 0xff, 0, 3};
    const uint8_t source[] = {0, 0, 3, 0, 32, 0, 12, 0, 188, 1};
    const uint8_t network[] = {2, 1, 3, 0, 32, 0, 188, 0};
    const uint8_t off[] = {0xff, 0, 93, 0, 0};
    const uint8_t idle[] = {80, 80, 93, 1, 64};
    const uint8_t used[] = {80, 80, 93, 1, 32};
    struct inic_scm_allocation allocation;
    struct inic_scm scm;
    assert(!inic_scm_init(&scm, 94, wide_label));
    assert(inic_scm_init(&scm, 80, wide_label));
    expect_width(&scm, off);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_REJECTED);
    inic_scm_set_link(&scm, true, true);
    expect_width(&scm, idle);
    assert(command(&scm, 0x403, source, sizeof source) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x400, open, sizeof open - 1) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_STATUS);
    assert(response.length == 0 && !response.bandwidth_changed);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_STATUS);
    assert(inic_scm_command(&scm, 0x403, 1, source, sizeof source, &response) == INIC_SCM_UNHANDLED);
    assert(command(&scm, 0x403, network, sizeof network) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x403, source, sizeof source) == INIC_SCM_STATUS);
    assert(response.length == 1 && !response.bandwidth_changed);
    uint8_t source_handle = response.bytes[0];
    assert(command(&scm, 0x403, network, sizeof network) == INIC_SCM_STATUS);
    assert(response.length == (wide_label ? 4u : 3u) && response.bandwidth_changed);
    uint8_t network_handle = response.bytes[0];
    assert(source_handle != network_handle && response.bytes[1] == 0);
    uint16_t label = wide_label ? (uint16_t)(response.bytes[2] * 256 + response.bytes[3])
                                : response.bytes[2];
    assert(label == 0x00af && !inic_scm_active(&scm, NULL));
    expect_width(&scm, used);
    uint8_t connect[] = {network_handle, source_handle, 0};
    assert(command(&scm, 0x405, connect, sizeof connect) == INIC_SCM_REJECTED);
    connect[0] = source_handle;
    connect[1] = network_handle;
    connect[2] = 1;
    assert(command(&scm, 0x405, connect, sizeof connect) == INIC_SCM_REJECTED);
    connect[2] = 0;
    assert(command(&scm, 0x405, connect, sizeof connect) == INIC_SCM_STATUS);
    uint8_t connection = response.bytes[0];
    assert(response.length == 1 && !response.bandwidth_changed);
    assert(inic_scm_active(&scm, &allocation) && allocation.width == 32 && allocation.label == label);
    uint64_t generation = allocation.generation;
    assert(generation > 0);
    assert(command(&scm, 0x404, &network_handle, 1) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x406, &network_handle, 1) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x406, &connection, 1) == INIC_SCM_STATUS);
    assert(response.length == 0 && !response.bandwidth_changed && !inic_scm_active(&scm, NULL));
    expect_width(&scm, used);
    assert(command(&scm, 0x404, &network_handle, 1) == INIC_SCM_STATUS);
    assert(response.length == 0 && response.bandwidth_changed);
    expect_width(&scm, idle);
    assert(command(&scm, 0x404, &network_handle, 1) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x404, &source_handle, 1) == INIC_SCM_STATUS);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_STATUS);
    assert(command(&scm, 0x403, source, sizeof source) == INIC_SCM_STATUS);
    uint8_t new_source = response.bytes[0];
    assert(command(&scm, 0x403, network, sizeof network) == INIC_SCM_STATUS);
    uint8_t new_network = response.bytes[0];
    assert(command(&scm, 0x405, connect, sizeof connect) == INIC_SCM_REJECTED);
    connect[0] = new_source;
    connect[1] = new_network;
    assert(command(&scm, 0x405, connect, sizeof connect) == INIC_SCM_STATUS);
    assert(inic_scm_active(&scm, &allocation) && allocation.generation > generation);
    inic_scm_set_link(&scm, false, true);
    assert(!inic_scm_active(&scm, NULL));
    assert(command(&scm, 0x406, &connection, 1) == INIC_SCM_REJECTED);
}

static void startup_packet_socket(void)
{
    const uint8_t open[] = {0, 0xff, 0, 3};
    const uint8_t packet[] = {0, 0, 1, 0, 64, 0, 8};
    const uint8_t packet_output[] = {0, 1, 1, 0, 64, 0, 6};
    const uint8_t wrong_direction_channel[] = {0, 1, 1, 0, 64, 0, 8};
    const uint8_t wrong_channel[] = {0, 0, 1, 0, 64, 0, 9};
    const uint8_t source[] = {0, 0, 3, 0, 32, 0, 12, 0, 188, 1};
    const uint8_t idle[] = {80, 80, 93, 1, 64};
    struct inic_scm scm;
    assert(inic_scm_init(&scm, 80, true));
    inic_scm_set_link(&scm, true, true);
    assert(command(&scm, 0x403, packet, sizeof packet - 1) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x403, wrong_channel, sizeof wrong_channel) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x403, packet, sizeof packet) == INIC_SCM_STATUS);
    uint8_t packet_handle = response.bytes[0];
    assert(packet_handle && response.length == 1 && !response.bandwidth_changed);
    assert(command(&scm, 0x403, wrong_direction_channel, sizeof wrong_direction_channel) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x403, packet_output, sizeof packet_output) == INIC_SCM_STATUS);
    uint8_t output_handle = response.bytes[0];
    assert(output_handle && output_handle != packet_handle);
    assert(response.length == 1 && !response.bandwidth_changed);
    assert(command(&scm, 0x403, packet_output, sizeof packet_output) == INIC_SCM_REJECTED);
    assert(!inic_scm_active(&scm, NULL));
    expect_width(&scm, idle);
    assert(command(&scm, 0x403, packet, sizeof packet) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x403, source, sizeof source) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_STATUS);
    assert(command(&scm, 0x403, source, sizeof source) == INIC_SCM_STATUS);
    assert(response.bytes[0] != packet_handle && response.bytes[0] != output_handle);
    assert(command(&scm, 0x404, &packet_handle, 1) == INIC_SCM_STATUS);
    assert(response.length == 0 && !response.bandwidth_changed);
    assert(command(&scm, 0x404, &packet_handle, 1) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x403, packet_output, sizeof packet_output) == INIC_SCM_REJECTED);
    assert(command(&scm, 0x404, &output_handle, 1) == INIC_SCM_STATUS);
    assert(response.length == 0 && !response.bandwidth_changed);
    assert(command(&scm, 0x404, &output_handle, 1) == INIC_SCM_REJECTED);
    expect_width(&scm, idle);
}

static void insufficient_bandwidth(void)
{
    const uint8_t open[] = {0, 0xff, 0, 3};
    const uint8_t source[] = {0, 0, 3, 0, 32, 0, 12, 0, 188, 1};
    const uint8_t network[] = {2, 1, 3, 0, 32, 0, 188, 0};
    const uint8_t insufficient[] = {0xff, 7, 93, 0, 28};
    struct inic_scm scm;
    assert(inic_scm_init(&scm, 7, false));
    inic_scm_set_link(&scm, true, false);
    assert(command(&scm, 0x400, open, sizeof open) == INIC_SCM_STATUS);
    assert(command(&scm, 0x403, source, sizeof source) == INIC_SCM_STATUS);
    assert(command(&scm, 0x403, network, sizeof network) == INIC_SCM_REJECTED);
    expect_width(&scm, insufficient);
    assert(!inic_scm_active(&scm, NULL));
}

int main(void)
{
    lifecycle(false);
    lifecycle(true);
    insufficient_bandwidth();
    startup_packet_socket();
    puts("INIC SCM host tests PASS");
}
