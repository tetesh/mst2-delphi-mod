#ifndef R27_VERSION_REQUEST_H
#define R27_VERSION_REQUEST_H
#include <stddef.h>
#include <stdint.h>

#define AA17_VERSION_MINOR 7u

struct aa_version {
    uint16_t major, minor;
};

typedef int (*aa_version_response_handler)(void *, void *, unsigned);
struct aa_version aa_version_offer(int turn_card_enabled);
int aa_version_supports_modern_guidance(struct aa_version selected);
int aa_version_supports_turn_card(struct aa_version requested, struct aa_version selected);
int aa_version_request(unsigned channel, unsigned char *data, size_t size,
                       struct aa_version requested);
int aa_version_response_to_receiver(aa_version_response_handler original, void *controller,
                                    void *data, unsigned size, struct aa_version *selected);

#endif
