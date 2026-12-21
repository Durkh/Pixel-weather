// SPDX-License-Identifier: Apache-2.0
#include "pw_json.h"

#include <stdlib.h>
#include <string.h>

#define PW_JSON_MAX_DEPTH 16

typedef struct {
    const char *cursor;
    const char *end;
    bool failed;
    bool oom; /* An allocation failed; report ESP_ERR_NO_MEM, not a bad
               * response. Only ever set where malloc/calloc/realloc failed. */
} json_parser_t;

static pw_json_value_t *json_parse_value(json_parser_t *parser, int depth);

static pw_json_value_t *json_new(json_parser_t *parser, pw_json_type_t type)
{
    pw_json_value_t *value = calloc(1, sizeof(*value));
    if (value == NULL) {
        parser->oom = true;
    } else {
        value->type = type;
    }
    return value;
}

static void json_free_value(pw_json_value_t *value)
{
    if (value == NULL) {
        return;
    }
    free(value->string);
    for (size_t i = 0; i < value->item_count; ++i) {
        json_free_value(value->items[i]);
    }
    free(value->items);
    for (size_t i = 0; i < value->member_count; ++i) {
        free(value->members[i].key);
        json_free_value(value->members[i].value);
    }
    free(value->members);
    free(value);
}

void pw_json_free(pw_json_value_t *value)
{
    json_free_value(value);
}

static const char *json_skip_ws(json_parser_t *parser)
{
    const char *p = parser->cursor;
    const char *end = parser->end;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
        ++p;
    }
    parser->cursor = p;
    return p;
}

static bool json_peek(json_parser_t *parser, char expected)
{
    json_skip_ws(parser);
    if (parser->cursor >= parser->end || *parser->cursor != expected) {
        parser->failed = true;
        return false;
    }
    return true;
}

static bool json_expect(json_parser_t *parser, char expected)
{
    if (!json_peek(parser, expected)) {
        return false;
    }
    ++parser->cursor;
    return true;
}

static bool json_literal(json_parser_t *parser, const char *literal)
{
    const size_t length = strlen(literal);
    if ((size_t)(parser->end - parser->cursor) < length ||
        memcmp(parser->cursor, literal, length) != 0) {
        parser->failed = true;
        return false;
    }
    parser->cursor += length;
    return true;
}

static int json_hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool json_hex4(json_parser_t *parser, uint32_t *out)
{
    if ((size_t)(parser->end - parser->cursor) < 4) {
        parser->failed = true;
        return false;
    }
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        const int digit = json_hex_digit(parser->cursor[i]);
        if (digit < 0) {
            parser->failed = true;
            return false;
        }
        value = value * 16 + (uint32_t)digit;
    }
    parser->cursor += 4;
    *out = value;
    return true;
}

/* Append `code_point` to a UTF-8 output buffer; returns bytes written or 0
 * on an invalid code point. Invalid UTF-8 input passes through untouched
 * elsewhere, so only decoded \uXXXX escapes need this. */
static size_t json_encode_utf8(uint32_t code_point, char *out)
{
    if (code_point < 0x80) {
        out[0] = (char)code_point;
        return 1;
    }
    if (code_point < 0x800) {
        out[0] = (char)(0xc0 | (code_point >> 6));
        out[1] = (char)(0x80 | (code_point & 0x3f));
        return 2;
    }
    if (code_point < 0x10000) {
        out[0] = (char)(0xe0 | (code_point >> 12));
        out[1] = (char)(0x80 | ((code_point >> 6) & 0x3f));
        out[2] = (char)(0x80 | (code_point & 0x3f));
        return 3;
    }
    if (code_point <= 0x10ffff) {
        out[0] = (char)(0xf0 | (code_point >> 18));
        out[1] = (char)(0x80 | ((code_point >> 12) & 0x3f));
        out[2] = (char)(0x80 | ((code_point >> 6) & 0x3f));
        out[3] = (char)(0x80 | (code_point & 0x3f));
        return 4;
    }
    return 0;
}

