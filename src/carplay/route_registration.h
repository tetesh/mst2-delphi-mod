#ifndef CP_ROUTE_REGISTRATION_H
#define CP_ROUTE_REGISTRATION_H

#include <stdint.h>

struct cp_route_message_descriptor {
    const char *name;
    uint16_t flags;
    uint16_t reply;
    void *handler;
};

enum { CP_ROUTE_MESSAGE_DESCRIPTOR_COUNT = 3 };

/* The driver borrows this table for the process lifetime. Its entry pointer
 * has a writable ABI type, but the caller does not modify the table. */
struct cp_route_message_descriptor *cp_route_message_descriptors(void);

/* Borrow the retained main-image handle after the host check. */
void *cp_route_host_image(void);

#endif
