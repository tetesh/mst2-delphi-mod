#include "callback.h"

#define DISCONNECTING (UINT32_C(1) << 31)

int aa_secondary_open(struct aa_secondary_callback *callback, uint32_t generation,
                      uint32_t session, aa_secondary_deliver deliver, void *context)
{
    if (!generation || !deliver)
        return 0;
    *callback = (struct aa_secondary_callback) {
        .generation = generation, .session = session, .deliver = deliver, .context = context,
    };
    return 1;
}

int aa_secondary_frame(struct aa_secondary_callback *callback, uint32_t generation,
                       uint32_t session, uint64_t timestamp, const uint8_t *bytes, size_t size)
{
    if (generation != callback->generation || session != callback->session ||
        !bytes || !size || size > AA_SECONDARY_MAX_BYTES)
        return 0;

    uint32_t state = __atomic_load_n(&callback->state, __ATOMIC_RELAXED);
    do {
        if (state >= DISCONNECTING - 1)
            return 0;
    } while (!__atomic_compare_exchange_n(&callback->state, &state, state + 1, 1,
                                          __ATOMIC_ACQUIRE, __ATOMIC_RELAXED));

    int accepted = callback->deliver(callback->context, timestamp, bytes, size);
    __atomic_fetch_sub(&callback->state, 1, __ATOMIC_RELEASE);
    return accepted;
}

void aa_secondary_disconnect(struct aa_secondary_callback *callback)
{
    __atomic_fetch_or(&callback->state, DISCONNECTING, __ATOMIC_ACQ_REL);
}

int aa_secondary_closed(const struct aa_secondary_callback *callback)
{
    return __atomic_load_n(&callback->state, __ATOMIC_ACQUIRE) == DISCONNECTING;
}
