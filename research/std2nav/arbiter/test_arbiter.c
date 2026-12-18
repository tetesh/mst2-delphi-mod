#include "arbiter.h"

#include <assert.h>
#include <stdio.h>

static struct arbiter a;
static const struct arbiter_epochs epochs = {9, 10, 11, 12, 13};

static struct arbiter_token ambient(void)
{
    struct arbiter_token token = {0};
    token.epochs = epochs;
    return token;
}

static struct arbiter_result fire(enum arbiter_event_type type, struct arbiter_token token,
                                  uint32_t proof, uint32_t value)
{
    struct arbiter_event e = {type, token, proof, value, 0};
    return arbiter_step(&a, &e);
}

static struct arbiter_result intent(enum arbiter_event_type type, uint32_t value)
{
    uint32_t proof = ARB_EXACT_NATIVE_SOURCE;
    if (type == ARB_AA_WANT || type == ARB_AA_CANCEL)
        proof = ARB_LIVE_AA_INTENT;
    return fire(type, ambient(), proof, value);
}

static void arm(void)
{
    arbiter_init(&a, epochs, 1);
    fire(ARB_ARM, ambient(), ARB_ARM_PROOF, 0);
    assert(a.phase == ARB_FREE);
}

static struct arbiter_token begin_aa(uint32_t nonce)
{
    struct arbiter_result r = intent(ARB_AA_WANT, nonce);
    assert(r.actions == ARB_REQUEST_OPEN);
    assert(r.request.owner == ARB_AA && r.request.operation == ARB_OPEN);
    assert(r.request.lease == r.request.seq && r.request.lease);
    return r.request;
}

static struct arbiter_result actual(struct arbiter_token token, uint32_t status)
{
    return fire(ARB_CS_TERMINAL, token, ARB_ACTUAL_CS_RESULT, status);
}

static struct arbiter_result delivered(struct arbiter_token token, uint32_t status)
{
    if (token.owner == ARB_NATIVE)
        return fire(ARB_NATIVE_DISPATCHED, token, ARB_ACTUAL_NAV_DISPATCH_RETURN, status);
    return fire(ARB_AA_RECEIPT, token, ARB_ACTUAL_AA_RECEIPT, status);
}

static struct arbiter_result lower_open(struct arbiter_token token, uint32_t allocation)
{
    return fire(ARB_LOWER_OPEN, token, ARB_CURRENT_ALLOCATION_TX_ALLOW, allocation);
}

static struct arbiter_result stopped(struct arbiter_token token, uint32_t count)
{
    return fire(ARB_PRODUCER_STOPPED, token, ARB_NO_SUBMIT_KNOWN_ACCEPTED_COUNT, count);
}

static struct arbiter_result drained(struct arbiter_token token, uint32_t count)
{
    struct arbiter_event e = {ARB_LOCAL_DRAINED, token, ARB_MATCHED_LOCAL_DRAIN, count, a.allocation};
    return arbiter_step(&a, &e);
}

static struct arbiter_result closed(struct arbiter_token token, uint32_t count)
{
    return fire(ARB_WRITER_CLOSED, token, ARB_ACTUAL_WRITER_CLOSE, count);
}

static struct arbiter_result lower_freed(struct arbiter_token token, uint32_t allocation)
{
    return fire(ARB_LOWER_FREED, token, ARB_MATCHED_REMOVE_AND_TX_DENY, allocation);
}

static void test_cold(void)
{
    arbiter_init(&a, epochs, 1);
    assert(a.phase == ARB_OEM_ONLY);
    assert(intent(ARB_NATIVE_OPEN, 0).actions == ARB_PASS_STOCK);
    assert(intent(ARB_NATIVE_CLOSE, 0).actions == ARB_PASS_STOCK);
    assert(!(intent(ARB_AA_WANT, 1).actions & ARB_REQUEST_OPEN));
    fire(ARB_ARM, ambient(), ARB_ARM_PROOF & ~ARB_LIVE_PROXIES_AND_ACK_ROUTE, 0);
    assert(a.phase == ARB_OEM_ONLY);
    struct arbiter_token native = ambient();
    native.owner = ARB_NATIVE;
    assert(actual(native, 0).actions == ARB_ROUTE_NATIVE_ACK);
    arbiter_init(&a, epochs, 0);
    assert(a.phase == ARB_UNKNOWN);
    fire(ARB_ARM, ambient(), ARB_ARM_PROOF, 0);
    assert(a.phase == ARB_UNKNOWN);
    assert(intent(ARB_NATIVE_OPEN, 0).actions & ARB_HOLD_NATIVE_OPEN);
    puts("PASS cold OEM passthrough, gated arming and quarantined reattach");
}

