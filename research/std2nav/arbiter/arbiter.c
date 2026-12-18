#include "arbiter.h"

static int same_epochs(struct arbiter_epochs x, struct arbiter_epochs y)
{
    return x.boot == y.boot && x.nav == y.nav && x.cs == y.cs && x.most == y.most && x.aa == y.aa;
}

static int valid_epochs(struct arbiter_epochs x)
{
    return x.boot && x.nav && x.cs && x.most && x.aa;
}

static int same_token(struct arbiter_token x, struct arbiter_token y)
{
    return x.seq == y.seq && x.lease == y.lease && x.owner == y.owner &&
           x.operation == y.operation && same_epochs(x.epochs, y.epochs);
}

static int ambient_token(struct arbiter_token token)
{
    return !token.seq && !token.lease && token.owner == ARB_NONE && token.operation == ARB_NO_OP;
}

static struct arbiter_token stream_token(const struct arbiter *a)
{
    return (struct arbiter_token){a->epochs, a->lease, a->lease, a->owner, ARB_OPEN};
}

void arbiter_init(struct arbiter *a, struct arbiter_epochs epochs, int cold_boot_clear)
{
    *a = (struct arbiter){0};
    a->epochs = epochs;
    a->phase = cold_boot_clear ? ARB_OEM_ONLY : ARB_UNKNOWN;
}

static void revoke_aa(struct arbiter *a, struct arbiter_result *r)
{
    if (a->owner != ARB_AA)
        return;
    if (a->aa_granted) {
        a->aa_granted = 0;
        r->actions |= ARB_REVOKE_AA;
    }
    if (!a->cancel)
        r->actions |= ARB_CANCEL_FOCUS;
    if (a->aa_intent == a->aa_lease_intent)
        a->aa_wanted = 0;
    r->stream = stream_token(a);
}

static void quarantine(struct arbiter *a, struct arbiter_result *r)
{
    revoke_aa(a, r);
    a->phase = ARB_UNKNOWN;
    r->actions |= ARB_QUARANTINE;
}

static void clear_operation_facts(struct arbiter *a)
{
    a->actual_ack = a->ack_status = a->delivery = a->delivery_status = 0;
    a->lower = a->no_allocation = 0;
}

static void clear_stream_facts(struct arbiter *a)
{
    a->cancel = a->aa_granted = a->aa_ever_granted = 0;
    a->stopped = a->accepted = a->drained = 0;
    a->writer_closed = a->writer_absent = a->writer_bytes = 0;
    a->drain_requested = a->writer_close_requested = 0;
}

static void issue(struct arbiter *a, struct arbiter_result *r, enum arbiter_operation operation)
{
    ++a->issued;
    if (operation == ARB_OPEN)
        a->lease = a->issued;
    a->pending = (struct arbiter_token){a->epochs, a->issued, a->lease, a->owner, operation};
    clear_operation_facts(a);
    r->request = a->pending;
}

static void maybe_start(struct arbiter *a, struct arbiter_result *r)
{
    if (!a->native_open_held && (a->native_intent || !a->aa_wanted))
        return;
    /* Reserve space for both Open and eventual Close. Never reuse a token. */
    if (a->issued >= UINT32_MAX - 1) {
        quarantine(a, r);
        return;
    }
    a->owner = a->native_open_held ? ARB_NATIVE : ARB_AA;
    a->phase = ARB_OPENING;
    clear_stream_facts(a);
    issue(a, r, ARB_OPEN);
    if (a->owner == ARB_NATIVE) {
        a->native_open_held = 0;
        r->actions |= ARB_RELEASE_NATIVE_WAIT;
    } else {
        a->aa_lease_intent = a->aa_intent;
        r->actions |= ARB_REQUEST_OPEN;
    }
}

static void begin_quiesce(struct arbiter *a, struct arbiter_result *r)
{
    if (a->phase != ARB_ACTIVE && a->phase != ARB_OPENING)
        return;
    revoke_aa(a, r);
    a->cancel = 1;
    a->phase = ARB_QUIESCING;
    r->stream = stream_token(a);
    r->actions |= ARB_QUIESCE;
}

