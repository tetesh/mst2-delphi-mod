#ifndef INSTALLER_JSON_H
#define INSTALLER_JSON_H

/* Internal bounded parser. Tokens use preorder and point past their subtrees. */
#include <stdint.h>
#include <string.h>

enum { JSON_LIMIT = 256 * 1024, JSON_TOKENS = 8192, JSON_DEPTH = 24 };
enum JsonType { J_OBJECT, J_ARRAY, J_STRING, J_NUMBER, J_LITERAL };

typedef struct {
    enum JsonType type;
    const char *text;
    size_t length;
    int next;
} JsonToken;

typedef struct {
    JsonToken tokens[JSON_TOKENS];
    int count;
    char *cursor, *end;
} Json;

static int json_digit(int c)
{
    return c >= '0' && c <= '9';
}

static int hex_digit(int c)
{
    if (json_digit(c))
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int json_take(Json *json, char byte)
{
    if (json->cursor == json->end || *json->cursor != byte)
        return 0;
    ++json->cursor;
    return 1;
}

static void json_space(Json *json)
{
    while (json->cursor < json->end && strchr(" \r\n\t", *json->cursor) && *json->cursor)
        ++json->cursor;
}

static int json_codepoint(Json *json, unsigned *out)
{
    unsigned value = 0;
    int i;
    if (json->end - json->cursor < 4)
        return 0;
    for (i = 0; i < 4; ++i) {
        int digit = hex_digit(*json->cursor++);
        if (digit < 0)
            return 0;
        value = value * 16 + (unsigned)digit;
    }
    *out = value;
    return 1;
}

static int json_encode(char **out, unsigned code)
{
    if (!code || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
        return 0;
    if (code < 0x80) {
        *(*out)++ = (char)code;
    } else if (code < 0x800) {
        *(*out)++ = (char)(0xc0 | (code >> 6));
        *(*out)++ = (char)(0x80 | (code & 63));
    } else if (code < 0x10000) {
        *(*out)++ = (char)(0xe0 | (code >> 12));
        *(*out)++ = (char)(0x80 | ((code >> 6) & 63));
        *(*out)++ = (char)(0x80 | (code & 63));
    } else {
        *(*out)++ = (char)(0xf0 | (code >> 18));
        *(*out)++ = (char)(0x80 | ((code >> 12) & 63));
        *(*out)++ = (char)(0x80 | ((code >> 6) & 63));
        *(*out)++ = (char)(0x80 | (code & 63));
    }
    return 1;
}

static int json_utf8(Json *json, char **out, unsigned first)
{
    unsigned remaining, minimum, code;
    if (first < 0xc2 || first > 0xf4)
        return 0;
    if (first < 0xe0) {
        remaining = 1;
        minimum = 0x80;
        code = first & 31;
    } else if (first < 0xf0) {
        remaining = 2;
        minimum = 0x800;
        code = first & 15;
    } else {
        remaining = 3;
        minimum = 0x10000;
        code = first & 7;
    }
    if (json->end - json->cursor < (ptrdiff_t)remaining)
        return 0;
    while (remaining--) {
        unsigned byte = (unsigned char)*json->cursor++;
        if ((byte & 0xc0) != 0x80)
            return 0;
        code = (code << 6) | (byte & 63);
    }
    return code >= minimum && json_encode(out, code);
}

static int json_escape(Json *json, char **out)
{
    static const char escapes[] = "\"\\/bfnrt";
    static const char values[] = "\"\\/\b\f\n\r\t";
    const char *escape;
    unsigned code, low;
    if (json->cursor == json->end || !*json->cursor)
        return 0;
    escape = strchr(escapes, *json->cursor);
    if (escape) {
        *(*out)++ = values[escape - escapes];
        ++json->cursor;
        return 1;
    }
    if (!json_take(json, 'u') || !json_codepoint(json, &code))
        return 0;
    if (code >= 0xd800 && code <= 0xdbff) {
        if (!json_take(json, '\\') || !json_take(json, 'u') ||
            !json_codepoint(json, &low) || low < 0xdc00 || low > 0xdfff)
            return 0;
        code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
    }
    return json_encode(out, code);
}

static int json_string(Json *json, JsonToken *token)
{
    char *output;
    if (!json_take(json, '"'))
        return 0;
    token->type = J_STRING;
    token->text = output = json->cursor;
    while (json->cursor < json->end) {
        unsigned byte = (unsigned char)*json->cursor++;
        if (byte == '"') {
            token->length = (size_t)(output - token->text);
            *output = '\0';
            return 1;
        }
        if (byte < 0x20)
            return 0;
        if (byte == '\\') {
            if (!json_escape(json, &output))
                return 0;
        } else if (byte < 0x80) {
            *output++ = (char)byte;
        } else if (!json_utf8(json, &output, byte)) {
            return 0;
        }
    }
    return 0;
}

static int json_number(Json *json)
{
    json_take(json, '-');
    if (!json_take(json, '0')) {
        if (json->cursor == json->end || !json_digit(*json->cursor))
            return 0;
        do {
            ++json->cursor;
        } while (json->cursor < json->end && json_digit(*json->cursor));
    }
    if (json_take(json, '.')) {
        if (json->cursor == json->end || !json_digit(*json->cursor))
            return 0;
        while (json->cursor < json->end && json_digit(*json->cursor))
            ++json->cursor;
    }
    if (json_take(json, 'e') || json_take(json, 'E')) {
        if (!json_take(json, '+'))
            json_take(json, '-');
        if (json->cursor == json->end || !json_digit(*json->cursor))
            return 0;
        while (json->cursor < json->end && json_digit(*json->cursor))
            ++json->cursor;
    }
    return 1;
}

static int json_value(Json *json, int depth);

static int json_container(Json *json, int index, int depth, char close)
{
    int key, earlier;
    json_space(json);
    if (json_take(json, close))
        return 1;
    do {
        json_space(json);
        if (close == '}') {
            if (json->count == JSON_TOKENS)
                return 0;
            key = json->count++;
            if (!json_string(json, &json->tokens[key]))
                return 0;
            for (earlier = index + 1; earlier < key; earlier = json->tokens[earlier + 1].next) {
                if (strcmp(json->tokens[key].text, json->tokens[earlier].text) == 0)
                    return 0;
            }
            json_space(json);
            if (!json_take(json, ':'))
                return 0;
        }
        if (!json_value(json, depth + 1))
            return 0;
        json_space(json);
        if (json_take(json, close))
            return 1;
    } while (json_take(json, ','));
    return 0;
}

static int json_value(Json *json, int depth)
{
    static const char *literals[] = {"true", "false", "null"};
    JsonToken *token;
    int index, i;
    json_space(json);
    if (json->cursor == json->end || json->count == JSON_TOKENS || depth > JSON_DEPTH)
        return 0;
    index = json->count++;
    token = &json->tokens[index];
    token->text = json->cursor;
    if (json_take(json, '{')) {
        token->type = J_OBJECT;
        if (!json_container(json, index, depth, '}'))
            return 0;
    } else if (json_take(json, '[')) {
        token->type = J_ARRAY;
        if (!json_container(json, index, depth, ']'))
            return 0;
    } else if (*json->cursor == '"') {
        if (!json_string(json, token))
            return 0;
    } else if (json_digit(*json->cursor) || *json->cursor == '-') {
        token->type = J_NUMBER;
        if (!json_number(json))
            return 0;
        token->length = (size_t)(json->cursor - token->text);
    } else {
        token->type = J_LITERAL;
        for (i = 0; i < 3; ++i) {
            size_t length = strlen(literals[i]);
            if ((size_t)(json->end - json->cursor) >= length &&
                memcmp(json->cursor, literals[i], length) == 0) {
                json->cursor += length;
                token->length = length;
                break;
            }
        }
        if (i == 3)
            return 0;
    }
    token->next = json->count;
    return 1;
}

static int json_parse(Json *json, char *buffer, size_t length)
{
    json->count = 0;
    json->cursor = buffer;
    json->end = buffer + length;
    if (!json_value(json, 0))
        return 0;
    json_space(json);
    return json->cursor == json->end && json->tokens[0].type == J_OBJECT;
}

static int json_get(const Json *json, int object, const char *key)
{
    int index;
    if (object < 0 || json->tokens[object].type != J_OBJECT)
        return -1;
    for (index = object + 1; index < json->tokens[object].next; index = json->tokens[index + 1].next) {
        if (strcmp(json->tokens[index].text, key) == 0)
            return index + 1;
    }
    return -1;
}

static const char *json_text(const Json *json, int index)
{
    if (index < 0 || json->tokens[index].type != J_STRING)
        return NULL;
    return json->tokens[index].text;
}

static int json_bool(const Json *json, int index, int *out)
{
    const JsonToken *token;
    if (index < 0 || json->tokens[index].type != J_LITERAL)
        return 0;
    token = &json->tokens[index];
    if (token->text[0] == 'n')
        return 0;
    *out = token->text[0] == 't';
    return 1;
}

static int json_uint(const Json *json, int index, uint64_t *out)
{
    const JsonToken *token;
    uint64_t value = 0;
    size_t i;
    if (index < 0 || json->tokens[index].type != J_NUMBER)
        return 0;
    token = &json->tokens[index];
    for (i = 0; i < token->length; ++i) {
        int digit = token->text[i] - '0';
        if (digit < 0 || digit > 9 || value > (UINT64_MAX - (unsigned)digit) / 10)
            return 0;
        value = value * 10 + (unsigned)digit;
    }
    *out = value;
    return 1;
}

#endif
