#include "nav_native_state.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t word(const unsigned char *b)
{
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 |
           (uint32_t)b[2] << 8 | b[3];
}

static void sample(struct nav_native_state *state, struct nav_native_observation *observation,
                   unsigned char *record, uint64_t at, uint32_t epoch, unsigned flags)
{
    assert(nav_native_sample_frame(state, observation, record, 48, at) == 48);
    assert(memcmp(record, "ANV3", 4) == 0);
    uint64_t stamped_at = (uint64_t)word(record + 32) << 32 | word(record + 36);
    assert(stamped_at == at);
    assert(word(record + 40) == epoch && "wrong observation continuity epoch");
    assert(record[4] == flags);
}

static void continuity(void)
{
    struct nav_native_state state;
    struct nav_native_observation observation = {0};
    unsigned char record[48];
    uint64_t at = UINT64_C(0x100000000);

    nav_native_init(&state, 99, 0);
    nav_native_lease(&state, 7, 101, 32);
    sample(&state, &observation, record, at, 1, 17);
    sample(&state, &observation, record, at + 500, 1, 17);
    sample(&state, &observation, record, at + 1999, 1, 17);
    sample(&state, &observation, record, at + 3499, 2, 17);

    uint32_t serial = word(record + 16);
    assert(nav_native_sample_frame(&state, &observation, record, 48, at + 3498) == 0);
    assert(word(record + 16) == serial);
    nav_native_lease(&state, 8, 101, 32);
    sample(&state, &observation, record, at + 3500, 3, 17);
    nav_native_retire(&state);
    sample(&state, &observation, record, at + 3501, 4, 0);
}

static void wire(void)
{
    struct nav_native_state state;
    unsigned char record[48];

    uint64_t at = (uint64_t)INT64_MAX - 1500;
    assert(nav_video_encode_timed(record, sizeof record, 99, 1, 7, 101, 32, 17, at, 1) == 48);
    assert(word(record + 28) == (1500u << 16) && "wrong ANV3 TTL");
    assert(nav_video_encode_timed(record, sizeof record, 99, 2, 7, 101, 32, 17, at + 1, 1) == 0);

    nav_native_init(&state, 99, 0);
    nav_native_lease(&state, 7, 101, 32);
    assert(nav_native_frame(&state, record, sizeof record) == 36);
    assert(memcmp(record, "ANV1", 4) == 0);
    assert(word(record + 28) == (500u << 16));
}

#ifdef NAV_OBSERVATION_MAP_FIXTURE
#include "nav_lease.h"
#include "nav_ram_wire.h"
#include "permanent_control.h"

static struct nav_native_state nr_state = {.nonce=99,.sequence=3};
static struct nav_lease ns_lease = {.state=NAV_OWNED,.token=7,.label=101,.width=32};
static const char *nr_ready_path = "ready";
static uint32_t nr_authority_floor,nr_authority_flags,nr_authority_token,nr_authority_epoch;
static uint32_t nr_ready_serial=10;
static unsigned perm_enabled=1,perm_reference_floor=2,nr_published=6;
static unsigned nr_history_sequence[6]={6,0,0,0,4,5};
static unsigned nr_history_time[6]={900,0,0,0,700,800};
static unsigned clock_ms=1000,g_clock_bad,read_delay;
static const unsigned char *ready_read;

static unsigned now_ms(void) { return clock_ms; }
size_t nav_ram_read(const char *path,unsigned char *out,size_t cap)
{
    assert(strcmp(path,"ready")==0 && cap==32);
    clock_ms+=read_delay;
    if (!ready_read) return 0;
    memcpy(out,ready_read,cap);
    return cap;
}

#include "nav_map_ready.inc"

