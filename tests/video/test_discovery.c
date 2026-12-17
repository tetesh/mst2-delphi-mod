/* Host fixture for the secondary offer and serialized discovery response. */
#include <assert.h>
#include <string.h>

#include "discovery.h"
#include "layout_profile.h"

#define UI_TURN_CARD_BYTES_0 0
#define UI_TURN_CARD_0
#define UI_TURN_CARD_BYTES_1 2
#define UI_TURN_CARD_1 0x28, 5,

#if AID10_WIDGETS
enum { RESOLUTION = 1, MARGIN_X = 96, MARGIN_Y = 182, DPI = 130, CONFIG_LEN = 12 };
#define CONFIG_BYTES 0x08, 1, 0x10, 2, 0x18, 96, 0x20, 0xb6, 1, 0x28, 0x82, 1
#define UI_BYTES(card) \
    0x5a, 26 + UI_TURN_CARD_BYTES_##card, 0x0a, 8, 0x08, 91, 0x10, 91, 0x18, 48, 0x20, 48, \
    0x12, 6, 0x18, 0xde, 1, 0x20, 0xde, 1, \
    0x1a, 6, 0x18, 0xde, 1, 0x20, 0xde, 1, UI_TURN_CARD_##card 0x30, 3
#elif AID10_INPUT_480P
enum { RESOLUTION = 1, MARGIN_X = 0, MARGIN_Y = 182, DPI = 130 };
#ifdef TEST_EXPLICIT_ZERO_MARGIN
#define WIDTH_MARGIN_BYTES 0x18, 0,
enum { CONFIG_LEN = 12 };
#else
#define WIDTH_MARGIN_BYTES
enum { CONFIG_LEN = 10 };
#endif
#define CONFIG_BYTES 0x08, 1, 0x10, 2, WIDTH_MARGIN_BYTES 0x20, 0xb6, 1, 0x28, 0x82, 1
#define UI_BYTES(card) \
    0x5a, 22 + UI_TURN_CARD_BYTES_##card, 0x0a, 4, 0x08, 91, 0x10, 91, \
    0x12, 6, 0x18, 0x8e, 2, 0x20, 0x8e, 2, \
    0x1a, 6, 0x18, 0x8e, 2, 0x20, 0x8e, 2, UI_TURN_CARD_##card 0x30, 3
#elif AID_VIDEO_800X480
enum { RESOLUTION = 1, MARGIN_X = 0, MARGIN_Y = 0, DPI = 134, CONFIG_LEN = 7 };
#define CONFIG_BYTES 0x08, 1, 0x10, 2, 0x28, 0x86, 1
#define UI_BYTES(card) \
    0x5a, 22 + UI_TURN_CARD_BYTES_##card, 0x0a, 0, \
    0x12, 8, 0x08, 52, 0x10, 82, 0x18, 127, 0x20, 127, \
    0x1a, 8, 0x08, 52, 0x10, 82, 0x18, 127, 0x20, 127, UI_TURN_CARD_##card 0x30, 3
#else
enum { RESOLUTION = 2, MARGIN_X = 272, MARGIN_Y = 422, DPI = 134, CONFIG_LEN = 13 };
#define CONFIG_BYTES 0x08, 2, 0x10, 2, 0x18, 0x90, 2, 0x20, 0xa6, 3, 0x28, 0x86, 1
#define UI_BYTES(card) \
    0x5a, 30 + UI_TURN_CARD_BYTES_##card, 0x0a, 12, 0x08, 0xd3, 1, 0x10, 0xd3, 1, 0x18, 0x88, 1, 0x20, 0x88, 1, \
    0x12, 6, 0x18, 0xf6, 2, 0x20, 0xf6, 2, \
    0x1a, 6, 0x18, 0xf6, 2, 0x20, 0xf6, 2, UI_TURN_CARD_##card 0x30, 3
#endif

#define RESPONSE_PREFIX \
    0, 6, \
    0x0a, 19, 0x08, 1, 0x1a, 15, 0x08, 3, 0x22, 11, \
    0x08, 1, 0x10, 2, 0x18, 0, 0x20, 0, 0x28, 0x86, 1
