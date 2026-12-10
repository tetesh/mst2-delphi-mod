#include "ve_easy.h"
#include "ve_trace.h"

#include <inttypes.h>
#include <string.h>

enum connection_state { UNOPENED, ACTIVE, QUARANTINED, FINISHED };

static int fail(struct ve_easy *easy, int result)
{
    easy->state = QUARANTINED;
    return result;
}

static void queue_stage(struct ve_easy *easy, const char *stage)
{
    easy->stage = stage;
    ve_trace(easy->config.diagnostic, "queue-stage stage=%s", stage);
}

int ve_easy_connect(struct ve_easy *easy, const struct ve_easy_api *api,
                    const struct ve_easy_config *config)
{
    if (!easy || !api || !config || !config->now_ms ||
        (!!config->map != !!config->unmap) ||
        !api->open_reader || !api->open_writer || !api->alloc || !api->put ||
        !api->get || !api->free_message || !api->close_reader || !api->close_writer)
        return VE_E_ARGUMENT;
    if (easy->state != UNOPENED)
        return VE_E_STATE;
    if (!config->external_exclusive_fresh)
        return VE_E_UNSAFE;

    easy->api = *api;
    easy->config = *config;
    easy->state = QUARANTINED;
    queue_stage(easy, "open-reader");
    easy->reader = easy->api.open_reader(VE_RESPONSE_QUEUE, 0);
    if (!easy->reader)
        return VE_E_IO;
    queue_stage(easy, "open-writer");
    easy->writer = easy->api.open_writer(VE_COMMAND_QUEUE, -1);
    if (!easy->writer)
        return VE_E_IO;

    easy->state = ACTIVE;
    return VE_OK;
}

static int clock_now(void *context, uint64_t *now)
{
    struct ve_easy *easy = context;
    return easy->config.now_ms(easy->config.clock_context, now);
}

static int remaining(struct ve_easy *easy, uint64_t deadline, int *timeout)
{
    uint64_t now;
    if (clock_now(easy, &now) != VE_OK)
        return VE_E_IO;
    if (now >= deadline)
        return VE_E_TIMEOUT;
    *timeout = deadline - now > VE_MAX_WAIT_MS ? VE_MAX_WAIT_MS : (int)(deadline - now);
    return VE_OK;
}

static int call_result(struct ve_easy *easy, uint64_t deadline, int *timeout)
{
    int result = remaining(easy, deadline, timeout);
    if (result == VE_OK && easy->api_code != 0)
        result = VE_E_IO;
    return result;
}

static uint32_t word(const uint8_t *message)
{
    return (uint32_t)message[0] | (uint32_t)message[1] << 8 |
           (uint32_t)message[2] << 16 | (uint32_t)message[3] << 24;
}

/* Decode only the command fields described in frame-abi/ABI_RU.md. */
static void trace_request(FILE *log, const uint8_t *request, uint64_t deadline)
{
    uint32_t selector = word(request);
    ve_trace(log, "wire-request selector=0x%04" PRIx32 " sequence=%" PRIu32
             " bytes=%d deadline_ms=%" PRIu64, selector, word(request + 4), VE_WIRE_BYTES, deadline);
    if (selector == 0) {
        ve_trace(log, "handshake-request version=%" PRIu32, word(request + 8));
    } else if (selector == 1) {
        ve_trace(log, "open-request buffer_width=%" PRIu32 " buffer_height=%" PRIu32
                 " image_width=%" PRIu32 " image_height=%" PRIu32
                 " target_fps_milli=%" PRIu32 " target_bitrate=%" PRIu32
                 " tag=%" PRIu32 " profile_idc=%" PRIu32 " level_idc=%" PRIu32
                 " codec_h264=%" PRIu32 " execution_sync=%" PRIu32 " memory_raw=%" PRIu32,
                 word(request + 8), word(request + 12), word(request + 16), word(request + 20),
                 word(request + 24), word(request + 28), word(request + 32), word(request + 36),
                 word(request + 40), word(request + 44), word(request + 48), word(request + 52));
    } else if (selector == 3) {
        ve_trace(log, "encode-request frame=%" PRIu32 " input_bus=0x%08" PRIx32
                 " input_bytes=%" PRIu32 " output_bus=0x%08" PRIx32 " output_capacity=%" PRIu32,
                 word(request + 8), word(request + 12), word(request + 16), word(request + 20),
                 word(request + 24));
    }
}

