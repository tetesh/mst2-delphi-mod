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
#include <zlib.h>

#define DATABASE_LIMIT (8u * 1024u * 1024u)
#define BOARD_LIMIT (1024u * 1024u)
#define DEPTH_LIMIT 32u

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

struct db {
    unsigned char *data;
    size_t size, page_size, usable;
    uint32_t pages;
    unsigned char *visited;
    unsigned char *marks;
};

struct field {
    const unsigned char *data;
    size_t len;
    uint64_t type;
};

struct identity {
    uint32_t root;
    int rowid_alias;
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

static uint32_t be16(const unsigned char *p)
{
    return ((uint32_t)p[0] << 8) | p[1];
}

static uint32_t be32(const unsigned char *p)
{
    return (be16(p) << 16) | be16(p + 2);
}

static int read_varint(const unsigned char **cursor, const unsigned char *end,
                       uint64_t *value)
{
    const unsigned char *p = *cursor;
    uint64_t result = 0;
    unsigned i;
    for (i = 0; i < 9 && p < end; i++) {
        unsigned byte = *p++;
        if (i == 8 || byte < 128) {
            *cursor = p;
            *value = i == 8 ? (result << 8) | byte : (result << 7) | byte;
            return 1;
        }
        result = (result << 7) | (byte & 127);
    }
    return 0;
}

static int read_database(const char *path, struct db *db)
{
    unsigned char input[8192];
    size_t total = 0;
    z_stream z;
    FILE *f = fopen(path, "rb");
    int valid = 0;

    if (!f)
        return 0;
    memset(&z, 0, sizeof z);
    db->data = malloc(DATABASE_LIMIT + 1u);
    if (!db->data || inflateInit2(&z, 15 + 16) != Z_OK) {
        fclose(f);
        return 0;
    }
    z.next_out = db->data;
    z.avail_out = DATABASE_LIMIT + 1u;
    while (z.avail_out) {
        int result;
        if (!z.avail_in) {
            size_t n = fread(input, 1, sizeof input, f);
            total += n;
            if (!n || total > DATABASE_LIMIT + 65536u)
                break;
            z.next_in = input;
            z.avail_in = (unsigned)n;
        }
        result = inflate(&z, Z_NO_FLUSH);
        if (result == Z_STREAM_END) {
            valid = z.avail_in == 0 && z.total_out <= DATABASE_LIMIT &&
                    fgetc(f) == EOF && !ferror(f);
            db->size = (size_t)z.total_out;
            break;
        }
        if (result != Z_OK)
            break;
    }
    inflateEnd(&z);
    fclose(f);
    return valid;
}

static int read_header(struct db *db)
{
    const unsigned char *b = db->data;
    if (db->size < 100 || memcmp(b, "SQLite format 3", 16))
        return 0;
    db->page_size = be16(b + 16);
    if (db->page_size == 1)
        db->page_size = 65536;
    if (db->page_size < 512 || db->page_size > 65536 ||
        (db->page_size & (db->page_size - 1)) ||
        db->size % db->page_size || b[18] != 1 || b[19] != 1 ||
        b[21] != 64 || b[22] != 32 || b[23] != 32 ||
        be32(b + 44) < 1 || be32(b + 44) > 4 || be32(b + 56) != 1)
        return 0;
    db->usable = db->page_size - b[20];
    db->pages = (uint32_t)(db->size / db->page_size);
    /* The page-count field is current only when these counters agree. */
    if (db->usable < 480 || (be32(b + 24) == be32(b + 92) &&
                             be32(b + 28) && be32(b + 28) != db->pages))
        return 0;
    db->visited = calloc((size_t)db->pages + 1, 1);
    db->marks = malloc(db->page_size / 8);
    return db->visited && db->marks;
}

/* A field has no data pointer when any of its bytes are on overflow pages. */
static int read_record(const unsigned char *p, const unsigned char *local_end,
                       size_t payload, struct field *fields, size_t count)
{
    const unsigned char *header = p, *header_end;
    uint64_t header_size;
    size_t i, offset, local = (size_t)(local_end - p);
    static const unsigned sizes[] = {0, 1, 2, 3, 4, 6, 8, 8, 0, 0};

    if (!read_varint(&header, local_end, &header_size) ||
        header_size < (uint64_t)(header - p) ||
        header_size > local || header_size > payload)
        return 0;
    offset = (size_t)header_size;
    header_end = p + offset;
    for (i = 0; i < count; i++) {
        uint64_t type, len;
        if (!read_varint(&header, header_end, &type) ||
            type == 10 || type == 11)
            return 0;
        len = type < 10 ? sizes[type] : (type - 12) / 2;
        if (len > payload - offset)
            return 0;
        fields[i].data = offset <= local && len <= local - offset ? p + offset : NULL;
        fields[i].len = (size_t)len;
        fields[i].type = type;
        offset += fields[i].len;
    }
    return header == header_end && offset == payload;
}

static int integer(const struct field *f, uint64_t *value)
{
    size_t i;
    uint64_t v;
    if (f->type == 8 || f->type == 9) {
        *value = f->type - 8;
        return 1;
    }
    if (!f->type || f->type > 6 || !f->data)
        return 0;
    v = f->data[0] & 128 ? UINT64_MAX : 0;
    for (i = 0; i < f->len; i++)
        v = (v << 8) | f->data[i];
    *value = v;
    return 1;
}

static int is_text(const struct field *f)
{
    return f->type >= 13 && (f->type & 1);
}

static int ascii_equal(const unsigned char *p, size_t len, const char *word)
{
    size_t i;
    if (len != strlen(word))
        return 0;
    for (i = 0; i < len; i++)
        if (tolower(p[i]) != tolower((unsigned char)word[i]))
            return 0;
    return 1;
}

static int token(const unsigned char **cursor, const unsigned char *end,
                 const char *word)
{
    const unsigned char *p = *cursor, *start;
    while (p < end && isspace(*p))
        p++;
    start = p;
    if (p < end && (isalnum(*p) || *p == '_')) {
        do {
            p++;
        } while (p < end && (isalnum(*p) || *p == '_'));
    } else if (p < end) {
        p++;
    }
    if (!ascii_equal(start, (size_t)(p - start), word))
        return 0;
    *cursor = p;
    return 1;
}

/* Validate the known positional schema before interpreting any table record. */
static int vip_schema(const struct field *sql, int *rowid_alias)
{
    static const char *const prefix[] = {"CREATE", "TABLE", "vipDB", "(", "obj_id"};
    static const char *const middle[] = {"PRIMARY", "KEY", ",", "obj_size"};
    static const char *const suffix[] = {",", "obj_data", "TEXT", ")"};
    const unsigned char *p = sql->data, *end = p + sql->len;
    size_t i;
    for (i = 0; i < sizeof prefix / sizeof prefix[0]; i++)
        if (!token(&p, end, prefix[i]))
            return 0;
    *rowid_alias = token(&p, end, "INTEGER");
    if (!*rowid_alias && !token(&p, end, "INT"))
        return 0;
    for (i = 0; i < sizeof middle / sizeof middle[0]; i++)
        if (!token(&p, end, middle[i]))
            return 0;
    if (!token(&p, end, "INT") && !token(&p, end, "INTEGER"))
        return 0;
    for (i = 0; i < sizeof suffix / sizeof suffix[0]; i++)
        if (!token(&p, end, suffix[i]))
            return 0;
    while (p < end && isspace(*p))
        p++;
    return p == end;
}

static int schema_row(struct identity *id, uint64_t rowid,
                      const unsigned char *p, const unsigned char *end,
                      size_t payload)
{
    struct field f[5];
    uint64_t page;
    (void)rowid;
    if (payload != (size_t)(end - p) ||
        !read_record(p, end, payload, f, 5) || !is_text(&f[1]))
        return 0;
    if (!ascii_equal(f[1].data, f[1].len, "vipDB"))
        return 1;
    if (id->root || !is_text(&f[0]) || !ascii_equal(f[0].data, f[0].len, "table") ||
        !is_text(&f[2]) || !ascii_equal(f[2].data, f[2].len, "vipDB") ||
        !integer(&f[3], &page) || page <= 1 || page > UINT32_MAX ||
        !is_text(&f[4]) || !vip_schema(&f[4], &id->rowid_alias))
        return 0;
    id->root = (uint32_t)page;
    return 1;
}

static int identity_row(struct identity *id, uint64_t rowid,
                        const unsigned char *p, const unsigned char *end,
                        size_t payload)
{
    struct field f[3];
    uint64_t tag, len;
    size_t trimmed, i;
    char *destination;
    if (!read_record(p, end, payload, f, 3))
        return 0;
    if (id->rowid_alias) {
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

static int mark_bytes(struct db *db, size_t begin, size_t end)
{
    size_t i;
    for (i = begin; i < end; i++) {
        unsigned bit = 1u << (i % 8);
        if (db->marks[i / 8] & bit)
            return 0;
        db->marks[i / 8] |= (unsigned char)bit;
    }
    return 1;
}

typedef int (*visit_row)(struct identity *, uint64_t, const unsigned char *,
                         const unsigned char *, size_t);

/* Table leaf pages retain a local prefix and a four-byte overflow pointer. */
static size_t local_payload(size_t usable, size_t payload)
{
    size_t maximum = usable - 35;
    size_t minimum = ((usable - 12) * 32) / 255 - 23;
    size_t surplus;
    if (payload <= maximum)
        return payload;
    surplus = minimum + (payload - minimum) % (usable - 4);
    return surplus <= maximum ? surplus : minimum;
}

static int walk_table(struct db *db, uint32_t number, unsigned depth,
                      uint64_t min_key, uint64_t max_key, struct identity *id,
                      visit_row visit)
{
    const uint64_t sign_bit = (uint64_t)1 << 63;
    const unsigned char *page, *header, *end;
    size_t count, ptrs, content, i, free_block;
    uint64_t next_min = min_key;
    int leaf;

    if (!number || number > db->pages || depth >= DEPTH_LIMIT ||
        db->visited[number])
        return 0;
    db->visited[number] = 1;
    page = db->data + (number - 1) * db->page_size;
    end = page + db->usable;
    header = page + (number == 1 ? 100 : 0);
    if (*header != 5 && *header != 13)
        return 0;
    leaf = *header == 13;
    ptrs = (size_t)(header - page) + (leaf ? 8 : 12);
    count = be16(header + 3);
    content = be16(header + 5);
    if (!content)
        content = 65536;
    if (content > db->usable || content < ptrs || count > (content - ptrs) / 2 ||
        header[7] > 60 || (!count && !leaf))
        return 0;

    /* Validate the entire page before descent so descendants can reuse marks. */
    memset(db->marks, 0, db->page_size / 8);
    free_block = be16(header + 1);
    while (free_block) {
        size_t next, len;
        if (free_block < content || free_block > db->usable - 4)
            return 0;
        next = be16(page + free_block);
        len = be16(page + free_block + 2);
        if (len < 4 || len > db->usable - free_block ||
            (next && next < free_block + len) ||
            !mark_bytes(db, free_block, free_block + len))
            return 0;
        free_block = next;
    }
    for (i = 0; i < count; i++) {
        size_t offset = be16(page + ptrs + i * 2);
        size_t local = 0, overflow = 0;
        const unsigned char *cell;
        uint64_t payload = 0, key;
        if (offset < content || offset >= db->usable)
            return 0;
        cell = page + offset;
        if (leaf) {
            if (!read_varint(&cell, end, &payload) || payload > db->size)
                return 0;
            local = local_payload(db->usable, (size_t)payload);
            overflow = local < payload ? 4 : 0;
        } else {
            if ((size_t)(end - cell) <= 4)
                return 0;
            cell += 4;
        }
        if (!read_varint(&cell, end, &key) || local + overflow > (size_t)(end - cell))
            return 0;
        if (!mark_bytes(db, offset, (size_t)(cell - page) + local + overflow))
            return 0;
        if (overflow) {
            uint32_t first = be32(cell + local);
            /* Reserve the first overflow page. Unrelated bodies are never read. */
            if (!first || first > db->pages || db->visited[first])
                return 0;
            db->visited[first] = 1;
        }
        if ((key ^ sign_bit) < next_min || (key ^ sign_bit) > max_key)
            return 0;
        if ((key ^ sign_bit) == UINT64_MAX && (!leaf || i + 1 < count))
            return 0;
        next_min = (key ^ sign_bit) + 1;
        if (leaf && !visit(id, key, cell, cell + local, (size_t)payload))
            return 0;
    }
    if (leaf)
        return 1;
    next_min = min_key;
    for (i = 0; i < count; i++) {
        size_t offset = be16(page + ptrs + i * 2);
        const unsigned char *cell = page + offset + 4;
        uint64_t key;
        if (!read_varint(&cell, end, &key) || (key ^ sign_bit) == max_key ||
            !walk_table(db, be32(page + offset), depth + 1, next_min,
                        key ^ sign_bit, id, visit))
            return 0;
        next_min = (key ^ sign_bit) + 1;
    }
    return walk_table(db, be32(header + 8), depth + 1, next_min, max_key, id, visit);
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
    struct db db = {0};
    struct identity id = {0};
    const char *error;
    int i, valid;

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
    valid = read_database(database, &db) && read_header(&db) &&
            walk_table(&db, 1, 0, 0, UINT64_MAX, &id, schema_row) && id.root &&
            walk_table(&db, id.root, 0, 0, UINT64_MAX, &id, identity_row) &&
            id.mu[0] && read_train(&id);
    free(db.marks);
    free(db.visited);
    free(db.data);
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
