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

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (strcmp(argv[1], "continuity") == 0)
        continuity();
    else if (strcmp(argv[1], "wire") == 0)
        wire();
    else
        return 2;
    printf("PASS ANV3 native %s\n", argv[1]);
    return 0;
}
