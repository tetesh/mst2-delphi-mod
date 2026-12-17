#include "version_request.h"
#include <string.h>

enum { LEGACY_MAJOR = 1, STOCK_MINOR = 3, TURN_CARD_MAJOR = 4, TURN_CARD_MINOR = 3 };

static int at_least(struct aa_version version, uint16_t major, uint16_t minor)
{
    return version.major > major || (version.major == major && version.minor >= minor);
}

struct aa_version aa_version_offer(int turn_card_enabled)
{
    return turn_card_enabled ? (struct aa_version){TURN_CARD_MAJOR, TURN_CARD_MINOR} :
                               (struct aa_version){LEGACY_MAJOR, AA17_VERSION_MINOR};
}

int aa_version_supports_modern_guidance(struct aa_version selected)
{
    return at_least(selected, LEGACY_MAJOR, AA17_VERSION_MINOR);
}

int aa_version_supports_turn_card(struct aa_version requested, struct aa_version selected)
{
    /* The phone gates the feature on the offer. Require the selected
     * version to clear the same floor before advertising the flag. */
    return at_least(requested, TURN_CARD_MAJOR, TURN_CARD_MINOR) &&
           at_least(selected, TURN_CARD_MAJOR, TURN_CARD_MINOR);
}

int aa_version_request(unsigned channel, unsigned char *data, size_t size,
                       struct aa_version requested)
{
    static const unsigned char stock[] = {0, 1, 0, LEGACY_MAJOR, 0, STOCK_MINOR};
    if (channel || !data || size != sizeof(stock) || memcmp(data, stock, size))
        return 0;
    data[2] = requested.major >> 8;
    data[3] = requested.major & 255;
    data[4] = requested.minor >> 8;
    data[5] = requested.minor & 255;
    return 1;
}

int aa_version_response_to_receiver(aa_version_response_handler original, void *controller,
                                    void *data, unsigned size, struct aa_version *selected)
{
    *selected = (struct aa_version){0};
    /* The pinned Controller removes the message ID. The six-byte header
     * ends with the big-endian MATCH status and may be followed by WireConfig. */
    unsigned char *response = data;
    if (!original || !response || size < 6 || response[4] || response[5])
        return -253;
    struct aa_version phone = {
        (uint16_t)((response[0] << 8) | response[1]),
        (uint16_t)((response[2] << 8) | response[3]),
    };
    /* MATCH means the peer selected a compatible version; the version may
     * differ from our offer. The stock 1.3 exchange is our baseline. */
    if (!at_least(phone, LEGACY_MAJOR, STOCK_MINOR))
        return -253;

    /* The OEM sees the existing 1.7 bridge. Its synchronous handler reads
     * the header and retains no pointer into this mutable IoBuffer slice. */
    unsigned char prefix[4];
    memcpy(prefix, response, sizeof(prefix));
    response[0] = 0;
    response[1] = LEGACY_MAJOR;
    response[2] = 0;
    response[3] = AA17_VERSION_MINOR;
    int result = original(controller, data, size);
    memcpy(response, prefix, sizeof(prefix));
    if (!result)
        *selected = phone;
    return result;
}
