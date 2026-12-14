#ifndef VE_CLIENT_H
#define VE_CLIENT_H

#include <stddef.h>
#include <stdint.h>

enum {
    VE_WIRE_BYTES = 56,
    VE_OPEN_WORDS = 12,
    VE_MAX_WAIT_MS = 5000,
    VE_ENCODE_REJECTED = 9,
    VE_PARAMS_REJECTED = 19
};

enum ve_result {
    VE_OK = 0,
    VE_E_ARGUMENT,
    VE_E_STATE,
    VE_E_UNSAFE,
    VE_E_TIMEOUT,
    VE_E_IO,
    VE_E_REPLY,
    VE_E_VERSION,
    VE_E_BOUNDS,
    VE_E_PEER_STATUS,
    VE_E_LEASE
};

enum ve_buffer { VE_INPUT, VE_OUTPUT };

/* GetParams words start at reply +12. SetParams words start at request +8. */
enum ve_param {
    VE_PARAM_HEIGHT, VE_PARAM_WIDTH, VE_PARAM_REF_FPS, VE_PARAM_TARGET_FPS,
    VE_PARAM_BITRATE, VE_PARAM_INTRA, VE_PARAM_CAPTURE_WIDTH,
    VE_PARAM_FORCE, VE_PARAM_INTER, VE_PARAM_COUNT
};

struct ve_params {
    uint32_t words[VE_PARAM_COUNT];
};

struct ve_io {
    void *context;
    /* Requires exclusive ownership of command and response endpoints. */
    int exclusive;
    int (*now_ms)(void *context, uint64_t *now);
    /* One request and one reply, no queue scanning or discarding. Absolute monotonic deadline. */
    int (*exchange)(void *context, const uint8_t request[VE_WIRE_BYTES],
                    uint8_t reply[VE_WIRE_BYTES], size_t *received, uint64_t deadline);
    /* Adapter validates the address in its own address space before mapping. */
    void *(*map)(void *context, enum ve_buffer kind, uint32_t address,
                 size_t bytes, int writable);
    void (*unmap)(void *context, void *address, size_t bytes);
};

struct ve_mapping {
    uint8_t *base;
    uint32_t address;
    size_t bytes;
};

/* One caller thread, one in-flight request. Start only with a fresh exclusive transport. */
struct ve_description {
    uint32_t status;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t output_address;
    uint32_t output_bytes;
    uint32_t input_address;
    uint32_t input_bytes;
};

struct ve_client {
    struct ve_io io;
    struct ve_mapping input;
    struct ve_mapping output;
    struct ve_description description;
    uint32_t open_token;
    uint32_t sequence;
    uint32_t lease;
    uint32_t frame_number;
    size_t frame_bytes;
    unsigned state;
};

struct ve_frame {
    const uint8_t *data;
    size_t bytes;
    uint32_t lease;
};

int ve_init(struct ve_client *client, const struct ve_io *io);
int ve_handshake(struct ve_client *client, uint64_t deadline_ms);
/* Commands share the caller's absolute monotonic deadline across exchanges. */
/* Acquires protocol ownership and reports caps without mapping video buffers. */
int ve_handshake_describe(struct ve_client *client, uint64_t deadline_ms);
/* Optional after Describe, once the adapter has checked both negotiated areas. */
int ve_map_buffers(struct ve_client *client);
int ve_completed(const struct ve_client *client);
/* NAV VE_Open parameter order. Words 3/4 give buffer dimensions and 5/6 give image dimensions.
 * Word 1 must be zero for the synchronous path. */
int ve_open(struct ve_client *client, const uint32_t parameters[VE_OPEN_WORDS],
            uint64_t deadline_ms, uint32_t *status);
int ve_get_params(struct ve_client *client, struct ve_params *parameters,
                  uint64_t deadline_ms, uint32_t *status);
/* A correlated status 19 preserves ownership for Close only. */
int ve_set_params(struct ve_client *client, const struct ve_params *parameters,
                  uint64_t deadline_ms, uint32_t *status);
/* The model takes one contiguous packed 4:2:0 frame. Its stride contract is local. */
int ve_encode(struct ve_client *client, const uint8_t *source, size_t source_bytes,
              size_t input_offset, size_t output_offset, size_t output_capacity,
              uint64_t deadline_ms, struct ve_frame *frame, uint32_t *status);
/* A frame is borrowed until release. During a borrow no Encode, Close or unmap can run. */
int ve_release(struct ve_client *client, uint32_t lease);
int ve_close(struct ve_client *client, uint64_t deadline_ms, uint32_t *status);
int ve_deinit(struct ve_client *client, uint64_t deadline_ms);
/* Drops only local mappings. Remote state may be ambiguous, so do not reuse the endpoint. */
int ve_abandon(struct ve_client *client);

#endif