/* Upper bound (including the NUL) for the decoded length of the string that
 * starts at the parser's cursor (just past the opening quote). Escapes never
 * expand: a plain escape consumes 2 input bytes for 1 output byte, \uXXXX
 * consumes 6 for at most 4, and a surrogate pair consumes 12 for 4, while
 * plain bytes are 1-for-1 — so the decoded output is never longer than the
 * string's input extent. An unterminated string bounds to the remaining
 * bytes + 1 (the parse loop then fails it). */
static size_t json_string_capacity(const json_parser_t *parser)
{
    const char *start = parser->cursor;
    const char *p = start;
    while (p < parser->end) {
        if (*p == '"') {
            return (size_t)(p - start) + 1;
        }
        if (*p == '\\') {
            ++p;
            if (p >= parser->end) {
                break;
            }
            p += (*p == 'u') ? 4 : 1; /* Skip the escape payload. */
            continue;
        }
        ++p;
    }
    return (size_t)(parser->end - start) + 1;
}

static pw_json_value_t *json_parse_string(json_parser_t *parser)
{
    if (!json_expect(parser, '"')) {
        return NULL;
    }
    /* Bound the allocation by this string's actual extent: allocating the
     * whole remaining document per string made the DOM cost
     * O(document x string-count) (~1.4 MiB for the 8 KiB forecast fixture). */
    const size_t capacity = json_string_capacity(parser);
    char *out = malloc(capacity);
    if (out == NULL) {
        parser->oom = true;
        parser->failed = true;
        return NULL;
    }
    size_t length = 0;
    bool closed = false;
    while (parser->cursor < parser->end) {
        const char c = *parser->cursor++;
        if (c == '"') {
            closed = true;
            break;
        }
        if (c != '\\') {
            out[length++] = c; /* UTF-8 sequences pass through byte-wise. */
            continue;
        }
        if (parser->cursor >= parser->end) {
            break;
        }
        const char escape = *parser->cursor++;
        switch (escape) {
        case '"': out[length++] = '"'; break;
        case '\\': out[length++] = '\\'; break;
        case '/': out[length++] = '/'; break;
        case 'b': out[length++] = '\b'; break;
        case 'f': out[length++] = '\f'; break;
        case 'n': out[length++] = '\n'; break;
        case 'r': out[length++] = '\r'; break;
        case 't': out[length++] = '\t'; break;
        case 'u': {
            uint32_t code_point = 0;
            if (!json_hex4(parser, &code_point)) {
                goto fail;
            }
            if (code_point >= 0xd800 && code_point <= 0xdbff) {
                /* High surrogate: require a following \u low surrogate. */
                if ((size_t)(parser->end - parser->cursor) < 2 || parser->cursor[0] != '\\' ||
                    parser->cursor[1] != 'u') {
                    goto fail;
                }
                parser->cursor += 2;
                uint32_t low = 0;
                if (!json_hex4(parser, &low) || low < 0xdc00 || low > 0xdfff) {
                    goto fail;
                }
                code_point =
                    0x10000 + ((code_point - 0xd800) << 10) + (low - 0xdc00);
            } else if (code_point >= 0xdc00 && code_point <= 0xdfff) {
                goto fail; /* Lone low surrogate. */
            }
            const size_t written = json_encode_utf8(code_point, out + length);
            if (written == 0) {
                goto fail;
            }
            length += written;
            break;
        }
        default:
            goto fail; /* Control character or unknown escape. */
        }
    }
    if (!closed) {
        goto fail;
    }
    out[length] = '\0';
    pw_json_value_t *value = json_new(parser, PW_JSON_STRING);
    if (value == NULL) {
        free(out);
        parser->failed = true;
        return NULL;
    }
    value->string = out;
    return value;
fail:
    free(out);
    parser->failed = true;
    return NULL;
}

