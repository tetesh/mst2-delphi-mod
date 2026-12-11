#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src/most/common/disconnect_ack.h"
#include "../../src/most/client/src/route_binding.h"

struct registry {
    unsigned route;
    int locked;
    unsigned rival;
};

static int lock(void *p)
{
    struct registry *registry = p;
    assert(!registry->locked);
    if (registry->rival) registry->route = registry->rival;
    return registry->locked = 1;
}
static void unlock(void *p)
{
    struct registry *registry = p;
    assert(registry->locked);
    registry->locked = 0;
}
static unsigned read_route(void *p)
{
    struct registry *registry = p;
    assert(registry->locked);
    return registry->route;
}
static int cas_route(void *p, unsigned old, unsigned next)
{
    struct registry *registry = p;
    assert(registry->locked && registry->route == old);
    registry->route = next;
    return 1;
}

int main(void)
{
    unsigned char header[32] = {[4]=23,[12]=0x9b,[13]=5,[18]=34,[24]=1};
    unsigned char packet[23] = {21,5,0x17,0xd6,1,0x0c,0xcf,13,0,2,
                               0,0x32,0,0,0,0,0,0,0,0,0,0,6};
    struct release_record ack;
    const struct release_record pending = {
        .generation=2,.context=0x6b0001,.function=0xccf,.tag=6,.endpoint=0xffff0000u,.state=SUBMITTED
    };
    assert(disconnect_ack_decode(&ack,2,230,header,packet,sizeof packet));
    assert(disconnect_ack_matches(&ack,&pending,2,230));
    assert(ack.resource==0x05170032);
    assert(!disconnect_ack_matches(&ack,&pending,3,230));
    assert(!disconnect_ack_matches(&ack,&pending,2,231));
    struct release_record changed = pending;
    changed.tag++;
    assert(!disconnect_ack_matches(&ack,&changed,2,230));
    changed=pending;
    changed.endpoint=0x05170033u;
    assert(!disconnect_ack_matches(&ack,&changed,2,230));
    changed.endpoint=0x05170032u;
    assert(disconnect_ack_matches(&ack,&changed,2,230));
    changed.state=ACKED;
    assert(!disconnect_ack_matches(&ack,&changed,2,230));
    changed=pending;
    changed.state=SUBMITTING;
    assert(!disconnect_ack_matches(&ack,&changed,2,230));
    packet[19]=2;
    assert(disconnect_ack_decode(&ack,2,230,header,packet,sizeof packet));
    assert(!disconnect_ack_matches(&ack,&pending,2,230));
    packet[19]=0;
    packet[7]=10;
    assert(!disconnect_ack_decode(&ack,2,230,header,packet,sizeof packet));
    packet[7]=13;
    header[18]=33;
    assert(!disconnect_ack_decode(&ack,2,230,header,packet,sizeof packet));
    header[18]=34;
    header[24]=2;
    assert(!disconnect_ack_decode(&ack,2,230,header,packet,sizeof packet));

    struct registry registry = {0};
    struct rb_io io = {lock,unlock,read_route,cas_route,&registry};
    struct rb_state route = {0};
    registry.route=120;
    assert(rb_bind(&route,&io,90,91,120,230)==RB_BOUND);
    registry.route=0;
    route.owned=0;
    assert(rb_recover_route(&route,&io,230,120)==RB_REFUSED);
    assert(rb_recover_route(&route,&io,231,232)==RB_REFUSED);
    registry.rival=555;
    assert(rb_recover_route(&route,&io,230,232)==RB_CONFLICT);
    assert(registry.route==555 && route.new_coid==230 && !route.owned);
    registry=(struct registry){0};
    assert(rb_recover_route(&route,&io,230,232)==RB_BOUND);
    assert(registry.route==232 && route.new_coid==232 && route.owned);
    registry.route=0;
    route.owned=0;
    assert(rb_recover_route(&route,&io,232,232)==RB_BOUND);
    assert(registry.route==232 && route.owned);
    assert(rb_restore(&route,&io)==RB_RESTORED && registry.route==120);
    puts("disconnect ACK and detached route regression passed");
}