static void cancel_current(struct arbiter *a, struct arbiter_result *r)
{
    if (a->phase == ARB_OPENING) {
        revoke_aa(a, r);
        a->cancel = 1;
    } else if (a->phase == ARB_ACTIVE) {
        begin_quiesce(a, r);
    }
}

static void complete_operation(struct arbiter *a)
{
    unsigned slot = a->pending.operation == ARB_CLOSE;
    a->completed[slot] = (struct arbiter_terminal){a->pending, a->ack_status};
    a->pending = (struct arbiter_token){0};
}

static void release_lease(struct arbiter *a, struct arbiter_result *r)
{
    if (a->owner == ARB_AA && a->aa_intent == a->aa_lease_intent)
        a->aa_wanted = 0;
    a->allocation = a->lease = a->aa_lease_intent = a->native_close_held = 0;
    a->owner = ARB_NONE;
    a->phase = ARB_FREE;
    clear_stream_facts(a);
    maybe_start(a, r);
}

static void advance_open(struct arbiter *a, struct arbiter_result *r)
{
    if (!a->actual_ack)
        return;
    if ((a->ack_status && (a->lower || a->writer_closed)) ||
        (!a->ack_status && a->no_allocation)) {
        quarantine(a, r);
        return;
    }
    if (!a->delivery)
        return;
    if (a->ack_status) {
        if (a->no_allocation && a->writer_absent) {
            complete_operation(a);
            /* A retained OEM 6101 would still need an actual result. */
            if (a->native_close_held)
                quarantine(a, r);
            else
                release_lease(a, r);
        }
        return;
    }
    if (a->lower) {
        complete_operation(a);
        if (a->cancel) {
            begin_quiesce(a, r);
        } else {
            a->writer_absent = 0;
            a->phase = ARB_ACTIVE;
            if (a->owner == ARB_AA) {
                a->aa_granted = a->aa_ever_granted = 1;
                r->stream = stream_token(a);
                r->actions |= ARB_ALLOW_AA;
            }
        }
    }
}

static void advance_quiesce(struct arbiter *a, struct arbiter_result *r)
{
    if (!a->stopped)
        return;
    if ((a->writer_closed && a->writer_bytes != a->accepted) ||
        (a->writer_absent && a->accepted)) {
        quarantine(a, r);
        return;
    }
    if (!a->drain_requested) {
        a->drain_requested = 1;
        r->actions |= ARB_DRAIN;
        r->stream = stream_token(a);
        r->bytes = a->accepted;
    }
    if (!a->drained)
        return;
    if (!a->writer_closed && !a->writer_absent) {
        if (a->owner == ARB_AA && a->aa_ever_granted && !a->writer_close_requested) {
            a->writer_close_requested = 1;
            r->actions |= ARB_CLOSE_WRITER;
            r->stream = stream_token(a);
        }
        return;
    }
    if (a->owner == ARB_NATIVE && !a->native_close_held)
        return;
    a->phase = ARB_CLOSING;
    issue(a, r, ARB_CLOSE);
    r->actions |= ARB_REQUEST_CLOSE;
}

static void advance(struct arbiter *a, struct arbiter_result *r)
{
    switch (a->phase) {
    case ARB_FREE:
        maybe_start(a, r);
        break;
    case ARB_OPENING:
        advance_open(a, r);
        break;
    case ARB_QUIESCING:
        advance_quiesce(a, r);
        break;
    case ARB_CLOSING:
        if (a->actual_ack && a->ack_status)
            quarantine(a, r);
        else if (a->actual_ack && a->delivery && a->lower) {
            complete_operation(a);
            release_lease(a, r);
        }
        break;
    default:
        break;
    }
}

static int require(struct arbiter *a, struct arbiter_result *r, int condition)
{
    if (!condition)
        quarantine(a, r);
    return condition;
}

