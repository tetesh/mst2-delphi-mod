#ifndef CP_ROUTE_BINDING_H
#define CP_ROUTE_BINDING_H
#include <stdint.h>
void cp_route_binding_security(uint64_t boot, uint64_t session, uint64_t auth_epoch,
                               uint64_t security_ms, uint64_t provider_ms);
void cp_route_binding_video(uint64_t session, uint32_t generation);
void cp_route_binding_forget(uint64_t session);
#endif