static void trace_peer_fields(FILE *log, const uint8_t *reply)
{
    uint32_t selector = word(reply), status;

    if (selector == 0x1000) {
        status = word(reply + 36);
        if (status != 0) {
            ve_trace(log, "handshake-reply version=%" PRIu32 " status=%" PRIu32
                     " caps=unavailable", word(reply + 8), status);
        } else {
            ve_trace(log, "handshake-reply version=%" PRIu32 " status=0 max_width=%" PRIu32
                     " max_height=%" PRIu32 " input_bus=0x%08" PRIx32 " input_bytes=%" PRIu32
                     " output_bus=0x%08" PRIx32 " output_bytes=%" PRIu32,
                     word(reply + 8), word(reply + 12), word(reply + 16),
                     word(reply + 28), word(reply + 32), word(reply + 20), word(reply + 24));
        }
    } else if (selector == 0x1003) {
        status = word(reply + 24);
        if (status != 0) {
            ve_trace(log, "encode-reply status=%" PRIu32 " fields=unavailable", status);
        } else {
            ve_trace(log, "encode-reply status=0 frame=%" PRIu32 " consumed=%" PRIu32
                     " produced=%" PRIu32 " tag=%" PRIu32,
                     word(reply + 8), word(reply + 12), word(reply + 16), word(reply + 20));
        }
    }
}

static void trace_reply(FILE *log, const uint8_t *reply, uint32_t bytes, uint64_t started)
{
    uint32_t selector = word(reply), sequence = word(reply + 4), status;

    /* DEINIT only defines the header. Do not interpret the unused payload. */
    if (selector == 0x1005) {
        ve_trace(log, "wire-reply selector=0x%04" PRIx32 " sequence=%" PRIu32
                 " bytes=%" PRIu32 " status=none elapsed_ms=%" PRId64,
                 selector, sequence, bytes, ve_elapsed_ms(started));
    } else {
        status = word(reply + (selector == 0x1000 ? 36 : selector == 0x1003 ? 24 : 8));
        ve_trace(log, "wire-reply selector=0x%04" PRIx32 " sequence=%" PRIu32
                 " bytes=%" PRIu32 " status=%" PRIu32 " elapsed_ms=%" PRId64,
                 selector, sequence, bytes, status, ve_elapsed_ms(started));
    }
}

static void wire_stage(struct ve_easy *easy, const uint8_t *request, const char *stage)
{
    easy->stage = stage;
    ve_trace(easy->config.diagnostic, "wire-stage selector=0x%04" PRIx32 " sequence=%" PRIu32
             " stage=%s", word(request), word(request + 4), stage);
}

static int fail_wire(struct ve_easy *easy, const uint8_t *request, int result, uint64_t started)
{
    if (easy->config.diagnostic)
        ve_trace(easy->config.diagnostic, "wire-failure selector=0x%04" PRIx32 " sequence=%" PRIu32
                 " stage=%s result=%d api_code=%d elapsed_ms=%" PRId64, word(request),
                 word(request + 4), easy->stage, result, easy->api_code, ve_elapsed_ms(started));
    return fail(easy, result);
}