static int remember(struct arbiter *a, struct arbiter_result *r, uint32_t *seen,
                    uint32_t *value, uint32_t received)
{
    if (*seen) {
        if (require(a, r, *value == received))
            r->actions |= ARB_IGNORE;
        return 0;
    }
    *seen = 1;
    *value = received;
    return 1;
}

static void route_result(const struct arbiter_event *e, struct arbiter_result *r)
{
    r->actions |= e->token.owner == ARB_NATIVE ? ARB_ROUTE_NATIVE_ACK : ARB_ROUTE_AA_ACK;
    r->ack = e->token;
    r->status = e->value;
}

static void terminal(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    if (!require(a, r, e->proof == ARB_ACTUAL_CS_RESULT && e->value <= UINT8_MAX))
        return;
    if (remember(a, r, &a->actual_ack, &a->ack_status, e->value)) {
        route_result(e, r);
        if (a->delivery)
            (void)require(a, r, a->ack_status == a->delivery_status);
    }
}

static void delivery(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    int match = a->owner == ARB_NATIVE
                ? e->type == ARB_NATIVE_DISPATCHED && e->proof == ARB_ACTUAL_NAV_DISPATCH_RETURN
                : e->type == ARB_AA_RECEIPT && e->proof == ARB_ACTUAL_AA_RECEIPT;
    if (!require(a, r, match && e->value <= UINT8_MAX))
        return;
    if (remember(a, r, &a->delivery, &a->delivery_status, e->value) && a->actual_ack)
        (void)require(a, r, a->ack_status == a->delivery_status);
}

static void paired_proof(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    switch (e->type) {
    case ARB_CS_TERMINAL:
        terminal(a, e, r);
        break;
    case ARB_AA_RECEIPT:
    case ARB_NATIVE_DISPATCHED:
        delivery(a, e, r);
        break;
    case ARB_LOWER_OPEN:
        if (require(a, r, a->phase == ARB_OPENING && !a->no_allocation &&
                    e->proof == ARB_CURRENT_ALLOCATION_TX_ALLOW && e->value))
            (void)remember(a, r, &a->lower, &a->allocation, e->value);
        break;
    case ARB_LOWER_NOT_ALLOCATED:
        if (require(a, r, a->phase == ARB_OPENING && !a->lower &&
                    e->proof == ARB_NO_ALLOCATION_CREATED && !e->value)) {
            if (a->no_allocation)
                r->actions |= ARB_IGNORE;
            a->no_allocation = 1;
        }
        break;
    case ARB_LOWER_FREED:
        if (require(a, r, a->phase == ARB_CLOSING && a->allocation &&
                    e->proof == ARB_MATCHED_REMOVE_AND_TX_DENY && e->value == a->allocation)) {
            if (a->lower)
                r->actions |= ARB_IGNORE;
            a->lower = 1;
        }
        break;
    default:
        quarantine(a, r);
        break;
    }
}

static void past_operation(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    for (unsigned i = 0; i < 2; ++i) {
        const struct arbiter_terminal *past = &a->completed[i];
        if (!past->token.seq || past->token.seq != e->token.seq)
            continue;
        if (!require(a, r, same_token(past->token, e->token)))
            return;
        if (e->type == ARB_CS_TERMINAL ||
            e->type == ARB_AA_RECEIPT || e->type == ARB_NATIVE_DISPATCHED) {
            if (!require(a, r, e->value == past->status))
                return;
        }
        if (e->type == ARB_LOWER_OPEN && e->token.seq == a->lease &&
            !require(a, r, e->value == a->allocation))
            return;
    }
    r->actions |= ARB_IGNORE;
}

static void operation_event(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    if (same_token(a->pending, e->token) && a->pending.seq) {
        paired_proof(a, e, r);
    } else if (e->token.seq && e->token.seq <= a->issued && e->token.seq != a->pending.seq) {
        past_operation(a, e, r);
    } else {
        quarantine(a, r);
    }
}

