/*
 * Read-only identity probe for Delphi MST2.
 * The two supported inputs are a gzip SQLite snapshot and APUpdateLight -i text.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "vip_database.h"

#define BOARD_LIMIT (1024u * 1024u)

static const char train_prefix[] = "MST2_";

enum {
    MU_LENGTH = 4,
    TRAIN_PREFIX_LENGTH = sizeof train_prefix - 1,
    BUILD_LENGTH = MU_LENGTH + 2,
    NAME_LENGTH = 16,
    TRAIN_LENGTH = TRAIN_PREFIX_LENGTH + 2 * (NAME_LENGTH + 1) + BUILD_LENGTH,
    VARIANT_LENGTH = 10,
    TYPE_LENGTH = 63,
};

enum component {
    COMP_IPL, COMP_BOOT1, COMP_BOOT2, COMP_VIP1, COMP_VIP2, COMP_DIAG,
    COMP_STDB, COMP_STDF, COMP_EMB, COMP_HOME, COMP_COUNT
};

static const char *const component_names[COMP_COUNT] = {
    [COMP_IPL] = "IPL", [COMP_BOOT1] = "BOOT1", [COMP_BOOT2] = "BOOT2",
    [COMP_VIP1] = "VIP1", [COMP_VIP2] = "VIP2", [COMP_DIAG] = "DIAG",
    [COMP_STDB] = "STDB", [COMP_STDF] = "STDF", [COMP_EMB] = "EMB",
    [COMP_HOME] = "HOME",
};

struct identity {
    struct vip_table table;
    char mu[MU_LENGTH + 1];
    char train[TRAIN_LENGTH + 1];
    char region[NAME_LENGTH + 1];
    char brand[NAME_LENGTH + 1];
    char factory_variant[VARIANT_LENGTH + 1];
    char factory_region[NAME_LENGTH + 1];
    char variant_class[TYPE_LENGTH + 1];
    char component_types[COMP_COUNT][TYPE_LENGTH + 1];
};

static int ascii_letter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int ascii_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int name_token(const char *token, size_t len)
{
    size_t i;
    if (!len || len > NAME_LENGTH || !ascii_letter(token[0]))
        return 0;
    for (i = 1; i < len; i++)
        if (!ascii_letter(token[i]) && !ascii_digit(token[i]))
            return 0;
    return 1;
}

static void copy_token(char *destination, const char *source, size_t length)
{
    memcpy(destination, source, length);
    destination[length] = '\0';
}

static int read_train(struct identity *id)
{
    const char *region = id->train + TRAIN_PREFIX_LENGTH;
    const char *region_end, *brand, *brand_end, *build;
    size_t i, region_length;

    if (strncmp(id->train, train_prefix, TRAIN_PREFIX_LENGTH))
        return 0;
    region_end = strchr(region, '_');
    if (!region_end || !name_token(region, (size_t)(region_end - region)))
        return 0;
    brand = region_end + 1;
    brand_end = strchr(brand, '_');
    if (!brand_end || !name_token(brand, (size_t)(brand_end - brand)))
        return 0;
    build = brand_end + 1;
    if (strlen(build) != BUILD_LENGTH || build[0] < 'A' || build[0] > 'Z' ||
        build[BUILD_LENGTH - 1] != 'D')
        return 0;
    for (i = 1; i <= MU_LENGTH; i++)
        if (!ascii_digit(build[i]))
            return 0;

    region_length = (size_t)(region_end - region);
    if (region_length == 2 && !memcmp(region, "US", 2))
        strcpy(id->region, "NAR");
    else
        copy_token(id->region, region, region_length);
    copy_token(id->brand, brand, (size_t)(brand_end - brand));
    return 1;
}

static int identity_row(void *context, uint64_t rowid,
                        const unsigned char *p, const unsigned char *end,
                        size_t payload)
{
    struct identity *id = context;
    struct field f[3];
    uint64_t tag, len;
    size_t trimmed, i;
    char *destination;
    if (!read_record(p, end, payload, f, 3))
        return 0;
    if (id->table.rowid_alias) {
        if (f[0].type != 0)
            return 0;
        tag = rowid;
    } else if (!integer(&f[0], &tag)) {
        return 0;
    }
    if (tag != 100 && tag != 156)
        return 1;
    if (payload != (size_t)(end - p) ||
        !is_text(&f[2]) || !integer(&f[1], &len) || len != f[2].len)
        return 0;
    destination = tag == 100 ? id->mu : id->train;
    trimmed = f[2].len;
    if (tag == 156)
        while (trimmed && f[2].data[trimmed - 1] == ' ')
            trimmed--;
    if (*destination || !trimmed)
        return 0;
    if (tag == 100) {
        if (trimmed != MU_LENGTH)
            return 0;
        for (i = 0; i < MU_LENGTH; i++)
            if (!ascii_digit((char)f[2].data[i]))
                return 0;
    } else if (trimmed > TRAIN_LENGTH || memchr(f[2].data, 0, trimmed)) {
        return 0;
    }
    copy_token(destination, (const char *)f[2].data, trimmed);
    return 1;
}

static char *trim(char *line)
{
    char *end;
    line += strspn(line, " \t\r");
    end = line + strlen(line);
    while (end > line && strchr(" \t\r", end[-1]))
        *--end = '\0';
    return line;
}

static enum component board_component(const char *label)
{
    enum component component;
    for (component = 0; component < COMP_COUNT; component++)
        if (!strcmp(label, component_names[component]))
            break;
    return component;
}

/* A component type ends in two name tokens: _region_brand. */
static size_t read_component(char *value, char *type)
{
    const char *end, *brand, *region, *class_end, *p;
    size_t length;

    if (strncmp(value, "vers", 4) || !isspace((unsigned char)value[4]))
        return 0;
    value = trim(value + 4);
    if (!ascii_digit(*value))
        return 0;
    value = trim(value + strspn(value, "0123456789"));
    if (*value != ',')
        return 0;
    value = trim(value + 1);
    length = strcspn(value, " \t\r");
    if (!length || length > TYPE_LENGTH)
        return 0;

    end = value + length;
    for (brand = end; brand > value && brand[-1] != '_'; brand--)
        ;
    if (brand == value || !name_token(brand, (size_t)(end - brand)))
        return 0;
    for (region = brand - 1; region > value && region[-1] != '_'; region--)
        ;
    if (region == value || !name_token(region, (size_t)(brand - 1 - region)))
        return 0;
    class_end = region - 1;
    for (p = value; p < class_end; p++) {
        if (ascii_letter(*p) || ascii_digit(*p))
            continue;
        if (*p != '_' || p == value || p + 1 == class_end || p[-1] == '_')
            return 0;
    }
    if (class_end == value)
        return 0;
    copy_token(type, value, length);
    return (size_t)(class_end - value);
}