static void test_grant_gates(void)
{
    arm();
    struct arbiter_token aa = begin_aa(1);
    assert(delivered(aa, 0).actions == 0);
    assert(a.phase == ARB_OPENING);
    struct arbiter_result r = actual(aa, 0);
    assert(r.actions == ARB_ROUTE_AA_ACK && r.status == 0 && r.ack.seq == aa.seq);
    assert(a.phase == ARB_OPENING);
    assert(actual(aa, 0).actions == ARB_IGNORE);
    assert(lower_open(aa, 40).actions == ARB_ALLOW_AA);
    assert(a.phase == ARB_ACTIVE && a.owner == ARB_AA);
    assert(delivered(aa, 0).actions == ARB_IGNORE);
    assert(actual(aa, 1).actions & ARB_QUARANTINE);
    assert(a.phase == ARB_UNKNOWN);

    arm();
    intent(ARB_NATIVE_WANT, 0);
    assert(!(intent(ARB_AA_WANT, 5).actions & ARB_REQUEST_OPEN));
    r = intent(ARB_NATIVE_OPEN, 0);
    assert(r.actions == ARB_RELEASE_NATIVE_WAIT && r.request.owner == ARB_NATIVE);
    struct arbiter_token nav = r.request;
    assert(!(intent(ARB_AA_WANT, 6).actions & ARB_REQUEST_OPEN));
    assert(actual(nav, 0).actions == ARB_ROUTE_NATIVE_ACK);
    assert(lower_open(nav, 200).actions == 0);
    assert(a.phase == ARB_OPENING);
    assert(delivered(nav, 0).actions == 0 && a.phase == ARB_ACTIVE);
    puts("PASS grant requires real ACK, receipt, current lower proof and Native priority");
}

static void test_cancel_open_orders(void)
{
    for (unsigned order = 0; order < 2; ++order) {
        arm();
        struct arbiter_token aa = begin_aa(1);
        if (order)
            assert(lower_open(aa, 10).actions == 0);
        struct arbiter_result r = intent(ARB_NATIVE_OPEN, 0);
        assert(r.actions & ARB_HOLD_NATIVE_OPEN);
        assert(r.actions & ARB_CANCEL_FOCUS);
        assert(!(r.actions & (ARB_REQUEST_CLOSE | ARB_ALLOW_AA)));
        assert(a.phase == ARB_OPENING && a.pending.seq == aa.seq);
        assert(actual(aa, 0).actions == ARB_ROUTE_AA_ACK);
        r = delivered(aa, 0);
        if (!order) {
            assert(a.phase == ARB_OPENING && r.actions == 0);
            r = lower_open(aa, 10);
        }
        assert(r.actions & ARB_QUIESCE);
        assert(!(r.actions & (ARB_REQUEST_CLOSE | ARB_ALLOW_AA)));
        assert(a.phase == ARB_QUIESCING);
        fire(ARB_WRITER_ABSENT, aa, ARB_CONFIRMED_NO_WRITER, 0);
        assert(stopped(aa, 0).actions == ARB_DRAIN);
        r = drained(aa, 0);
        assert(r.actions == ARB_REQUEST_CLOSE && r.request.seq != aa.seq);
        struct arbiter_token close = r.request;
        assert(close.lease == aa.lease && close.operation == ARB_CLOSE);
        assert(actual(close, 0).actions == ARB_ROUTE_AA_ACK);
        assert(delivered(close, 0).actions == 0 && a.phase == ARB_CLOSING);
        r = lower_freed(close, 10);
        assert(r.actions == ARB_RELEASE_NATIVE_WAIT && r.request.owner == ARB_NATIVE);
        assert(r.request.seq > close.seq && a.phase == ARB_OPENING);
        assert(actual(close, 0).actions == ARB_IGNORE);
    }
    puts("PASS Native arriving during AA Open waits through real Open, cleanup and lower release");
}

