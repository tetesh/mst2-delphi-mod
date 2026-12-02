#ifndef AA_PROBE_PAIR_REGISTER_H
#define AA_PROBE_PAIR_REGISTER_H

typedef unsigned (*pair_register_fn)(void *, void *);
typedef void (*pair_destroy_fn)(void *);
enum pair_status { PAIR_NONE, PAIR_VIDEO_ONLY, PAIR_BOTH };

/* Ownership transfers to the receiver at each successful registration. */
static inline enum pair_status register_pair(
    void *receiver, void *video, void *input,
    pair_register_fn register_video, pair_register_fn register_input,
    pair_destroy_fn destroy_video, pair_destroy_fn destroy_input)
{
    if (register_video(receiver, video) != 1) {
        destroy_input(input);
        destroy_video(video);
        return PAIR_NONE;
    }
    if (register_input(receiver, input) != 1) {
        destroy_input(input);
        return PAIR_VIDEO_ONLY;
    }
    return PAIR_BOTH;
}

#endif