static int read_board(const char *path, struct identity *id)
{
    static const enum component class_sources[] = {
        COMP_VIP1, COMP_VIP2, COMP_STDB, COMP_STDF, COMP_BOOT1, COMP_BOOT2,
        COMP_DIAG, COMP_EMB, COMP_HOME,
    };
    FILE *f = fopen(path, "rb");
    char *data = NULL, *line;
    size_t len, i, class_lengths[COMP_COUNT] = {0};
    int valid = 0;
    if (!f)
        return 0;
    data = malloc(BOARD_LIMIT + 1);
    if (!data) {
        fclose(f);
        return 0;
    }
    len = fread(data, 1, BOARD_LIMIT + 1, f);
    if (ferror(f) || len > BOARD_LIMIT || memchr(data, 0, len))
        goto done;
    data[len] = '\0';
    line = data;
    while (*line) {
        char *next = strchr(line, '\n'), *value, *label;
        enum component component;
        if (next)
            *next++ = '\0';
        label = trim(line);
        value = strchr(label, ':');
        if (value) {
            *value++ = '\0';
            label = trim(label);
            value = trim(value);
            if (!strcmp(label, "Board variant")) {
                len = strlen(value);
                if (id->factory_variant[0] || !len || len > VARIANT_LENGTH ||
                    strspn(value, "0123456789") != len)
                    goto done;
                copy_token(id->factory_variant, value, len);
            } else if (!strcmp(label, "Board region")) {
                len = strlen(value);
                if (id->factory_region[0] || !name_token(value, len))
                    goto done;
                if (!strcmp(value, "Europe"))
                    strcpy(id->factory_region, "EU");
                else
                    copy_token(id->factory_region, value, len);
            } else if ((component = board_component(label)) != COMP_COUNT) {
                if (class_lengths[component])
                    goto done;
                class_lengths[component] = read_component(value, id->component_types[component]);
                if (!class_lengths[component])
                    goto done;
            }
        }
        if (!next)
            break;
        line = next;
    }
    if (!id->factory_variant[0] || !id->factory_region[0])
        goto done;
    for (i = 0; i < sizeof class_sources / sizeof class_sources[0]; i++) {
        enum component component = class_sources[i];
        if (class_lengths[component]) {
            copy_token(id->variant_class, id->component_types[component], class_lengths[component]);
            valid = 1;
            break;
        }
    }
done:
    fclose(f);
    free(data);
    return valid;
}