static void stream_event(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    if (!a->lease || !same_token(stream_token(a), e->token)) {
        if (e->token.seq && e->token.seq <= a->issued && e->token.seq != a->lease)
            r->actions |= ARB_IGNORE;
        else
            quarantine(a, r);
        return;
    }
    if (a->phase == ARB_CLOSING) {
        /* Only the same proof already retired may repeat during Close. */
        int same = (e->type == ARB_PRODUCER_STOPPED && e->value == a->accepted) ||
                   (e->type == ARB_LOCAL_DRAINED && e->value == a->accepted &&
                    e->allocation == a->allocation) ||
                   (e->type == ARB_WRITER_CLOSED && a->writer_closed && e->value == a->writer_bytes) ||
                   (e->type == ARB_WRITER_ABSENT && a->writer_absent && !e->value);
        if (require(a, r, same))
            r->actions |= ARB_IGNORE;
        return;
    }
    switch (e->type) {
    case ARB_PRODUCER_STOPPED:
        if (require(a, r, a->phase == ARB_QUIESCING &&
                    e->proof == ARB_NO_SUBMIT_KNOWN_ACCEPTED_COUNT && e->value < UINT32_C(0x80000000)))
            (void)remember(a, r, &a->stopped, &a->accepted, e->value);
        break;
    case ARB_LOCAL_DRAINED:
        if (require(a, r, a->phase == ARB_QUIESCING && a->drain_requested &&
                    e->proof == ARB_MATCHED_LOCAL_DRAIN && e->value == a->accepted &&
                    e->allocation == a->allocation)) {
            if (a->drained)
                r->actions |= ARB_IGNORE;
            a->drained = 1;
        }
        break;
    case ARB_WRITER_CLOSED:
        if (require(a, r, !a->writer_absent && e->proof == ARB_ACTUAL_WRITER_CLOSE &&
                    e->value < UINT32_C(0x80000000) &&
                    (a->owner == ARB_NATIVE || a->aa_ever_granted)) &&
            remember(a, r, &a->writer_closed, &a->writer_bytes, e->value))
            cancel_current(a, r);
        break;
    case ARB_WRITER_ABSENT:
        if (require(a, r, !a->writer_closed && e->proof == ARB_CONFIRMED_NO_WRITER && !e->value &&
                    ((a->phase == ARB_OPENING &&
                      ((a->actual_ack && a->ack_status) || a->no_allocation ||
                       (a->owner == ARB_AA && a->cancel))) ||
                     (a->phase == ARB_QUIESCING && a->owner == ARB_AA && !a->aa_ever_granted)))) {
            if (a->writer_absent)
                r->actions |= ARB_IGNORE;
            a->writer_absent = 1;
        }
        break;
    default:
        quarantine(a, r);
        break;
    }
}

static int native_event(uint32_t type)
{
    return type == ARB_NATIVE_WANT || type == ARB_NATIVE_CANCEL ||
           type == ARB_NATIVE_OPEN || type == ARB_NATIVE_CLOSE;
}

static void set_native_intent(struct arbiter *a, struct arbiter_result *r)
{
    a->native_intent = 1;
    if (a->owner == ARB_AA)
        cancel_current(a, r);
}

static void native_intent(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    if (!require(a, r, e->proof == ARB_EXACT_NATIVE_SOURCE && ambient_token(e->token)))
        return;
    switch (e->type) {
    case ARB_NATIVE_WANT:
        set_native_intent(a, r);
        break;
    case ARB_NATIVE_CANCEL:
        a->native_intent = 0;
        break;
    case ARB_NATIVE_OPEN:
        if (a->phase != ARB_FREE)
            r->actions |= ARB_HOLD_NATIVE_OPEN;
        if (require(a, r, a->owner != ARB_NATIVE && !a->native_open_held)) {
            a->native_open_held = 1;
            set_native_intent(a, r);
        }
        break;
    case ARB_NATIVE_CLOSE:
        r->actions |= ARB_HOLD_NATIVE_CLOSE;
        if (require(a, r, a->owner == ARB_NATIVE && !a->native_close_held)) {
            a->native_close_held = 1;
            cancel_current(a, r);
        }
        break;
    default:
        break;
    }
}

