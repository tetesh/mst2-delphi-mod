#ifndef CP_IAP2_ROUTE_WORKER_H
#define CP_IAP2_ROUTE_WORKER_H

#include "iap2_route_wire.h"

struct cp_iap2_route_worker;

struct cp_iap2_route_ops {
    void *context;
    /* Send on the ordinary driver endpoint for this authorization generation.
     * Return zero only after local API success. The call must be bounded. */
    int (*start)(void *context, uint32_t generation, const uint8_t *packet, size_t size);
    int (*publish)(void *context, const uint8_t record[CP_IAP2_ROUTE_SIZE]);
};

struct cp_iap2_route_worker *cp_iap2_route_create(const struct cp_iap2_route_identity *identity,
                                                 const struct cp_iap2_route_ops *ops);
/* The origin must observe both actual authentication and accepted identification. */
int cp_iap2_route_authorize(struct cp_iap2_route_worker *worker, uint32_t generation,
                            uint64_t authenticated_ms);
void cp_iap2_route_end(struct cp_iap2_route_worker *worker, uint32_t generation);
/* Accept a borrowed, complete control frame. Does not take ownership. */
void cp_iap2_route_receive(struct cp_iap2_route_worker *worker, uint32_t generation,
                           const uint8_t *packet, size_t size);
void cp_iap2_route_loss(struct cp_iap2_route_worker *worker, uint32_t generation);
/* Unregister driver callbacks before joining and disposing the worker. */
void cp_iap2_route_destroy(struct cp_iap2_route_worker *worker);
uint64_t cp_iap2_route_monotonic_ns(void);

#endif
