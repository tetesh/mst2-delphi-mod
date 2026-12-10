/* Host tool: create the sender's test clip from the project slate and TS mux. */
#include <stdio.h>
#include <stdlib.h>

#include "bootstrap_data.h"
#include "waiting_slate.h"
#include "r16_ts.h"

enum { FPS = 25, SECONDS = 10, PACKETS_PER_SECOND = 2000,
       PACKETS_PER_FRAME = PACKETS_PER_SECOND / FPS };

int main(void)
{
    struct r16_ts_mux mux;
    uint8_t frame[PACKETS_PER_FRAME * R16_TS_PACKET_BYTES];
    uint8_t padding[R16_TS_BLOCK_BYTES];
    if (r16_ts_init(&mux, r14_tables))
        return EXIT_FAILURE;

    for (unsigned index = 0; index < SECONDS * FPS; ++index) {
        const struct r16_slate_frame slate = r16_slate_frame_at(index);
        const uint64_t pts90 = 90000 + (90000 / FPS) * index;
        const uint64_t pcr27 = (pts90 - 28800) * 300;
        size_t used;
        if (r16_ts_packetize(&mux, slate.data, slate.bytes, pts90,
                             frame, sizeof(frame), &used))
            return EXIT_FAILURE;
        for (size_t offset = 0; offset < sizeof(frame); offset += R16_TS_BLOCK_BYTES) {
            uint64_t clock = pcr27 + (offset / R16_TS_PACKET_BYTES) * (27000000 / PACKETS_PER_SECOND);
            if (offset < used) {
                if (r16_ts_stamp_block(frame + offset, clock, 0, 0))
                    return EXIT_FAILURE;
            } else {
                size_t remaining = sizeof(frame) - offset;
                r16_ts_clock_block(padding, clock);
                size_t bytes = remaining < sizeof(padding) ? remaining : sizeof(padding);
                if (fwrite(padding, 1, bytes, stdout) != bytes)
                    return EXIT_FAILURE;
                continue;
            }
            if (fwrite(frame + offset, 1, R16_TS_BLOCK_BYTES, stdout) != R16_TS_BLOCK_BYTES)
                return EXIT_FAILURE;
        }
    }
    return fflush(stdout) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
