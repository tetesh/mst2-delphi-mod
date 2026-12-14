#ifndef AID_WIDGET_MEDIA_H
#define AID_WIDGET_MEDIA_H

#include "widget_data.h"

struct aid_widget_media_stamp {
    uint32_t epoch, generation, occurrence, crc, bytes, format;
};

struct aid_widget_media_reader {
    char root[152];
    uint32_t epoch, sequence, minimum_epoch;
    uint32_t owner_pid;
    uint64_t owner_start, owner_checked_ns;
    struct aid_widget_media_stamp art;
    uint8_t cover[AID_WIDGET_COVER * AID_WIDGET_COVER * 3];
    int flat, cover_valid, block_seen, applied;
};

/* The widget worker owns the reader and output structure. NULL selects the
 * production boot-local path. An absolute alternate root is for fixtures.
 * Initialize before starting codec work; output starts zeroed. */
int aid_widget_media_init(struct aid_widget_media_reader *reader, const char *root);
int aid_widget_media_poll(struct aid_widget_media_reader *reader,
                          struct aid_widget_media *output);
/* Call on a phone-session change to exclude already seen metadata. */
void aid_widget_media_reset(struct aid_widget_media_reader *reader);
void aid_widget_media_close(struct aid_widget_media_reader *reader);

#endif
