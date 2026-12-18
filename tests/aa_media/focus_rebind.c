#include "r14_source_core.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static struct r14_source_core source;
static unsigned projected, native;
static uint32_t now_ms = 1u;
static struct r14_focus_page *switch_page;

static int focus(int mode)
{
    if (mode == R14_PROJECTED) {
        ++projected;
        if (switch_page) {
            r14_source_core_controller(&source, switch_page, 21u, now_ms);
            switch_page = NULL;
        }
    } else {
        assert(mode == R14_NATIVE);
        ++native;
    }
    return 1;
}

static void setup(struct r14_focus_page *page, uint32_t pid, uint64_t birth)
{
#if R14_FOCUS_VERSION == 2
    r14_focus_init(page, source.boot, pid, birth);
#else
    (void)birth;
    r14_focus_init(page, source.boot, pid);
#endif
}

static void command(struct r14_focus_page *page, uint32_t pid, uint32_t gen,
                    uint32_t epoch, uint32_t operation)
{
    const struct r14_focus_request req = {source.pid, gen, epoch, now_ms, operation};
    r14_focus_write(page, &req);
    r14_source_core_controller(&source, page, pid, now_ms);
}

int main(void)
{
    source.boot = 0x12345678ull;
    source.pid = 9u;
    size_t size = aa_ring_size(4u, 64u);
    source.ring = aligned_alloc(64u, size);
    assert(source.ring && aa_ring_init(source.ring, size, source.boot, source.pid, 4u, 64u, now_ms) == AA_RING_OK);
    struct r14_focus_page *old = calloc(1u, sizeof(*old));
    struct r14_focus_page *new = calloc(1u, sizeof(*new));
    struct r14_focus_page *aba = calloc(1u, sizeof(*aba));
    assert(old && new && aba);
    setup(old, 20u, 700u);
    setup(new, 21u, 800u);
    setup(aba, 21u, 900u);
    command(old, 20u, 1u, 9u, R14_FOCUS);
    r14_source_core_tick(&source, ++now_ms);
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    assert(!source.generation && !projected && "late display requires a phone binding");
    r14_source_core_setup(&source, 100u, now_ms);
    const uint32_t first_setup = now_ms;
    uint32_t binding, begin;
    assert(!aa_ring_connection_witness_read(source.ring, &binding, &begin));
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 1u);
    assert(aa_ring_connection_witness_read(source.ring, &binding, &begin));
    assert(binding == 100u && begin == first_setup);
    command(old, 20u, 1u, 9u, R14_FOCUS);
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    assert(projected == 1u && source.projection_generation == 1u);
    assert(r14_source_core_event(&source, 100u, SECONDARY_BEGIN, 10, 0, 0, NULL, 0));
    assert(r14_source_core_ack_owner(&source, 100u, 1u, 10));

    command(new, 21u, 1u, 9u, R14_FOCUS); /* same command epoch, previous video generation */
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 0u && "replacement must retire predecessor immediately");
    free(old);
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    assert(native == 1u);
    assert(!r14_source_core_ack_owner(&source, 100u, 1u, 10));
    assert(!r14_source_core_event(&source, 100u, SECONDARY_FRAME, 10, 1, 2,
                                  (const uint8_t *)"x", 1));
    r14_source_core_tick(&source, ++now_ms);
    assert(!source.generation && "active phone session still owes STOP");
    struct aa_ring_record record;
    while (aa_ring_peek(source.ring, &record) == AA_RING_OK)
        assert(aa_ring_consume(source.ring, &record) == AA_RING_OK);
    r14_source_core_event(&source, 100u, SECONDARY_STOP, 10, 0, 0, NULL, 0);
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 2u && source.setup_binding == 100u);
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    assert(projected == 1u && "previous generation must not authorize replacement");
    command(new, 21u, 2u, 9u, R14_FOCUS_STOP); /* hidden */
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    assert(projected == 1u);

    command(new, 21u, 2u, 9u, R14_FOCUS);
    switch_page = aba; /* same PID / different birth while callback is active */
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    free(new);
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 0u);
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 3u && native == 2u);
    command(aba, 21u, 3u, 9u, R14_FOCUS);
    r14_source_core_dispatch(&source, 100u, now_ms, focus);
    assert(projected == 3u && source.projection_generation == 3u);
    free(aba); /* No source callback or tick retains a mapping address. */
    r14_source_core_controller(&source, NULL, 0u, 0u);
    r14_source_core_lost(&source, 100u);
    r14_source_core_tick(&source, ++now_ms);
    assert(!source.generation && !source.setup_binding);
    assert(!aa_ring_connection_witness_read(source.ring, &binding, &begin));
    r14_source_core_setup(&source, 101u, now_ms);
    const uint32_t second_setup = now_ms;
    assert(!aa_ring_connection_witness_read(source.ring, &binding, &begin));
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 4u && source.setup_binding == 101u);
    assert(aa_ring_connection_witness_read(source.ring, &binding, &begin));
    assert(binding == 101u && begin == second_setup);

    /* A repeated CONFIG cannot move the lower bound forward. A stale
     * close for token 100 cannot retire the new witness for token 101. */
    r14_source_core_setup(&source, 101u, ++now_ms);
    r14_source_core_lost(&source, 100u);
    r14_source_core_tick(&source, ++now_ms);
    assert(aa_ring_connection_witness_read(source.ring, &binding, &begin));
    assert(binding == 101u && begin == second_setup);

    /* Model a Setup callback delayed across the close of its own token. */
    r14_source_core_lost(&source, 101u);
    struct aa_ring_snapshot closed;
    assert(aa_ring_snapshot(source.ring, &closed) == AA_RING_OK && closed.state == AA_RING_REVOKED);
    r14_source_core_setup(&source, 101u, ++now_ms);
    r14_source_core_tick(&source, ++now_ms);
    assert(!aa_ring_connection_witness_read(source.ring, &binding, &begin));
    r14_source_core_tick(&source, ++now_ms);
    assert(source.generation == 5u && !aa_ring_connection_witness_read(source.ring, &binding, &begin));

    r14_source_core_disable(&source);
    r14_source_core_tick(&source, ++now_ms);
    assert(!source.generation);
    free(source.ring);
    puts("FOCUS_REBIND_PASS");
}