static int exchange(void *context, const uint8_t request[VE_WIRE_BYTES],
                    uint8_t reply[VE_WIRE_BYTES], size_t *received, uint64_t deadline)
{
    struct ve_easy *easy = context;
    void *payload = NULL;
    uint32_t bytes = 0;
    uint64_t started = UINT64_MAX;
    FILE *log = easy->config.diagnostic;
    int result, timeout;

    if (easy->state != ACTIVE || !easy->client)
        return VE_E_STATE;
    *received = 0;
    if (log) {
        ve_now_ms(NULL, &started);
        trace_request(log, request, deadline);
    }
    wire_stage(easy, request, "alloc");
    easy->api_code = 0;
    result = remaining(easy, deadline, &timeout);
    if (result != VE_OK)
        return fail_wire(easy, request, result, started);
    easy->api_code = easy->api.alloc(easy->writer, VE_WIRE_BYTES, &payload, timeout);
    result = call_result(easy, deadline, &timeout);
    if (result != VE_OK || !payload)
        return fail_wire(easy, request, result == VE_OK ? VE_E_IO : result, started);
    memcpy(payload, request, VE_WIRE_BYTES);
    if (easy->config.before_encode_publish && word(request) == 3)
        easy->config.before_encode_publish();
    if (log)
        wire_stage(easy, request, "put-uncertain");
    result = remaining(easy, deadline, &timeout);
    if (result != VE_OK)
        return fail_wire(easy, request, result, started);

    easy->stage = "put-uncertain";
    easy->api_code = easy->api.put(easy->writer, VE_WIRE_BYTES, payload);
    result = call_result(easy, deadline, &timeout);
    if (result != VE_OK)
        return fail_wire(easy, request, result, started);

    /* One read only. Mismatched and late borrows are left untouched. */
    wire_stage(easy, request, "get");
    if (log) {
        result = remaining(easy, deadline, &timeout);
        if (result != VE_OK)
            return fail_wire(easy, request, result, started);
    }
    payload = NULL;
#if HWVE_WORKER_DIAGNOSTICS
    uint64_t get_started = easy->encode_get_wait_ns && word(request) == 3 ? ve_now_ns() : 0;
#endif
    easy->api_code = easy->api.get(easy->reader, &payload, &bytes, timeout);
#if HWVE_WORKER_DIAGNOSTICS
    if (get_started) {
        uint64_t get_finished = ve_now_ns();
        if (get_finished >= get_started)
            *easy->encode_get_wait_ns = get_finished - get_started;
    }
#endif
    result = call_result(easy, deadline, &timeout);
    if (result != VE_OK)
        return fail_wire(easy, request, result, started);
    easy->stage = "reply-envelope";
    if (!payload || bytes != VE_WIRE_BYTES ||
        word(payload) != word(request) + 0x1000u ||
        memcmp((const uint8_t *)payload + 4, request + 4, 4)) {
        ve_trace(log, "reply-envelope received_bytes=%" PRIu32 " payload_present=%d",
                 bytes, payload != NULL);
        if (log && payload && bytes == VE_WIRE_BYTES)
            ve_trace(log, "reply-envelope rejected_selector=0x%04" PRIx32
                     " rejected_sequence=%" PRIu32, word(payload), word((const uint8_t *)payload + 4));
        return fail_wire(easy, request, VE_E_REPLY, started);
    }
    memcpy(reply, payload, VE_WIRE_BYTES);
    if (log) {
        trace_peer_fields(log, reply);
        wire_stage(easy, request, "free-reply");
    }
    result = remaining(easy, deadline, &timeout);
    if (result != VE_OK)
        return fail_wire(easy, request, result, started);
    easy->stage = "free-reply";
    easy->api_code = easy->api.free_message(easy->reader, payload);
    result = call_result(easy, deadline, &timeout);
    if (result != VE_OK)
        return fail_wire(easy, request, result, started);

    easy->stage = "reply";
    *received = bytes;
    if (log)
        trace_reply(log, reply, bytes, started);
    return VE_OK;
}

static void *map(void *context, enum ve_buffer kind, uint32_t address,
                 size_t bytes, int writable)
{
    struct ve_easy *easy = context;
    return easy->config.map(easy->config.map_context, kind, address, bytes, writable);
}

static void unmap(void *context, void *address, size_t bytes)
{
    struct ve_easy *easy = context;
    easy->config.unmap(easy->config.map_context, address, bytes);
}

int ve_easy_init_core(struct ve_easy *easy, struct ve_client *client)
{
    struct ve_io io = {0};
    int result;

    if (!easy || !client)
        return VE_E_ARGUMENT;
    if (easy->state != ACTIVE || easy->client)
        return VE_E_STATE;
    io.context = easy;
    io.exclusive = easy->config.external_exclusive_fresh;
    io.now_ms = clock_now;
    io.exchange = exchange;
    if (easy->config.map) {
        io.map = map;
        io.unmap = unmap;
    }
    result = ve_init(client, &io);
    if (result == VE_OK)
        easy->client = client;
    return result;
}

int ve_easy_finish(struct ve_easy *easy, const struct ve_client *client)
{
    if (!easy || !client)
        return VE_E_ARGUMENT;
    if (easy->state != ACTIVE || client != easy->client || !ve_completed(client))
        return VE_E_STATE;

    queue_stage(easy, "close-writer");
    easy->api_code = easy->api.close_writer(easy->writer);
    if (easy->api_code)
        return fail(easy, VE_E_IO);
    easy->writer = NULL;
    queue_stage(easy, "close-reader");
    easy->api_code = easy->api.close_reader(easy->reader);
    if (easy->api_code)
        return fail(easy, VE_E_IO);

    easy->reader = NULL;
    queue_stage(easy, "complete");
    easy->state = FINISHED;
    return VE_OK;
}