static int write_identity(const char *path, const struct identity *id)
{
    char json[1024 + COMP_COUNT * (TYPE_LENGTH + 16)];
    enum component component;
    int fd, written, valid, first = 1;
    size_t length, offset = 0;

    /* Parsed values contain only ASCII letters, digits and underscores. */
    written = snprintf(json, sizeof json,
        "{\"manufacturer\":\"Delphi\",\"family\":\"MST2\","
        "\"firmware_train\":\"%s\",\"mu_version\":\"%s\","
        "\"variant_class\":\"%s\",\"factory_variant_id\":\"%s\","
        "\"factory_region\":\"%s\",\"region\":\"%s\",\"brand\":\"%s\",\"component_types\":{",
        id->train, id->mu, id->variant_class, id->factory_variant,
        id->factory_region, id->region, id->brand);
    if (written < 0 || (size_t)written >= sizeof json)
        return 0;
    length = (size_t)written;
    for (component = 0; component < COMP_COUNT; component++) {
        if (!id->component_types[component][0])
            continue;
        written = snprintf(json + length, sizeof json - length, "%s\"%s\":\"%s\"",
                           first ? "" : ",", component_names[component],
                           id->component_types[component]);
        if (written < 0 || (size_t)written >= sizeof json - length)
            return 0;
        length += (size_t)written;
        first = 0;
    }
    if (sizeof json - length < 3)
        return 0;
    memcpy(json + length, "}}\n", 3);
    length += 3;

    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return 0;
    while (offset < length) {
        ssize_t n = write(fd, json + offset, length - offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        offset += (size_t)n;
    }
    valid = close(fd) == 0 && offset == length;
    if (!valid)
        unlink(path);
    return valid;
}

int main(int argc, char **argv)
{
    const char *database = NULL, *board = NULL, *output = NULL;
    struct identity id = {0};
    const char *error;
    FILE *input;
    int i, valid = 0;

    for (i = 1; i + 1 < argc; i += 2) {
        const char **slot;
        if (!strcmp(argv[i], "--database"))
            slot = &database;
        else if (!strcmp(argv[i], "--board-info"))
            slot = &board;
        else if (!strcmp(argv[i], "--output"))
            slot = &output;
        else
            break;
        if (*slot || !argv[i + 1][0])
            break;
        *slot = argv[i + 1];
    }
    if (i != argc || !database || !board || !output) {
        fputs("usage: identity-reader --database GZ --board-info TEXT --output JSON\n", stderr);
        return 2;
    }
    input = fopen(database, "rb");
    if (input) {
        valid = vip_read_table(input, &id.table, &id, identity_row) &&
                id.mu[0] && read_train(&id);
        fclose(input);
    }
    if (!valid)
        error = "identity-reader: invalid or unsupported VIP database identity";
    else if (!read_board(board, &id))
        error = "identity-reader: invalid or unsupported board identity";
    else if (!write_identity(output, &id))
        error = "identity-reader: cannot create identity output";
    else
        return 0;
    fputs(error, stderr);
    fputc('\n', stderr);
    return 1;
}
