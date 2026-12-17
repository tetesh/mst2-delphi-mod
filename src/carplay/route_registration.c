#include "route_registration.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(struct cp_route_message_descriptor) == 12, "OEM descriptor size");
_Static_assert(offsetof(struct cp_route_message_descriptor, name) == 0, "OEM name offset");
_Static_assert(offsetof(struct cp_route_message_descriptor, flags) == 4, "OEM flags offset");
_Static_assert(offsetof(struct cp_route_message_descriptor, reply) == 6, "OEM reply offset");
_Static_assert(offsetof(struct cp_route_message_descriptor, handler) == 8, "OEM handler offset");
#endif

struct cp_route_message_descriptor *cp_route_message_descriptors(void)
{
    static struct cp_route_message_descriptor table[CP_ROUTE_MESSAGE_DESCRIPTOR_COUNT] = {
        [1] = {.name = "Route state update", .flags = 2},
        [2] = {.name = "Route maneuver update", .flags = 2}
    };
    return table;
}

static void *main_image;

static void identify_host(void)
{
    void *handle = dlopen(NULL, RTLD_LAZY);
    if (!handle)
        return;
    if (dlsym(handle, "ipod_log"))
        main_image = handle;
    else
        dlclose(handle);
}

void *cp_route_host_image(void)
{
    static pthread_once_t first_lookup = PTHREAD_ONCE_INIT;
    if (pthread_once(&first_lookup, identify_host) != 0)
        return NULL;
    return main_image;
}
