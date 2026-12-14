#include "ve_client.h"

#include <string.h>

enum ve_opcode { HANDSHAKE = 0, OPEN = 1, CLOSE = 2, ENCODE = 3, DEINIT = 5, GET_PARAMS = 6, SET_PARAMS = 7 };
enum ve_state { NEW, READY, OWNED, CLOSE_ONLY, FAULTED, DONE, ABANDONED };
enum { MAX_MAP_BYTES = 16 * 1024 * 1024 };

static void put_word(uint8_t *destination, uint32_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static uint32_t word(const uint8_t *source)
{
    return (uint32_t)source[0] | (uint32_t)source[1] << 8 |
           (uint32_t)source[2] << 16 | (uint32_t)source[3] << 24;
}

int ve_init(struct ve_client *c, const struct ve_io *io)
{
    if (!c || !io || !io->now_ms || !io->exchange ||
        (!!io->map != !!io->unmap))
        return VE_E_ARGUMENT;
    if (!io->exclusive)
        return VE_E_UNSAFE;
    memset(c, 0, sizeof(*c));
    c->io = *io;
    c->description.status = UINT32_MAX;
    c->state = NEW;
    return VE_OK;
}

static int begin(struct ve_client *c, uint64_t deadline)
{
    uint64_t now;
    if (c->sequence == UINT32_MAX) {
        c->state = FAULTED;
        return VE_E_STATE;
    }
    if (c->io.now_ms(c->io.context, &now) != VE_OK)
        return VE_E_IO;
    if (now >= deadline)
        return VE_E_TIMEOUT;
    if (deadline - now > VE_MAX_WAIT_MS)
        return VE_E_ARGUMENT;
    return VE_OK;
}

static int exchange(struct ve_client *c, enum ve_opcode command, uint8_t request[VE_WIRE_BYTES],
                    uint8_t reply[VE_WIRE_BYTES], uint64_t deadline)
{
    size_t received = 0;
    uint64_t now;
    int result;
    put_word(request, (uint32_t)command);
    put_word(request + 4, ++c->sequence);
    result = c->io.exchange(c->io.context, request, reply, &received, deadline);
    if (result == VE_OK) {
        if (c->io.now_ms(c->io.context, &now) != VE_OK)
            result = VE_E_IO;
        else if (now >= deadline)
            result = VE_E_TIMEOUT;
        else if (received != VE_WIRE_BYTES || word(reply) != 0x1000u + (uint32_t)command ||
                 word(reply + 4) != c->sequence)
            result = VE_E_REPLY;
    }
    if (result != VE_OK)
        c->state = FAULTED;
    return result;
}

static void unmap_buffers(struct ve_client *c)
{
    if (c->output.base)
        c->io.unmap(c->io.context, c->output.base, c->output.bytes);
    if (c->input.base)
        c->io.unmap(c->io.context, c->input.base, c->input.bytes);
    memset(&c->output, 0, sizeof(c->output));
    memset(&c->input, 0, sizeof(c->input));
}

int ve_handshake_describe(struct ve_client *c, uint64_t deadline)
{
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    struct ve_description *info;
    uint64_t in_end, out_end;
    int result;

    if (!c)
        return VE_E_ARGUMENT;
    if (c->state != NEW)
        return VE_E_STATE;
    result = begin(c, deadline);
    if (result != VE_OK)
        return result;
    put_word(request + 8, 3);
    result = exchange(c, HANDSHAKE, request, reply, deadline);
    if (result != VE_OK)
        return result;

    c->state = FAULTED;
    info = &c->description;
    info->status = word(reply + 36);
    if (info->status == 4)
        return VE_E_VERSION;
    if (info->status != 0)
        return VE_E_PEER_STATUS;
    if (word(reply + 8) != 3)
        return VE_E_VERSION;
    info->max_width = word(reply + 12);
    info->max_height = word(reply + 16);
    info->output_address = word(reply + 20);
    info->output_bytes = word(reply + 24);
    info->input_address = word(reply + 28);
    info->input_bytes = word(reply + 32);
    in_end = (uint64_t)info->input_address + info->input_bytes;
    out_end = (uint64_t)info->output_address + info->output_bytes;
    if (!info->max_width || !info->max_height ||
        !info->input_address || !info->output_address || !info->input_bytes || !info->output_bytes ||
        info->input_bytes > MAX_MAP_BYTES || info->output_bytes > MAX_MAP_BYTES ||
        in_end > (uint64_t)UINT32_MAX + 1 || out_end > (uint64_t)UINT32_MAX + 1 ||
        ((uint64_t)info->input_address < out_end && (uint64_t)info->output_address < in_end))
        return VE_E_BOUNDS;

    c->state = READY;
    return VE_OK;
}

int ve_map_buffers(struct ve_client *c)
{
    const struct ve_description *info;

    if (!c || !c->io.map)
        return VE_E_ARGUMENT;
    if (c->state != READY || c->sequence != 1 || c->input.base || c->output.base)
        return VE_E_STATE;

    c->state = FAULTED;
    info = &c->description;
    c->input.address = info->input_address;
    c->input.bytes = info->input_bytes;
    c->input.base = c->io.map(c->io.context, VE_INPUT, c->input.address, c->input.bytes, 1);
    if (!c->input.base)
        return VE_E_IO;
    c->output.address = info->output_address;
    c->output.bytes = info->output_bytes;
    c->output.base = c->io.map(c->io.context, VE_OUTPUT, c->output.address, c->output.bytes, 0);
    if (!c->output.base) {
        unmap_buffers(c);
        return VE_E_IO;
    }
    c->state = READY;
    return VE_OK;
}

int ve_handshake(struct ve_client *c, uint64_t deadline)
{
    int result;
    if (!c || !c->io.map)
        return VE_E_ARGUMENT;
    result = ve_handshake_describe(c, deadline);
    return result == VE_OK ? ve_map_buffers(c) : result;
}

int ve_completed(const struct ve_client *c)
{
    return c && c->state == DONE;
}

int ve_open(struct ve_client *c, const uint32_t p[VE_OPEN_WORDS], uint64_t deadline, uint32_t *status)
{
    static const uint8_t order[VE_OPEN_WORDS] = {3,4,5,6,8,7,9,10,11,0,1,2};
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    uint32_t width, height;
    size_t frame_bytes, i;
    int result;

    if (!c || !p || !status)
        return VE_E_ARGUMENT;
    if (c->state != READY || !c->input.base || !c->output.base)
        return VE_E_STATE;
    width = p[3];
    height = p[4];
    if (p[1] != 0 || !width || !height || width > 1024 || height > 480 ||
        !p[5] || !p[6] || p[5] > width || p[6] > height || (width & 1u) || (height & 1u))
        return VE_E_ARGUMENT;
    frame_bytes = (size_t)width * height * 3 / 2;
    if (width > c->description.max_width || height > c->description.max_height ||
        frame_bytes > c->input.bytes)
        return VE_E_BOUNDS;
    result = begin(c, deadline);
    if (result != VE_OK)
        return result;
    for (i = 0; i < VE_OPEN_WORDS; ++i)
        put_word(request + 8 + i * 4, p[order[i]]);
    result = exchange(c, OPEN, request, reply, deadline);
    if (result != VE_OK)
        return result;

    *status = word(reply + 8);
    if (*status) {
        c->state = FAULTED;
        return VE_E_PEER_STATUS;
    }
    c->open_token = word(request + 32);
    c->frame_bytes = frame_bytes;
    c->frame_number = 0;
    c->state = OWNED;
    return VE_OK;
}

static int params_exchange(struct ve_client *c, enum ve_opcode op,
                           uint8_t request[VE_WIRE_BYTES], uint8_t reply[VE_WIRE_BYTES],
                           uint64_t deadline, uint32_t *status)
{
    if (c->lease)
        return VE_E_LEASE;
    if (c->state != OWNED)
        return VE_E_STATE;
    int result = begin(c, deadline);
    if (result != VE_OK)
        return result;
    result = exchange(c, op, request, reply, deadline);
    if (result != VE_OK)
        return result;
    *status = word(reply + 8);
    if (*status) {
        /* SetParams may have written fields before returning status 19. The
         * known owner may close, but may not keep encoding in this state. */
        c->state = *status == VE_PARAMS_REJECTED ? CLOSE_ONLY : FAULTED;
        return VE_E_PEER_STATUS;
    }
    return VE_OK;
}

int ve_get_params(struct ve_client *c, struct ve_params *p, uint64_t deadline, uint32_t *status)
{
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    if (!c || !p || !status)
        return VE_E_ARGUMENT;
    int result = params_exchange(c, GET_PARAMS, request, reply, deadline, status);
    if (result == VE_OK)
        for (size_t i = 0; i < VE_PARAM_COUNT; ++i)
            p->words[i] = word(reply + 12 + i * 4);
    return result;
}

int ve_set_params(struct ve_client *c, const struct ve_params *p, uint64_t deadline, uint32_t *status)
{
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    if (!c || !p || !status)
        return VE_E_ARGUMENT;
    for (size_t i = 0; i < VE_PARAM_COUNT; ++i)
        put_word(request + 8 + i * 4, p->words[i]);
    return params_exchange(c, SET_PARAMS, request, reply, deadline, status);
}

static int within(const struct ve_mapping *m, size_t offset, size_t len)
{
    return len != 0 && offset <= m->bytes && len <= m->bytes - offset;
}

int ve_encode(struct ve_client *c, const uint8_t *source, size_t source_bytes,
              size_t input_offset, size_t output_offset, size_t output_capacity,
              uint64_t deadline, struct ve_frame *frame, uint32_t *status)
{
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    uint32_t size;
    int result;
    if (!c || !source || !frame || !status)
        return VE_E_ARGUMENT;
    if (c->lease)
        return VE_E_LEASE;
    if (c->state != OWNED)
        return VE_E_STATE;
    if (source_bytes != c->frame_bytes || !within(&c->input, input_offset, source_bytes) ||
        !within(&c->output, output_offset, output_capacity))
        return VE_E_BOUNDS;
    result = begin(c, deadline);
    if (result != VE_OK)
        return result;
    memset(frame, 0, sizeof(*frame));
    memmove(c->input.base + input_offset, source, source_bytes);
    put_word(request + 8, c->frame_number++);
    put_word(request + 12, c->input.address + (uint32_t)input_offset);
    put_word(request + 16, (uint32_t)source_bytes);
    put_word(request + 20, c->output.address + (uint32_t)output_offset);
    put_word(request + 24, (uint32_t)output_capacity);
    result = exchange(c, ENCODE, request, reply, deadline);
    if (result != VE_OK)
        return result;
    *status = word(reply + 24);
    if (*status) {
        /* For synchronous ENCODE on the supported MCPs, 9 is emitted
         * after the backend returned an error. This exact, correlated
         * completion permits CLOSE only. No picture or lease is issued. */
        c->state = *status == VE_ENCODE_REJECTED ? CLOSE_ONLY : FAULTED;
        return VE_E_PEER_STATUS;
    }
    if (word(reply + 8) != word(request + 8) ||
        word(reply + 12) != word(request + 16) || word(reply + 20) != c->open_token) {
        c->state = FAULTED;
        return VE_E_REPLY;
    }
    size = word(reply + 16);
    if (!size || size > output_capacity) {
        c->state = FAULTED;
        return VE_E_BOUNDS;
    }
    c->lease = c->sequence;
    frame->lease = c->lease;
    frame->data = c->output.base + output_offset;
    frame->bytes = size;
    return VE_OK;
}

int ve_release(struct ve_client *c, uint32_t lease)
{
    if (!c || !lease || c->lease != lease)
        return VE_E_LEASE;
    c->lease = 0;
    return VE_OK;
}

int ve_close(struct ve_client *c, uint64_t deadline, uint32_t *status)
{
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    int result;
    if (!c || !status)
        return VE_E_ARGUMENT;
    if (c->lease)
        return VE_E_LEASE;
    if (c->state != OWNED && c->state != CLOSE_ONLY)
        return VE_E_STATE;
    result = begin(c, deadline);
    if (result != VE_OK)
        return result;
    result = exchange(c, CLOSE, request, reply, deadline);
    if (result != VE_OK)
        return result;
    *status = word(reply + 8);
    if (*status) {
        c->state = FAULTED;
        return VE_E_PEER_STATUS;
    }
    c->state = READY;
    return VE_OK;
}

int ve_deinit(struct ve_client *c, uint64_t deadline)
{
    uint8_t request[VE_WIRE_BYTES] = {0};
    uint8_t reply[VE_WIRE_BYTES];
    int result;
    if (!c)
        return VE_E_ARGUMENT;
    if (c->lease)
        return VE_E_LEASE;
    if (c->state != READY)
        return VE_E_STATE;
    result = begin(c, deadline);
    if (result != VE_OK)
        return result;
    result = exchange(c, DEINIT, request, reply, deadline);
    unmap_buffers(c);
    if (result == VE_OK)
        c->state = DONE;
    return result;
}

int ve_abandon(struct ve_client *c)
{
    if (!c)
        return VE_E_ARGUMENT;
    if (c->lease)
        return VE_E_LEASE;
    unmap_buffers(c);
    c->state = ABANDONED;
    return VE_OK;
}
