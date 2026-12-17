#ifndef CP111_STOCK_HOOKS_H
#define CP111_STOCK_HOOKS_H

#include "aid10_offer.h"
#include "cp111_trace.h"

#define CP111_EXPORT __attribute__((visibility("default")))

CP111_EXPORT cp_ref AirPlayCopyServerInfo(void *, cp_ref, void *, void *);
CP111_EXPORT int AirPlayReceiverSessionSetup(void *, cp_ref, cp_ref *);
CP111_EXPORT void AirPlayReceiverSessionTearDown(void *, cp_ref, int, unsigned char *);
CP111_EXPORT int AirPlayReceiverSessionSetSecurityInfo(void *, const uint8_t *, const uint8_t *);
CP111_EXPORT int cp111_first_fault(struct cp111_stage_record *);

#if defined(CP111_MODULE_TEST)
#include "live_receiver.h"
int cp111_test_start(const struct cp_cf *, const struct cp111_backend *,
                     cp_ref (*info)(void *, cp_ref, void *, void *),
                     int (*setup)(void *, cp_ref, cp_ref *),
                     void (*teardown)(void *, cp_ref, int, unsigned char *),
                     int (*security)(void *, const uint8_t *, const uint8_t *),
                     const char *ring_path, const char *fault_dir, uint64_t boot);
#endif
#endif
