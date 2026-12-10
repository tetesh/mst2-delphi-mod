#ifndef VE_EASY_H
#define VE_EASY_H

#include "core/ve_client.h"

#include <stdio.h>

#define VE_RESPONSE_QUEUE "VEncoderRsp_Mcp2ApQueue"
#define VE_COMMAND_QUEUE "VEncoderCmd_Ap2McpQueue"

struct ve_easy_api {
    void *(*open_reader)(const char *name, int broker_arg);
    void *(*open_writer)(const char *name, int broker_arg);
    int (*alloc)(void *writer, uint32_t bytes, void **payload, int timeout_ms);
    int (*put)(void *writer, uint32_t bytes, void *payload);
    int (*get)(void *reader, void **payload, uint32_t *bytes, int timeout_ms);
    int (*free_message)(void *reader, void *payload);
    int (*close_reader)(void *reader);
    int (*close_writer)(void *writer);
};

struct ve_easy_config {
    /* Caller must arrange external exclusion, replace/reset any previous
     * session, and keep it exclusive until the child has finished. */
    int external_exclusive_fresh;
    void *clock_context;
    int (*now_ms)(void *context, uint64_t *now);
    void *map_context;
    void *(*map)(void *context, enum ve_buffer kind, uint32_t address,
                 size_t bytes, int writable);
    void (*unmap)(void *context, void *address, size_t bytes);
    void (*before_encode_publish)(void);
    FILE *diagnostic;
};

/* Zero-initialize once. Run inside a disposable, externally supervised process:
 * the original API can block or exit the whole process during Open. */
struct ve_easy {
    struct ve_easy_api api;
    struct ve_easy_config config;
    void *reader;
    void *writer;
    const struct ve_client *client;
    const char *stage;
    int api_code;
    unsigned state;
#if HWVE_WORKER_DIAGNOSTICS
    uint64_t *encode_get_wait_ns; /* Set only around a measured ENCODE. */
#endif
};

int ve_easy_connect(struct ve_easy *easy, const struct ve_easy_api *api,
                    const struct ve_easy_config *config);
int ve_easy_init_core(struct ve_easy *easy, struct ve_client *client);
int ve_easy_finish(struct ve_easy *easy, const struct ve_client *client);

#endif
