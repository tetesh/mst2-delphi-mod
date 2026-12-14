#include "progress_watchdog.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>

static struct aa_perm_progress_sample active(void)
{
    return (struct aa_perm_progress_sample){
        .leg=1, .view=1, .phone_pid=10, .phone_generation=2, .phone_binding=3,
        .aa_frames=20, .permitted=1, .pending=1
    };
}

/* Drive all intervening controller polls; unexpected early expiry fails. */
static int at(struct aa_perm_progress_watchdog *state,
              struct aa_perm_progress_sample sample, uint32_t now)
{
    while (state->armed && (uint32_t)(now-state->sampled_ms)>100u) {
        assert(!aa_perm_progress_stalled(state,sample,state->sampled_ms+100u));
    }
    return aa_perm_progress_stalled(state,sample,now);
}

int main(void)
{
    struct aa_perm_progress_watchdog state={0};
    struct aa_perm_progress_sample sample=active();
    assert(!aa_perm_progress_stalled(&state,sample,100));
    assert(!at(&state,sample,5099));
    assert(at(&state,sample,5100));
    assert(!aa_perm_progress_stalled(&state,sample,5200)); /* One action per stall. */
    ++sample.aa_frames;
    assert(!aa_perm_progress_stalled(&state,sample,5300));
    assert(at(&state,sample,10300));

    /* No new work, an unauthorized view or a pause never spends the deadline. */
    for (unsigned field=0;field<2;++field) {
        state=(struct aa_perm_progress_watchdog){0}; sample=active();
        assert(!aa_perm_progress_stalled(&state,sample,100));
        if(field)sample.permitted=0;else sample.pending=0;
        assert(!aa_perm_progress_stalled(&state,sample,90000));
        sample=active();
        assert(!aa_perm_progress_stalled(&state,sample,90001));
        assert(!at(&state,sample,95000));
        assert(at(&state,sample,95001));
    }

    /* Each ownership boundary starts its own window, including repeated replug. */
    for (unsigned field=0;field<5;++field) {
        state=(struct aa_perm_progress_watchdog){0}; sample=active();
        assert(!aa_perm_progress_stalled(&state,sample,100));
        switch(field) {
        case 0:++sample.leg;break; case 1:++sample.view;break;
        case 2:++sample.phone_pid;break; case 3:++sample.phone_generation;break;
        default:++sample.phone_binding;break;
        }
        assert(!aa_perm_progress_stalled(&state,sample,5100));
        assert(at(&state,sample,10100));
    }
    /* Real AA progress keeps a busy pipeline alive, including counter wrap. */
    state=(struct aa_perm_progress_watchdog){0}; sample=active();
    sample.aa_frames=UINT32_MAX;
    assert(!aa_perm_progress_stalled(&state,sample,100));
    sample.aa_frames=0;
    assert(!aa_perm_progress_stalled(&state,sample,5000));
    assert(!at(&state,sample,9999));
    assert(at(&state,sample,10000));
    /* Monotonic millisecond wrap is ordinary; a backwards clock rearms safely. */
    state=(struct aa_perm_progress_watchdog){0}; sample=active();
    assert(!aa_perm_progress_stalled(&state,sample,UINT32_MAX-1000u));
    assert(!at(&state,sample,3998));
    assert(at(&state,sample,3999));
    state=(struct aa_perm_progress_watchdog){0};
    assert(!aa_perm_progress_stalled(&state,sample,10000));
    assert(!aa_perm_progress_stalled(&state,sample,9999));
    assert(!at(&state,sample,14998));
    assert(at(&state,sample,14999));
    /* Missing observations across a scheduling/power pause do not prove a stall. */
    state=(struct aa_perm_progress_watchdog){0};sample=active();
    assert(!aa_perm_progress_stalled(&state,sample,100));
    assert(!aa_perm_progress_stalled(&state,sample,10000));
    assert(!at(&state,sample,14999));
    assert(at(&state,sample,15000));
    /* Incomplete identities cannot authorize recovery. */
    for (unsigned field=0;field<5;++field) {
        state=(struct aa_perm_progress_watchdog){0};sample=active();
        switch(field) {
        case 0:sample.leg=0;break;case 1:sample.view=0;break;
        case 2:sample.phone_pid=0;break;case 3:sample.phone_generation=0;break;
        default:sample.phone_binding=0;break;
        }
        assert(!aa_perm_progress_stalled(&state,sample,100));
        assert(!aa_perm_progress_stalled(&state,sample,100000));
    }
    puts("PASS progress watchdog: deadlines, pauses, idle, ownership, real progress and wraps");
    return 0;
}
