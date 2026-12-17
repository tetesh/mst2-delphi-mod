#ifndef AA_CARPLAY_SELECTION_H
#define AA_CARPLAY_SELECTION_H

#include <stdint.h>

enum { CPS_NONE, CPS_AA, CPS_CARPLAY };

struct cp_selection_source {
    uint64_t video_start;
    uint32_t generation, source, video_pid, video_generation;
};

static inline int cp_selection_same(const struct cp_selection_source *a,
                                    const struct cp_selection_source *b)
{
    return a->generation == b->generation && a->source == b->source &&
           a->video_pid == b->video_pid && a->video_start == b->video_start &&
           a->video_generation == b->video_generation;
}

int cp_selection_start(uint64_t boot, uint32_t pid, uint64_t start, uint32_t now);
void cp_selection_submit(const struct cp_selection_source *selected, uint32_t now, int changed);
void cp_selection_stop(void);

#endif