static pw_json_value_t *json_parse_number(json_parser_t *parser)
{
    char *next = NULL;
    const double number = strtod(parser->cursor, &next);
    if (next == parser->cursor) {
        parser->failed = true;
        return NULL;
    }
    parser->cursor = next;
    pw_json_value_t *value = json_new(parser, PW_JSON_NUMBER);
    if (value == NULL) {
        parser->failed = true;
        return NULL;
    }
    value->number = number;
    return value;
}

static pw_json_value_t *json_parse_array(json_parser_t *parser, int depth)
{
    if (depth >= PW_JSON_MAX_DEPTH || !json_expect(parser, '[')) {
        parser->failed = true;
        return NULL;
    }
    pw_json_value_t *array = json_new(parser, PW_JSON_ARRAY);
    if (array == NULL) {
        parser->failed = true;
        return NULL;
    }
    size_t capacity = 0;
    json_skip_ws(parser);
    if (parser->cursor < parser->end && *parser->cursor == ']') {
        ++parser->cursor;
        return array;
    }
    for (;;) {
        pw_json_value_t *item = json_parse_value(parser, depth + 1);
        if (item == NULL) {
            goto fail;
        }
        if (array->item_count == capacity) {
            const size_t next_capacity = capacity == 0 ? 4 : capacity * 2;
            pw_json_value_t **grown =
                realloc(array->items, next_capacity * sizeof(*grown));
            if (grown == NULL) {
                json_free_value(item);
                parser->oom = true;
                parser->failed = true;
                goto fail;
            }
            array->items = grown;
            capacity = next_capacity;
        }
        array->items[array->item_count++] = item;
        json_skip_ws(parser);
        if (parser->cursor < parser->end && *parser->cursor == ',') {
            ++parser->cursor;
            continue;
        }
        if (json_expect(parser, ']')) {
            return array;
        }
        goto fail;
    }
fail:
    json_free_value(array);
    return NULL;
}

static pw_json_value_t *json_parse_object(json_parser_t *parser, int depth)
{
    if (depth >= PW_JSON_MAX_DEPTH || !json_expect(parser, '{')) {
        parser->failed = true;
        return NULL;
    }
    pw_json_value_t *object = json_new(parser, PW_JSON_OBJECT);
    if (object == NULL) {
        parser->failed = true;
        return NULL;
    }
    size_t capacity = 0;
    json_skip_ws(parser);
    if (parser->cursor < parser->end && *parser->cursor == '}') {
        ++parser->cursor;
        return object;
    }
    for (;;) {
        json_skip_ws(parser);
        if (parser->cursor >= parser->end || *parser->cursor != '"') {
            parser->failed = true;
            goto fail;
        }
        pw_json_value_t *key_value = json_parse_string(parser);
        if (key_value == NULL) {
            goto fail;
        }
        if (!json_expect(parser, ':')) {
            json_free_value(key_value);
            goto fail;
        }
        pw_json_value_t *value = json_parse_value(parser, depth + 1);
        if (value == NULL) {
            json_free_value(key_value);
            goto fail;
        }
        if (object->member_count == capacity) {
            const size_t next_capacity = capacity == 0 ? 4 : capacity * 2;
            pw_json_member_t *grown =
                realloc(object->members, next_capacity * sizeof(*grown));
            if (grown == NULL) {
                json_free_value(key_value);
                json_free_value(value);
                parser->oom = true;
                parser->failed = true;
                goto fail;
            }
            object->members = grown;
            capacity = next_capacity;
        }
        object->members[object->member_count].key = key_value->string;
        object->members[object->member_count].value = value;
        ++object->member_count;
        free(key_value); /* The string ownership moved into the member. */
        json_skip_ws(parser);
        if (parser->cursor < parser->end && *parser->cursor == ',') {
            ++parser->cursor;
            continue;
        }
        if (json_expect(parser, '}')) {
            return object;
        }
        goto fail;
    }
fail:
    json_free_value(object);
    return NULL;
}

