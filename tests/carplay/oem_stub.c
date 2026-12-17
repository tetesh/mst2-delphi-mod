#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* This shared object models ABI shape and evolving state. It has no AES. */
void AirPlay_DeriveAESKeySHA512ForScreen(const void *session, size_t size,
                                          uint64_t connection, void *key, void *iv)
{
    const uint8_t *input = session;
    uint8_t *key_bytes = key;
    uint8_t *iv_bytes = iv;
    size_t i;
    for (i = 0; i < 16; ++i) {
        key_bytes[i] = size == 16 ? input[i] : 0;
        iv_bytes[i] = (uint8_t)(connection >> ((i % 8) * 8));
    }
}

int AES_CTR_Init(void *ctx, const void *key, const void *iv)
{
    uint8_t *bytes = ctx;
    const uint8_t *key_bytes = key;
    const uint8_t *iv_bytes = iv;
    memset(bytes, 0x7d, 0x11c);
    bytes[0] = key_bytes[0] ^ iv_bytes[0];
    return iv_bytes[15] == 255 ? -1 : 0;
}

int AES_CTR_Update(void *ctx, const void *in, size_t size, void *out)
{
    uint8_t *state = ctx;
    const uint8_t *input = in;
    uint8_t *output = out;
    size_t i;
    if (input != output)
        return -1;
    for (i = 0; i < size; ++i)
        output[i] ^= (*state)++;
    return 0;
}

void AES_CTR_Final(void *ctx)
{
    memset(ctx, 0xe7, 0x11c);
}