#define SECONDARY_VIDEO(service_len, desc_len, config_len) \
    0x0a, service_len, 0x08, 2, 0x1a, desc_len, 0x08, 3, 0x22, config_len, CONFIG_BYTES
#define VIDEO_DISPLAY 0x30, 1, 0x38, 1
#define MAIN_INPUT 0x0a, 4, 0x08, 3, 0x22, 0
#define SECONDARY_INPUT 0x0a, 4, 0x08, 4, 0x22, 0
#define ANNOTATED_INPUT 0x0a, 6, 0x08, 4, 0x22, 2, 0x28, 1

enum {
    UI_LEN = sizeof((const uint8_t[]){UI_BYTES(1)}),
    LEGACY_UI_LEN = sizeof((const uint8_t[]){UI_BYTES(0)}),
};
static const uint8_t ids[] = {1, 2, 3, 4};

static void check_offer(void *video, int resolution, int fps, int margin_width,
                        int margin_height, int dpi, int depth, int timeout)
{
    assert(video == NULL && resolution == RESOLUTION && fps == 2);
    assert(margin_width == MARGIN_X && margin_height == MARGIN_Y && dpi == DPI);
    assert(depth == 3 && timeout == 10000);
}

static void check_discovery(void)
{
    static const uint8_t request[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(CONFIG_LEN + 8, CONFIG_LEN + 4, CONFIG_LEN),
        MAIN_INPUT, SECONDARY_INPUT
    };
    static const uint8_t legacy[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(CONFIG_LEN + 12, CONFIG_LEN + 8, CONFIG_LEN),
        VIDEO_DISPLAY, MAIN_INPUT, ANNOTATED_INPUT
    };
    static const uint8_t annotated[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(CONFIG_LEN + UI_LEN + 12, CONFIG_LEN + UI_LEN + 8, CONFIG_LEN + UI_LEN),
        UI_BYTES(1), VIDEO_DISPLAY, MAIN_INPUT, ANNOTATED_INPUT
    };
    static const uint8_t annotated_legacy[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(CONFIG_LEN + LEGACY_UI_LEN + 12, CONFIG_LEN + LEGACY_UI_LEN + 8,
                        CONFIG_LEN + LEGACY_UI_LEN),
        UI_BYTES(0), VIDEO_DISPLAY, MAIN_INPUT, ANNOTATED_INPUT
    };
    uint8_t output[sizeof(request) + AA_CLUSTER_UI_GROWTH];
    bool applied;
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    size_t size = aa_cluster_discovery(request, sizeof(request), output, sizeof(output), ids);
    assert(size == sizeof(legacy) && !memcmp(output, legacy, size));
    struct aa_cluster_ui_receipt receipt = aa_cluster_ui_observe(output, size, ids[1], &defaults);
    assert(receipt.config_length == CONFIG_LEN && !strcmp(receipt.status, "legacy_no_field11"));

    size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output), ids, &defaults, true, &applied);
    assert(applied && size == sizeof(annotated) && !memcmp(output, annotated, size));
    receipt = aa_cluster_ui_observe(output, size, ids[1], &defaults);
    assert(receipt.turn_card && receipt.config_length == CONFIG_LEN + UI_LEN && !strcmp(receipt.status, "field11_present"));

    size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output), ids, &defaults, false, &applied);
    assert(applied && size == sizeof(annotated_legacy) && !memcmp(output, annotated_legacy, size));
    receipt = aa_cluster_ui_observe(output, size, ids[1], &defaults);
    assert(!receipt.turn_card && receipt.config_length == CONFIG_LEN + LEGACY_UI_LEN && !strcmp(receipt.status, "field11_present"));

    size = aa_cluster_discovery_ui(annotated, sizeof(annotated), output, sizeof(output), ids, &defaults, true, &applied);
    assert(!applied && size == sizeof(annotated) && !memcmp(output, annotated, size));
}

/* Preserve an opaque configuration field while all three edited length
 * prefixes grow from one byte to two. */
