#ifndef READY_CAPTURE_ARTIFACTS_H
#define READY_CAPTURE_ARTIFACTS_H

#include <stdint.h>

enum { READY_CAPTURE_ARTIFACTS = 6 };

/* Paths are session, phase, then STL1 worker/producer/owner/heap. A dash
 * records an unavailable input. All paths are opened read only. */
void capture_artifacts_begin(char *const paths[READY_CAPTURE_ARTIFACTS]);
void capture_artifacts_finish(void);
int capture_artifacts_emit(const char *capture_id, uint64_t begin, uint64_t end);

#endif
