#ifndef COMPANION_MEDIA_CONSUMER_GATE_H
#define COMPANION_MEDIA_CONSUMER_GATE_H
#include "companion_media.h"

/* Fixed boot-local owner records. A distinct O_EXCL transition file serializes
 * all create/reclaim/release operations without unsupported shmem locks. */
#define CONSUMER_OWNER "/consumer.owner"
#define PRODUCER_OWNER "/producer.owner"
#define CONSUMER_READY "/consumer.ready"
#define CONSUMER_FLAT_READY COMPANION_MEDIA_DEFAULT_ROOT "-consumer.ready"
#define CONSUMER_WIRE_SIZE 20u
struct companion_media_owner {
    uint32_t pid;
    uint64_t start;
};

int companion_media_owner_acquire(const char *root, const char *suffix,
                                  struct companion_media_owner *owner);
int companion_media_owner_release(const char *root, const char *suffix,
                                  const struct companion_media_owner *owner);
int companion_media_consumer_status(const char *root);
void companion_media_encode_consumer(unsigned char *wire, unsigned gate,
                                      const struct companion_media_owner *owner);
#endif
