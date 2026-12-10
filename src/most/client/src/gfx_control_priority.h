#ifndef GFX_CONTROL_PRIORITY_H
#define GFX_CONTROL_PRIORITY_H

struct gfx_control_priority {
    int policy;
    int before;
    int after;
    int error;
};

struct gfx_control_priority gfx_control_raise_priority(int target);

#endif