static pw_json_value_t *json_parse_value(json_parser_t *parser, int depth)
{
    if (depth >= PW_JSON_MAX_DEPTH) {
        parser->failed = true;
        return NULL;
    }
    json_skip_ws(parser);
    if (parser->cursor >= parser->end) {
        parser->failed = true;
        return NULL;
    }
    switch (*parser->cursor) {
    case '{':
        return json_parse_object(parser, depth);
    case '[':
        return json_parse_array(parser, depth);
    case '"':
        return json_parse_string(parser);
    case 'n':
        if (json_literal(parser, "null")) {
            return json_new(parser, PW_JSON_NULL);
        }
        return NULL;
    case 't':
        if (json_literal(parser, "true")) {
            pw_json_value_t *value = json_new(parser, PW_JSON_BOOL);
            if (value != NULL) {
                value->boolean = true;
            }
            return value;
        }
        return NULL;
    case 'f':
        if (json_literal(parser, "false")) {
            return json_new(parser, PW_JSON_BOOL);
        }
        return NULL;
    default:
        if (*parser->cursor == '-' || (*parser->cursor >= '0' && *parser->cursor <= '9')) {
            return json_parse_number(parser);
        }
        parser->failed = true;
        return NULL;
    }
}

esp_err_t pw_json_parse(const char *text, pw_json_value_t **out)
{
    if (text == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = NULL;
    json_parser_t parser = {
        .cursor = text, .end = text + strlen(text), .failed = false, .oom = false};
    pw_json_value_t *value = json_parse_value(&parser, 0);
    if (value == NULL || parser.failed) {
        json_free_value(value);
        /* An allocation failure is out-of-memory, not a bad server response
         * (pw_json.h contract: ESP_ERR_NO_MEM on allocation failure). */
        return parser.oom ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_RESPONSE;
    }
    json_skip_ws(&parser);
    if (parser.cursor != parser.end) { /* Trailing content after the value. */
        json_free_value(value);
        return ESP_ERR_INVALID_RESPONSE;
    }
    *out = value;
    return ESP_OK;
}

const pw_json_value_t *pw_json_obj_get(const pw_json_value_t *object, const char *key)
{
    if (object == NULL || object->type != PW_JSON_OBJECT || key == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < object->member_count; ++i) {
        if (strcmp(object->members[i].key, key) == 0) {
            return object->members[i].value;
        }
    }
    return NULL;
}

const pw_json_value_t *pw_json_array_get(const pw_json_value_t *array, size_t index)
{
    if (array == NULL || array->type != PW_JSON_ARRAY || index >= array->item_count) {
        return NULL;
    }
    return array->items[index];
}

size_t pw_json_array_size(const pw_json_value_t *array)
{
    return (array != NULL && array->type == PW_JSON_ARRAY) ? array->item_count : 0;
}

double pw_json_number(const pw_json_value_t *value, double fallback)
{
    return (value != NULL && value->type == PW_JSON_NUMBER) ? value->number : fallback;
}

bool pw_json_bool(const pw_json_value_t *value, bool fallback)
{
    if (value == NULL) {
        return fallback;
    }
    if (value->type == PW_JSON_BOOL) {
        return value->boolean;
    }
    /* Open-Meteo encodes flags such as is_day as 0/1 numbers. */
    if (value->type == PW_JSON_NUMBER) {
        return value->number != 0.0;
    }
    return fallback;
}

const char *pw_json_string(const pw_json_value_t *value, const char *fallback)
{
    return (value != NULL && value->type == PW_JSON_STRING && value->string != NULL)
               ? value->string
               : fallback;
}

bool pw_json_is_object(const pw_json_value_t *value)
{
    return value != NULL && value->type == PW_JSON_OBJECT;
}

bool pw_json_is_array(const pw_json_value_t *value)
{
    return value != NULL && value->type == PW_JSON_ARRAY;
}