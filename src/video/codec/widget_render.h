#ifndef AID_WIDGET_RENDER_H
#define AID_WIDGET_RENDER_H

#include "widget_data.h"

struct aid_widget_tint {
    int8_t red;
    int8_t green;
    int8_t blue;
};

/* A zero tint is the default slate/violet background. Keep the calculated
 * tint alongside the artwork identity to avoid resampling unchanged art. */
struct aid_widget_tint aid_widget_cover_tint(const struct aid_widget_media *media);

/* Render on the background worker and publish complete panel buffers. Each
 * function updates only its side and accepts NULL for unavailable data. */
void aid_widget_render_route(struct aid_widget_panels *panels,
                             const struct aid_widget_route *route,
                             struct aid_widget_tint tint);
void aid_widget_render_media(struct aid_widget_panels *panels,
                             const struct aid_widget_media *media,
                             struct aid_widget_tint tint);
void aid_widget_render(struct aid_widget_panels *panels,
                       const struct aid_widget_route *route,
                       const struct aid_widget_media *media);

#endif