static void test_active_round_trip(void)
{
    arm();
    struct arbiter_token aa = begin_aa(100);
    actual(aa, 0);
    delivered(aa, 0);
    assert(lower_open(aa, 8).actions == ARB_ALLOW_AA);
    assert(intent(ARB_AA_CANCEL, 99).actions == ARB_IGNORE);
    struct arbiter_result r = intent(ARB_NATIVE_OPEN, 0);
    assert((r.actions & (ARB_REVOKE_AA | ARB_CANCEL_FOCUS | ARB_QUIESCE)) ==
           (ARB_REVOKE_AA | ARB_CANCEL_FOCUS | ARB_QUIESCE));
    assert(stopped(aa, 752).actions == ARB_DRAIN);
    assert(drained(aa, 752).actions == ARB_CLOSE_WRITER);
    r = closed(aa, 752);
    assert(r.actions == ARB_REQUEST_CLOSE);
    struct arbiter_token close_aa = r.request;
    lower_freed(close_aa, 8);
    actual(close_aa, 0);
    r = delivered(close_aa, 0);
    assert(r.actions == ARB_RELEASE_NATIVE_WAIT);
    struct arbiter_token nav = r.request;
    assert(drained(aa, 752).actions == ARB_IGNORE);
    actual(nav, 0);
    delivered(nav, 0);
    lower_open(nav, 9);
    assert(a.phase == ARB_ACTIVE && a.owner == ARB_NATIVE);
    r = closed(nav, 376);
    assert(r.actions == ARB_QUIESCE);
    assert(intent(ARB_NATIVE_CLOSE, 0).actions == ARB_HOLD_NATIVE_CLOSE);
    assert(stopped(nav, 376).actions == ARB_DRAIN);
    r = drained(nav, 376);
    assert(r.actions == ARB_REQUEST_CLOSE && r.request.owner == ARB_NATIVE);
    struct arbiter_token close_nav = r.request;
    intent(ARB_AA_WANT, 101);
    intent(ARB_NATIVE_CANCEL, 0);
    assert(lower_freed(close_nav, 9).actions == 0);
    assert(actual(close_nav, 0).actions == ARB_ROUTE_NATIVE_ACK);
    assert(a.phase == ARB_CLOSING);
    r = delivered(close_nav, 0);
    assert(r.actions == ARB_REQUEST_OPEN && r.request.owner == ARB_AA);
    assert(r.request.seq > close_nav.seq);
    puts("PASS AA to Native to AA, writer closure, byte-count drain and Native dispatch fences");
}

static void test_cancel_races_and_close_evidence(void)
{
    arm();
    assert(!(intent(ARB_AA_CANCEL, 3).actions & ARB_REQUEST_OPEN));
    assert(intent(ARB_AA_WANT, 3).actions == ARB_IGNORE);
    struct arbiter_token aa = begin_aa(4);
    intent(ARB_AA_CANCEL, 4);
    actual(aa, 0);
    delivered(aa, 0);
    assert(lower_open(aa, 22).actions & ARB_QUIESCE);
    assert(stopped(aa, 0).actions == ARB_DRAIN);
    /* Late absence evidence after a strict zero-byte drain is accepted,
     * and cannot solicit a synthetic close of an unopened writer. */
    assert(drained(aa, 0).actions == 0);
    assert(fire(ARB_WRITER_ABSENT, aa, ARB_CONFIRMED_NO_WRITER, 0).actions == ARB_REQUEST_CLOSE);

    arm();
    aa = begin_aa(1);
    actual(aa, 0);
    delivered(aa, 0);
    lower_open(aa, 2);
    intent(ARB_AA_CANCEL, 1);
    assert(fire(ARB_WRITER_ABSENT, aa, ARB_CONFIRMED_NO_WRITER, 0).actions & ARB_QUARANTINE);
    assert(a.phase == ARB_UNKNOWN);

    arm();
    aa = begin_aa(1);
    actual(aa, 0);
    delivered(aa, 0);
    lower_open(aa, 2);
    assert(fire(ARB_TIMEOUT, aa, 0, 0).actions == ARB_IGNORE);
    assert(a.phase == ARB_ACTIVE);
    puts("PASS cancel-before-start, late no-writer proof, prior grant and stale Open timer");
}