static void check_wide_prefixes(void)
{
#define ZERO_8 0, 0, 0, 0, 0, 0, 0, 0
#define ZERO_32 ZERO_8, ZERO_8, ZERO_8, ZERO_8
#define PADDING 0x7a, 104, ZERO_32, ZERO_32, ZERO_32, ZERO_8
#define LEN_2(n) ((n) & 127) | 128, 1
    enum { PADDED = CONFIG_LEN + 106, ANNOTATED = PADDED + UI_LEN };
    static const uint8_t request[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(PADDED + 8, PADDED + 4, PADDED), PADDING,
        MAIN_INPUT, SECONDARY_INPUT
    };
    static const uint8_t annotated[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(LEN_2(ANNOTATED + 14), LEN_2(ANNOTATED + 9), LEN_2(ANNOTATED)),
        PADDING, UI_BYTES(1), VIDEO_DISPLAY, MAIN_INPUT, ANNOTATED_INPUT
    };
#undef LEN_2
#undef PADDING
#undef ZERO_32
#undef ZERO_8
    uint8_t output[sizeof(request) + AA_CLUSTER_UI_GROWTH];
    bool applied;
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    size_t size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output),
                                          ids, &defaults, true, &applied);
    assert(applied && size == sizeof(annotated) && !memcmp(output, annotated, size));
    struct aa_cluster_ui_receipt receipt = aa_cluster_ui_observe(output, size, ids[1], &defaults);
    assert(receipt.config_length == ANNOTATED && !strcmp(receipt.status, "field11_present"));
}

static void check_runtime_layout(void)
{
    uint8_t request[] = {
        RESPONSE_PREFIX,
        SECONDARY_VIDEO(CONFIG_LEN + 8, CONFIG_LEN + 4, CONFIG_LEN),
        MAIN_INPUT, SECONDARY_INPUT
    };
    enum { MAIN_BYTES = sizeof((const uint8_t[]){RESPONSE_PREFIX}) };
    const unsigned dpi_byte = MAIN_BYTES + 10 + CONFIG_LEN - 2;
    struct aa_cluster_layout settings = {320, 128, 127, 1, 0};
    uint8_t output[sizeof(request) + AA_CLUSTER_UI_GROWTH];
    bool applied;
    size_t size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output), ids,
                                          &settings, true, &applied);
    assert(size && !applied); /* The serializer must supply the enrolled DPI. */
    request[dpi_byte] = 0xc0;
    request[dpi_byte + 1] = 2;
    size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output), ids,
                                   &settings, true, &applied);
    assert(size && applied && !memcmp(request, output, MAIN_BYTES));
    struct aa_cluster_ui_receipt receipt = aa_cluster_ui_observe(output, size, ids[1], &settings);
    static const uint8_t expected[] = {
        0x12, 7, 0x08, 1, 0x18, 0x80, 1, 0x20, 127,
        0x1a, 7, 0x08, 1, 0x18, 0x80, 1, 0x20, 127, 0x28, 5, 0x30, 3,
    };
    assert(receipt.turn_card && receipt.config_length > sizeof(expected));
    assert(!memcmp(receipt.config + receipt.config_length - sizeof(expected), expected, sizeof(expected)));
    assert(receipt.config[CONFIG_LEN - 2] == 0xc0 && receipt.config[CONFIG_LEN - 1] == 2);

    settings.right = R22_LAYOUT_CONTENT_WIDTH - settings.left - 1;
    settings.bottom = R22_LAYOUT_CONTENT_HEIGHT - settings.top - 1;
    assert(aa_cluster_layout_valid(&settings));
    size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output), ids,
                                   &settings, false, &applied);
    assert(size && applied && !memcmp(request, output, MAIN_BYTES));
    receipt = aa_cluster_ui_observe(output, size, ids[1], &settings);
    assert(!receipt.turn_card && !strcmp(receipt.status, "field11_present"));
    ++settings.right;
    assert(!aa_cluster_layout_valid(&settings));
    size = aa_cluster_discovery_ui(request, sizeof(request), output, sizeof(output), ids,
                                   &settings, true, &applied);
    assert(size && !applied && !memcmp(request, output, MAIN_BYTES));
}

int main(void)
{
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    aa_r22_offer_secondary_layout(NULL, check_offer, &defaults);
    check_discovery();
    check_wide_prefixes();
    check_runtime_layout();
    return 0;
}