static void map_ready(void)
{
    navram_note_authority(1); /* Flags zero: parked or unallocated. */
    ready_read=ready_same;
    assert(!navram_map_ready(5));
    nav_native_lease(&nr_state,7,101,32);
    nr_state.sequence=4;
    navram_note_authority(2);
    assert(!navram_map_ready(3));
    ready_read=ready_earlier;
    assert(!navram_map_ready(5));
    ready_read=ready_same;
    assert(navram_map_ready(5));
    ready_read=ready_later;
    assert(navram_map_ready(5));
    clock_ms=1300;
    assert(navram_map_ready(5));
    read_delay=1;
    assert(!navram_map_ready(5)); /* Command expires during ready I/O. */
    read_delay=0;
    clock_ms=1000;
    ready_read=ready_withdrawn;
    assert(!navram_map_ready(5));
    ready_read=NULL;
    assert(!navram_map_ready(5));

    /* Lease token is stable while CM changes the native flags. Both
     * the pending intent and Ready pulse must reference this new phase. */
    nr_state.flags=19;
    ready_read=ready_later;
    assert(!navram_map_ready(5));
    nr_state.sequence=6;
    navram_note_authority(2);
    assert(!navram_map_ready(5));
    ready_read=ready_same;
    assert(!navram_map_ready(6));
    ready_read=ready_later;
    assert(navram_map_ready(6));
    nr_ready_serial=12;
    assert(!navram_map_ready(6));
    nr_ready_serial=11;
    clock_ms=1401;
    assert(!navram_map_ready(6));
    clock_ms=1000;
    ns_lease.state=NAV_RELEASING;
    assert(!navram_map_ready(6));
}
#define RECV_SLICE_MS 250u
#define D6_AUTHORITY_WAIT_MS 3000u
#define NAVRAM_HMI_FRESH_MS 1000u
#define NAVRAM_HMI_PLAYING_MS 2500u
#define TT_DENIED 4u
#define TRC_ADMIT_DENIED 1u
static unsigned nr_configured=1,nr_enabled=1,nr_hmi_ready,nr_hmi_started=1,nr_hmi_at,ns_abort;
static unsigned perm_ready_before,nr_ready_reference,nr_requested=1;
static unsigned perm_generation=2,g_tx_terminal,pulse_at,withdraw_at,polls,rate_observed;
struct req;
static enum aa_perm_gate perm_leg_command(void) { return AA_PERM_ALLOW; }
static int ns_leg_abort(void) { return ns_abort; }
static int navsd_selection_permitted(void) { return 1; }
static int navsd_video_lease_valid(void) { return ns_lease.state==NAV_OWNED; }
static int navsd_cm_accepted(void) { return (nr_state.flags&2u)!=0; }
static unsigned collect(unsigned slice,struct req *request)
{
    assert(!request && slice==RECV_SLICE_MS);
    clock_ms+=slice;
    return 0;
}
static void navram_map_observed(void)
{
    assert(nr_state.flags==19);
    nav_native_map(&nr_state,1);
    ++nr_state.sequence;
    navram_note_authority(2);
}
static void navram_poll(void)
{
    ++polls;
    if (withdraw_at && clock_ms>=withdraw_at) {
        nr_hmi_ready=0;
        ns_abort=1;
    } else if (pulse_at && clock_ms>=pulse_at) {
        nr_ready_reference=nr_state.sequence;
        nr_hmi_at=clock_ms;
        ++nr_ready_serial;
    }
}
static void slog(const char *event,unsigned generation,const char *label,unsigned detail)
{
    (void)event; (void)generation; (void)label; (void)detail;
}
static void ns_trace_admit(unsigned event) { assert(event==TRC_ADMIT_DENIED); }
static int immediate_rate2(void)
{
    ++rate_observed;
    return (nr_state.flags==23 && nr_ready_reference==nr_state.sequence) ? 2 : 0;
}

#include "post_connect_wait.inc"

static void reset_post_connect(unsigned ready,unsigned withdrawal)
{
    ns_lease.state=NAV_OWNED;
    ns_abort=0;
    nr_state.flags=19;
    nr_state.sequence=70;
    navram_note_authority(2);
    nr_ready_reference=nr_state.sequence;
    nr_hmi_at=clock_ms=10000;
    nr_ready_serial=10;
    perm_ready_before=0;
    nr_hmi_ready=1;
    pulse_at=ready;
    withdraw_at=withdrawal;
    g_tx_terminal=polls=rate_observed=0;
}

static void post_connect(void)
{
    reset_post_connect(10750,0);
    assert(observe_first_rate()==2 && rate_observed==1 && polls==4 && clock_ms==10750);
    assert(navsd_hmi_playing());

    reset_post_connect(10750,10500);
    assert(!observe_first_rate() && !rate_observed && clock_ms==10500);
    assert(g_tx_terminal==TT_DENIED);

    reset_post_connect(13000,0);
    assert(!observe_first_rate() && !rate_observed && clock_ms==13000);
    assert(g_tx_terminal==TT_DENIED);
    puts("PASS post-Connect ready23 gates immediate Rate2, withdrawal and timeout");
}

#endif

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (strcmp(argv[1], "continuity") == 0)
        continuity();
    else if (strcmp(argv[1], "wire") == 0)
        wire();
#ifdef NAV_OBSERVATION_MAP_FIXTURE
    else if (strcmp(argv[1], "map_ready") == 0) {
        map_ready();
        post_connect();
    }
#endif
    else
        return 2;
    printf("PASS ANV3 native %s\n", argv[1]);
    return 0;
}
