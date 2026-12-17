#ifndef CP111_LIVE_RECEIVER_H
#define CP111_LIVE_RECEIVER_H
#include "aid10_offer.h"
#include "cp111_trace.h"
#include <sys/socket.h>

struct cp111_cipher;
struct cp111_backend {
    void *airplay, *support;
    int (*listen)(int, int, int, int, int *, int, int *);
    int (*send_command)(void *, cp_ref, void *, void *);
    int (*peer)(void *, struct sockaddr_storage *);
#if defined(CP111_MODULE_TEST)
    int (*test_accept)(int, struct sockaddr *, socklen_t *);
    int (*test_cipher)(struct cp111_cipher *, const uint8_t *, uint64_t);
#endif
};

int cp111_live_init(const struct cp111_backend *, const struct cp_cf *,
                    const char *ring_path, const char *fault_dir, uint64_t boot);
const struct cp_aid10_receiver *cp111_live_receiver(void);
/* 0 if unchanged or rejected, 1 for a new session, 2 for a new key in the same session. */
int cp111_live_security(void *session, const uint8_t *authorized_key);
void cp111_live_forget(void *session);
int cp111_live_finished(void);
int cp111_live_fault(enum cp111_phase phase, int reason);
int cp111_live_first_fault(struct cp111_stage_record *out);
#endif
