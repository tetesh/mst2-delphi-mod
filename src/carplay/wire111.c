#include "wire111.h"

#include <dlfcn.h>
#include <string.h>

typedef void (*derive_key_fn)(const void *, size_t, uint64_t, void *, void *);
typedef int (*cipher_init_fn)(void *, const void *, const void *);

static void erase(void *storage, size_t size)
{
    volatile uint8_t *p = storage;
    while (size != 0) {
        *p++ = 0;
        --size;
    }
}

static int load_function(void *library, const char *name, void *target,
                         size_t target_size)
{
    void *symbol = dlsym(library, name);
    if (!symbol || target_size != sizeof(symbol))
        return -1;

    /* POSIX dlsym supplies a callable pointer through its void * result. */
    memcpy(target, &symbol, target_size);
    return 0;
}

int cp111_cipher_open(struct cp111_cipher *cipher, void *airplay, void *support,
                      const uint8_t authorized_session_key[16], uint64_t connection)
{
    derive_key_fn derive;
    cipher_init_fn init;
    int (*update)(void *, const void *, size_t, void *);
    void (*finish)(void *);
    uint8_t key[16];
    uint8_t iv[16];
    int status;

    if (!cipher)
        return -1;
    erase(cipher, sizeof(*cipher));
    if (!airplay || !support || !authorized_session_key ||
        load_function(airplay, "AirPlay_DeriveAESKeySHA512ForScreen",
                      &derive, sizeof(derive)) ||
        load_function(support, "AES_CTR_Init", &init, sizeof(init)) ||
        load_function(support, "AES_CTR_Update", &update, sizeof(update)) ||
        load_function(support, "AES_CTR_Final", &finish, sizeof(finish)))
        return -1;

    derive(authorized_session_key, 16, connection, key, iv);
    status = init(cipher->context, key, iv);
    erase(key, sizeof(key));
    erase(iv, sizeof(iv));
    if (status != 0) {
        erase(cipher, sizeof(*cipher));
        return -1;
    }

    cipher->update = update;
    cipher->finish = finish;
    return 0;
}

void cp111_cipher_close(struct cp111_cipher *cipher)
{
    if (!cipher)
        return;
    if (cipher->finish)
        cipher->finish(cipher->context);
    erase(cipher, sizeof(*cipher));
}

static uint64_t from_little_endian(const uint8_t *bytes, unsigned count)
{
    uint64_t value = 0;

    while (count != 0) {
        --count;
        value = (value << 8) | bytes[count];
    }
    return value;
}

void cp111_packet_parse_header(const uint8_t header[CP111_HEADER_BYTES],
                               struct cp111_packet *packet)
{
    packet->size = (size_t)from_little_endian(header, 4);
    packet->opcode = header[4];
    packet->timing = from_little_endian(header + 8, 8);
}

int cp111_packet_finish(struct cp111_cipher *cipher, uint8_t *body,
                        const struct cp111_packet *packet)
{
    if (packet->opcode != 0 || packet->size == 0)
        return 0;
    if (!cipher || !cipher->update)
        return -1;
    return cipher->update(cipher->context, body, packet->size, body) ? -1 : 0;
}

static int receive_bytes(cp111_read_some read_some, void *reader,
                         uint8_t *target, size_t size)
{
    size_t used = 0;
    while (used < size) {
        long count = read_some(reader, target + used, size - used);
        if (count < 0 || (size_t)count > size - used)
            return -1;
        if (count == 0)
            return used == 0 ? 0 : -1;
        used += (size_t)count;
    }
    return 1;
}

int cp111_read_packet(struct cp111_cipher *cipher, cp111_read_some read_some,
                      void *reader, uint8_t *body, size_t capacity,
                      struct cp111_packet *packet)
{
    uint8_t header[CP111_HEADER_BYTES];
    struct cp111_packet next = {0, 0, 0};
    int status;

    if (!read_some || !packet)
        return -1;
    status = receive_bytes(read_some, reader, header, sizeof(header));
    if (status != 1)
        return status;
    cp111_packet_parse_header(header, &next);
    if (next.size > CP111_BODY_LIMIT || next.size > capacity ||
        (next.size && !body))
        return -1;

    if (receive_bytes(read_some, reader, body, next.size) != 1 ||
        cp111_packet_finish(cipher, body, &next) != 0)
        return -1;

    *packet = next;
    return 1;
}
