#ifndef CARPLAY_AID10_OFFER_H
#define CARPLAY_AID10_OFFER_H

#include <stdint.h>

typedef void *cp_ref;

/* CoreFoundation operations supplied by the host or CFLite. Collection writes
 * retain their values. Integer writes report an OSStatus. */
struct cp_cf {
    cp_ref (*string)(cp_ref, const char *, uint32_t);
    cp_ref (*dictionary)(cp_ref, long, const void *, const void *);
    cp_ref (*array)(cp_ref, long, const void *);
    cp_ref (*array_copy)(cp_ref, long, cp_ref);
    cp_ref (*copy)(cp_ref, cp_ref, long);
    cp_ref (*get)(cp_ref, cp_ref);
    void (*set)(cp_ref, cp_ref, cp_ref);
    int (*set_i64)(cp_ref, cp_ref, int64_t);
    int64_t (*get_i64)(cp_ref, cp_ref, int *);
    long (*count)(cp_ref);
    cp_ref (*at)(cp_ref, long);
    void (*append)(cp_ref, cp_ref);
    unsigned long (*type)(cp_ref);
    unsigned long (*array_type)(void);
    unsigned long (*dict_type)(void);
    unsigned long (*string_type)(void);
    int (*equal)(cp_ref, cp_ref);
    void (*release)(cp_ref);
    const void *dict_keys, *dict_values, *array_values;
    cp_ref boolean_true;
};

struct cp_aid10_display;
struct cp_aid10_receiver {
    void *context;
    int (*available)(void *, void *session);
    int (*open)(void *, void *session, uint64_t connection_id);
    void (*close)(void *, void *session, uint64_t connection_id);
    void (*configure)(void *, const struct cp_aid10_display *);
};

/* Callers serialize all changes to one negotiation. The provider owns the
 * key epoch, retired-ID history and the listener behind the published port. */
struct cp_aid10 {
    const struct cp_cf *cf;
    struct cp_aid10_receiver receiver;
    void *session;
    uint64_t connection_id;
    uint16_t port;
};

#ifndef CP_AID10_DISPLAY_PATH
#define CP_AID10_DISPLAY_PATH "/persistence/mst2-delphi-mod/carplay-display.conf"
#endif

enum cp_aid10_scene { CP_AID10_APP_UI, CP_AID10_MAP_ONLY, CP_AID10_MAP_ONLY_LEGACY };
struct cp_aid10_display {
    int safe_x;
    enum cp_aid10_scene scene;
    int safe_y, safe_width, safe_height;
    int maneuver_layout, show_speed_limit;
    char settings_reason[128];
};

extern const char cp_aid10_scene_url[];
const char *cp_aid10_scene_for(enum cp_aid10_scene);
const char *cp_aid10_scene_name(enum cp_aid10_scene);
int cp_aid10_display_url(const struct cp_aid10_display *, char *, unsigned);
int cp_aid10_display_read(struct cp_aid10_display *);
cp_ref cp_aid10_command(const struct cp_cf *, const char *type, const char *url);
int cp_aid10_full_teardown(const struct cp_cf *, cp_ref request);
void cp_aid10_reset(struct cp_aid10 *);
int cp_bind_cf(struct cp_cf *, void *support);
/* Return 1 when an OEM object was extended, 0 when left intact. */
int cp_aid10_offer(struct cp_aid10 *, void *session, cp_ref info);
int cp_aid10_setup(struct cp_aid10 *, void *session, cp_ref request, cp_ref response);
void cp_aid10_teardown(struct cp_aid10 *, void *session, cp_ref request);

#endif
