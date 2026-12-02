#ifndef AA_LIVE_SOURCE_H
#define AA_LIVE_SOURCE_H

#include "events.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 0 after starting the worker once. Paths are copied before return.
 * Worker-side creation and spawn results are reported in status_path. */
int aa_live_init(const char *codec_path, const char *tables_path, const char *status_path);
int aa_live_permanent_enabled(void);
int aa_live_accepting(void);

/* Copies borrowed CONFIG and FRAME bytes before returning. */
/* Permanent runtime uses a monotonically increasing nonzero token carried as
 * opaque context by the probe's own VideoCallback object. */
void aa_live_notify(void *owner, enum secondary_event event, int session, uint64_t source_stamp,
                    const uint8_t *bytes, unsigned size);

#ifdef __cplusplus
}
#endif

#endif