static void aa_intent(struct arbiter *a, const struct arbiter_event *e, struct arbiter_result *r)
{
    if (!require(a, r, e->proof == ARB_LIVE_AA_INTENT && ambient_token(e->token) && e->value))
        return;
    if (e->type == ARB_AA_WANT) {
        if (e->value > a->aa_intent) {
            a->aa_intent = e->value;
            a->aa_wanted = 1;
        } else {
            r->actions |= ARB_IGNORE;
        }
    } else {
        int latest = e->value >= a->aa_intent;
        int lease = a->owner == ARB_AA && e->value == a->aa_lease_intent;
        if (latest) {
            a->aa_intent = e->value;
            a->aa_wanted = 0;
        }
        if (lease)
            cancel_current(a, r);
        if (!latest && !lease)
            r->actions |= ARB_IGNORE;
    }
}

struct arbiter_result arbiter_step(struct arbiter *a, const struct arbiter_event *e)
{
    struct arbiter_result r = {0};
    if (a->phase == ARB_OEM_ONLY) {
        if (native_event(e->type))
            r.actions = ARB_PASS_STOCK;
        else if (e->type == ARB_CS_TERMINAL && e->token.owner == ARB_NATIVE)
            route_result(e, &r);
        else if (e->type == ARB_ARM && e->proof == ARB_ARM_PROOF &&
                 valid_epochs(a->epochs) && same_epochs(a->epochs, e->token.epochs) &&
                 ambient_token(e->token))
            a->phase = ARB_FREE;
        else
            r.actions = ARB_IGNORE;
        return r;
    }
    if (!same_epochs(a->epochs, e->token.epochs)) {
        r.actions = ARB_IGNORE;
        return r;
    }
    if (a->phase == ARB_UNKNOWN) {
        if (e->type == ARB_NATIVE_OPEN)
            r.actions = ARB_HOLD_NATIVE_OPEN;
        else if (e->type == ARB_NATIVE_CLOSE)
            r.actions = ARB_HOLD_NATIVE_CLOSE;
        else if (e->type == ARB_CS_TERMINAL && a->owner == ARB_NATIVE &&
                 a->pending.seq && same_token(a->pending, e->token))
            terminal(a, e, &r);
        else
            r.actions = ARB_IGNORE;
        return r;
    }

    switch (e->type) {
    case ARB_ARM:
        r.actions = ARB_IGNORE;
        break;
    case ARB_NATIVE_WANT:
    case ARB_NATIVE_CANCEL:
    case ARB_NATIVE_OPEN:
    case ARB_NATIVE_CLOSE:
        native_intent(a, e, &r);
        break;
    case ARB_AA_WANT:
    case ARB_AA_CANCEL:
        aa_intent(a, e, &r);
        break;
    case ARB_CS_TERMINAL:
    case ARB_AA_RECEIPT:
    case ARB_NATIVE_DISPATCHED:
    case ARB_LOWER_OPEN:
    case ARB_LOWER_NOT_ALLOCATED:
    case ARB_LOWER_FREED:
        operation_event(a, e, &r);
        break;
    case ARB_PRODUCER_STOPPED:
    case ARB_LOCAL_DRAINED:
    case ARB_WRITER_CLOSED:
    case ARB_WRITER_ABSENT:
        stream_event(a, e, &r);
        break;
    case ARB_TIMEOUT:
        if (a->pending.seq && same_token(a->pending, e->token))
            quarantine(a, &r);
        else
            r.actions = ARB_IGNORE;
        break;
    case ARB_QUIESCE_TIMEOUT:
        if (a->phase == ARB_QUIESCING && same_token(stream_token(a), e->token))
            quarantine(a, &r);
        else
            r.actions = ARB_IGNORE;
        break;
    case ARB_OBSERVATION_LOST:
        quarantine(a, &r);
        break;
    default:
        quarantine(a, &r);
        break;
    }
    if (!(r.actions & ARB_IGNORE))
        advance(a, &r);
    return r;
}