static void test_failure_timeout_and_stale(void)
{
    arm();
    struct arbiter_token aa = begin_aa(7);
    intent(ARB_AA_CANCEL, 7);
    intent(ARB_AA_WANT, 8);
    struct arbiter_token stale = aa;
    ++stale.epochs.cs;
    assert(actual(stale, 0).actions == ARB_IGNORE);
    assert(a.phase == ARB_OPENING);
    assert(actual(aa, 3).actions == ARB_ROUTE_AA_ACK);
    assert(delivered(aa, 3).actions == 0);
    assert(fire(ARB_LOWER_NOT_ALLOCATED, aa, ARB_NO_ALLOCATION_CREATED, 0).actions == 0);
    struct arbiter_result r = fire(ARB_WRITER_ABSENT, aa, ARB_CONFIRMED_NO_WRITER, 0);
    assert(r.actions == ARB_REQUEST_OPEN && a.phase == ARB_OPENING);
    assert(r.request.seq > aa.seq && r.request.owner == ARB_AA);
    aa = r.request;
    assert(fire(ARB_TIMEOUT, aa, 0, 0).actions & ARB_QUARANTINE);
    assert(a.phase == ARB_UNKNOWN);
    assert(actual(aa, 0).actions == ARB_IGNORE);
    assert(!(intent(ARB_AA_WANT, 9).actions & ARB_REQUEST_OPEN));

    arm();
    aa = begin_aa(1);
    actual(aa, 0);
    delivered(aa, 0);
    lower_open(aa, 4);
    intent(ARB_AA_CANCEL, 1);
    stopped(aa, 100);
    assert(drained(aa, 99).actions & ARB_QUARANTINE);
    assert(a.phase == ARB_UNKNOWN);

    arm();
    aa = begin_aa(1);
    struct arbiter_token impossible = aa;
    ++impossible.seq;
    assert(actual(impossible, 0).actions & ARB_QUARANTINE);
    assert(a.phase == ARB_UNKNOWN);
    arm();
    aa = begin_aa(1);
    actual(aa, 0);
    delivered(aa, 0);
    lower_open(aa, 4);
    intent(ARB_AA_CANCEL, 1);
    stopped(aa, 100);
    struct arbiter_event wrong_allocation = {ARB_LOCAL_DRAINED, aa, ARB_MATCHED_LOCAL_DRAIN, 100, 8};
    assert(arbiter_step(&a, &wrong_allocation).actions & ARB_QUARANTINE);

    arm();
    aa = begin_aa(1);
    actual(aa, 0);
    delivered(aa, 0);
    lower_open(aa, 4);
    intent(ARB_NATIVE_WANT, 0);
    assert(a.phase == ARB_QUIESCING && !a.native_open_held);
    assert(fire(ARB_QUIESCE_TIMEOUT, aa, 0, 0).actions & ARB_QUARANTINE);
    assert(a.phase == ARB_UNKNOWN);

    arm();
    aa = begin_aa(1);
    assert(actual(aa, 1).actions == ARB_ROUTE_AA_ACK);
    assert(lower_open(aa, 4).actions & ARB_QUARANTINE);
    puts("PASS stale epochs, failed Open, wrong drain count or allocation, timeout and conflicting evidence");
}

int main(void)
{
    test_cold();
    test_grant_gates();
    test_cancel_open_orders();
    test_active_round_trip();
    test_cancel_races_and_close_evidence();
    test_failure_timeout_and_stale();
    return 0;
}
