#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../src/most/common/disconnect_ack.h"
#include "../../src/most/client/src/route_binding.h"

#ifdef D6_PARKED_FIXTURE
#include "permanent_control.h"
#include "gfx_reply.h"

typedef unsigned char U8;
typedef unsigned U;

enum { OP_ERR_METH = 9, OP_ERROR_PROP = 15 };
struct req {
    unsigned fn;
    struct gfx_pending pend;
    unsigned method_progress, map_repeated;
};

static const uint32_t g_ctx = 0x6b0001u;
static unsigned g_peer_node = 0x0517u, g_peer_handle = 0x0032u;
static unsigned g_dst_app = 34, g_peer_ok, g_registered = 1;
static unsigned perm_generation = 2, perm_enabled = 1, perm_orphan;
static unsigned perm_d6_unsettled, perm_cleanup_unknown;
static unsigned route = 1, sends, progress, resolved, consumed, repeat_expected;
static int lower_result, g_clock_bad;
static enum aa_perm_gate command_gate = AA_PERM_ALLOW;
static unsigned clock_ms = 100;
static unsigned now_ms(void) { return clock_ms; }
static struct aa_perm_page control;
static struct aa_perm_mapping perm_control = {.page=&control};

static int sal_send(unsigned app, unsigned thread, unsigned event, const U8 *p, U length)
{
    assert(app==34 && thread==7 && event==1435 && length==22 && p[21]==3);
    struct release_record record;
    assert(release_read(&control.mutation[MUT_MAP], &record) &&
           record.state==(repeat_expected ? SUBMITTED : SUBMITTING));
    ++sends;
    return lower_result;
}
static struct { int (*sal_send)(unsigned, unsigned, unsigned, const U8 *, U); } g = {sal_send};

static enum aa_perm_gate perm_command(struct aa_perm_value *command)
{
    *command = (struct aa_perm_value){.generation=perm_generation,.state=route ? AA_PERM_ROUTE : 0};
    return command_gate;
}
static int perm_cleanup_route(void) { return route && !perm_orphan; }
static void slog(const char *event, unsigned a, const char *name, unsigned b)
{
    (void)a; (void)name; (void)b;
    if (!strcmp(event,"OLD_D6_PROGRESS")) ++progress;
    if (!strcmp(event,"OLD_D6_RESOLVED")) ++resolved;
    if (!strcmp(event,"OLD_D6_SAVED_DISCONNECT_ACK")) ++consumed;
}

#include "d6_wait_runtime.inc"

