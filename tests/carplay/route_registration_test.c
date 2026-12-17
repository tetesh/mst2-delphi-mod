#include "route_registration.h"

#include <assert.h>
#include <dlfcn.h>
#include <string.h>

#if defined(PROVIDE_HOST_SYMBOL)
__attribute__((visibility("default"))) unsigned ipod_log(void)
{
    return 17;
}
#endif

int main(void)
{
    struct cp_route_message_descriptor *const table = cp_route_message_descriptors();
    assert(table == cp_route_message_descriptors());
    assert(CP_ROUTE_MESSAGE_DESCRIPTOR_COUNT == 3);
    assert(!table[0].name && !table[0].flags && !table[0].reply && !table[0].handler);
    for (unsigned i = 1; i < CP_ROUTE_MESSAGE_DESCRIPTOR_COUNT; ++i) {
        assert(table[i].name && *table[i].name);
        assert(table[i].flags == 2 && !table[i].reply && !table[i].handler);
    }
    assert(strcmp(table[1].name, table[2].name));

    void *handle = cp_route_host_image();
#if defined(PROVIDE_HOST_SYMBOL)
    assert(handle && cp_route_host_image() == handle);
    unsigned (*log_function)(void) = (unsigned (*)(void))dlsym(handle, "ipod_log");
    assert(log_function && log_function() == 17);
#else
    assert(!handle && !cp_route_host_image());
#endif
    return 0;
}