static void frame(unsigned char *packet, unsigned function, unsigned op,
                  unsigned length, unsigned context, unsigned node)
{
    const unsigned char prefix[21] = {21,node>>8,node,0xd6,1,function>>8,function,op,0,length,0,0x32,
        0,0,0,0,context>>24,context>>16,context>>8,context,0};
    memcpy(packet,prefix,sizeof prefix);
}
static int old_reply(unsigned char *packet, unsigned length, unsigned source)
{
    struct gfx_view reply;
    assert(gfx_view(packet,length,&reply));
    return d6_resolve_old(&reply,source,packet,length);
}
static struct req start(unsigned fn, unsigned tag)
{
    struct req request = {.fn=fn};
    assert(gfx_pending_begin(&request.pend,107,1,fn,gfx_ops_for(fn),0xd6));
    request.pend.sender_handle=tag;
    return request;
}
static void check_d6_wait(void)
{
    const struct gfx_address address = {.node=0xffff,.context16=g_ctx,.fblock=0xd6,.inst=1};
    const struct gfx_args map = {.a=3};
    unsigned char packet[64];
    size_t n = gfx_build(packet,sizeof packet,&address,GFX_LAYER,&map);
    struct req layer = start(0x321,0);
    lower_result=-3;
    assert(ns_mutating_send(34,7,1435,packet,(unsigned)n)==-3);
    struct release_record record;
    assert(sends==1 && release_read(&control.mutation[MUT_MAP],&record));
    assert(record.state==DELIVERY_UNKNOWN);
    d6_repeat_map=1;
    assert(ns_mutating_send(34,7,1435,packet,(unsigned)n)==0 && sends==1);
    d6_repeat_map=0;
    d6_retain_request(&layer);

    frame(packet,0x321,12,1,0,0x0517);
    packet[21]=3;
    ++perm_generation;
    assert(!old_reply(packet,22,34));
    --perm_generation;
    route=0;
    assert(!old_reply(packet,22,34));
    route=1;
    assert(!old_reply(packet,22,35));
    packet[21]=2;
    assert(!old_reply(packet,22,34));
    packet[21]=3;
    command_gate=AA_PERM_RETRY;
    assert(old_reply(packet,22,34));
    assert(perm_d6_unsettled && resolved==0 && sends==1);
    d6_recheck_old_map();
    assert(perm_d6_unsettled && resolved==0 && sends==1);
    clock_ms+=10u;
    command_gate=AA_PERM_ALLOW;
    d6_recheck_old_map(); /* The first and only matching packet was consumed. */
    assert(!perm_d6_unsettled && resolved==1 && sends==1);
    assert(!old_reply(packet,22,34));
    assert(release_read(&control.mutation[MUT_MAP],&record) && record.state==ACKED);

    ++perm_generation;
    n = gfx_build(packet,sizeof packet,&address,GFX_LAYER,&map);
    lower_result=1;
    assert(ns_mutating_send(34,7,1435,packet,(unsigned)n)==1);
    uint32_t sequence=aa_perm_get(&control.mutation[MUT_MAP].sequence);
    d6_repeat_map=repeat_expected=1;
    lower_result=-3;
    assert(ns_mutating_send(34,7,1435,packet,(unsigned)n)==-3);
    assert(aa_perm_get(&control.mutation[MUT_MAP].sequence)==sequence);
    assert(release_read(&control.mutation[MUT_MAP],&record) &&
           record.state==SUBMITTED && record.resource==2);
    d6_repeat_map=repeat_expected=0;
    layer.map_repeated=1;
    d6_retain_request(&layer);
    frame(packet,0x321,12,1,0,0x0517);
    packet[21]=3;
    assert(!old_reply(packet,22,34)); /* Could be a delayed duplicate. */
    assert(perm_d6_unsettled && d6_parked_count==1 && sends==3);
    /* Independent tagged Disconnect cases with the old MAP unresolved. */
    g_peer_ok=1;
    struct req close = start(0xccf,12);
    struct release_record pending = {
        .generation=perm_generation,.context=g_ctx,.function=0xccf,.tag=12,
        .endpoint=0x05170032u,.state=SUBMITTED
    };
    release_write(&control.mutation[MUT_DISCONNECT],pending);
    d6_retain_request(&close);
    frame(packet,0xccf,10,2,0,0x0517);
    packet[21]=0;
    packet[22]=12;
    assert(old_reply(packet,23,34) && old_reply(packet,23,34));
    assert(progress==1 && d6_parked_count==2);
    frame(packet,0xccf,13,2,0,0x0518);
    assert(!old_reply(packet,23,34));

    struct release_record ack = {
        .generation=perm_generation,.context=0,.function=0xccf,.tag=12,
        .resource=0x05170032u,.endpoint=230,.state=ACKED,.result=13
    };
    release_write(&control.disconnect_ack,ack);
    route=0;
    d6_resolve_saved_ack();
    assert(consumed==0 && d6_parked_count==2);
    route=1;
    d6_resolve_saved_ack();
    d6_resolve_saved_ack();
    assert(consumed==1 && d6_parked_count==1 && perm_d6_unsettled);
    assert(release_read(&control.mutation[MUT_DISCONNECT],&record));
    assert(record.state==ACKED && record.result==13);

    close=start(0xccf,13);
    pending.tag=13;
    release_write(&control.mutation[MUT_DISCONNECT],pending);
    d6_retain_request(&close);
    d6_resolve_saved_ack(); /* Old receipt must not complete the new tag. */
    assert(consumed==1 && d6_parked_count==2);
    frame(packet,0xccf,9,3,g_ctx,0x0517);
    packet[21]=0;
    packet[22]=13;
    packet[23]=1;
    assert(old_reply(packet,24,34));
    assert(perm_cleanup_unknown && perm_d6_unsettled && d6_parked_count==1);
}
#endif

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
        .generation=2,.context=0x6b0001,.function=0xccf,.tag=6,.endpoint=0x05170032u,.state=SUBMITTED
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
    changed.endpoint=0xffff0000u;
    assert(!disconnect_ack_matches(&ack,&changed,2,230));
    changed=pending;
    changed.context=0;
    assert(!disconnect_ack_matches(&ack,&changed,2,230));
    changed=pending;
    changed.state=DELIVERY_UNKNOWN;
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
#ifdef D6_PARKED_FIXTURE
    check_d6_wait();
    puts("D6 waits, old MAP attribution and saved Disconnect receipt passed");
#else
    puts("disconnect ACK and detached route regression passed");
#endif
}
