/*
 * DiskSonde MCP stdio 的 JSON 解析与原始字节切片。
 * 2026-12-02 新增严格 UTF-8 校验、有限层级和无分配的 token 数组。
 */
#include "mcp_json.h"

#include <string.h>

enum { MAX_DEPTH = 32 };

typedef struct parser {
    mcp_json_doc *doc;
    const unsigned char *cursor;
    const unsigned char *end;
} parser;

static int digit(unsigned char byte)
{
    return byte >= '0' && byte <= '9';
}

static int hex_digit(unsigned char byte)
{
    if (digit(byte)) {
        return byte - '0';
    }
    if (byte >= 'a' && byte <= 'f') {
        return byte - 'a' + 10;
    }
    if (byte >= 'A' && byte <= 'F') {
        return byte - 'A' + 10;
    }
    return -1;
}

static int utf16_unit(const unsigned char **cursor, const unsigned char *end, uint32_t *unit)
{
    if (end - *cursor < 4) {
        return 0;
    }
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        const int digit_value = hex_digit((*cursor)[i]);
        if (digit_value < 0) {
            return 0;
        }
        value = (value << 4) | (uint32_t)digit_value;
    }
    *unit = value;
    *cursor += 4;
    return 1;
}

static int unicode_escape(const unsigned char **cursor, const unsigned char *end, uint32_t *code)
{
    uint32_t first;
    if (!utf16_unit(cursor, end, &first)) {
        return 0;
    }
    if (first >= 0xd800 && first <= 0xdbff) {
        uint32_t second;
        if (end - *cursor < 2 || (*cursor)[0] != '\\' || (*cursor)[1] != 'u') {
            return 0;
        }
        *cursor += 2;
        if (!utf16_unit(cursor, end, &second) || second < 0xdc00 || second > 0xdfff) {
            return 0;
        }
        first = 0x10000 + ((first - 0xd800) << 10) + (second - 0xdc00);
    } else if (first >= 0xdc00 && first <= 0xdfff) {
        return 0;
    }
    *code = first;
    return 1;
}

static int utf8_tail(unsigned char first, const unsigned char **cursor,
                     const unsigned char *end, uint32_t *code)
{
    unsigned remaining;
    uint32_t value;
    uint32_t minimum;
    if (first >= 0xc2 && first <= 0xdf) {
        remaining = 1;
        value = first & 0x1f;
        minimum = 0x80;
    } else if (first >= 0xe0 && first <= 0xef) {
        remaining = 2;
        value = first & 0x0f;
        minimum = 0x800;
    } else if (first >= 0xf0 && first <= 0xf4) {
        remaining = 3;
        value = first & 0x07;
        minimum = 0x10000;
    } else {
        return 0;
    }

    if ((size_t)(end - *cursor) < remaining) {
        return 0;
    }
    for (unsigned i = 0; i < remaining; ++i) {
        const unsigned char byte = *(*cursor)++;
        if ((byte & 0xc0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (byte & 0x3f);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) {
        return 0;
    }
    *code = value;
    return 1;
}

static int string_code(const unsigned char **cursor, const unsigned char *end, uint32_t *code)
{
    const unsigned char byte = *(*cursor)++;
    if (byte == '\\') {
        if (*cursor == end) {
            return 0;
        }
        switch (*(*cursor)++) {
        case '"': *code = '"'; break;
        case '\\': *code = '\\'; break;
        case '/': *code = '/'; break;
        case 'b': *code = '\b'; break;
        case 'f': *code = '\f'; break;
        case 'n': *code = '\n'; break;
        case 'r': *code = '\r'; break;
        case 't': *code = '\t'; break;
        case 'u': return unicode_escape(cursor, end, code);
        default: return 0;
        }
    } else if (byte >= 0x80) {
        return utf8_tail(byte, cursor, end, code);
    } else if (byte >= 0x20 && byte != '"') {
        *code = byte;
    } else {
        return 0;
    }
    return 1;
}

static size_t encode_utf8(uint32_t code, unsigned char output[4])
{
    if (code < 0x80) {
        output[0] = (unsigned char)code;
        return 1;
    }
    if (code < 0x800) {
        output[0] = (unsigned char)(0xc0 | (code >> 6));
        output[1] = (unsigned char)(0x80 | (code & 0x3f));
        return 2;
    }
    if (code < 0x10000) {
        output[0] = (unsigned char)(0xe0 | (code >> 12));
        output[1] = (unsigned char)(0x80 | ((code >> 6) & 0x3f));
        output[2] = (unsigned char)(0x80 | (code & 0x3f));
        return 3;
    }
    output[0] = (unsigned char)(0xf0 | (code >> 18));
    output[1] = (unsigned char)(0x80 | ((code >> 12) & 0x3f));
    output[2] = (unsigned char)(0x80 | ((code >> 6) & 0x3f));
    output[3] = (unsigned char)(0x80 | (code & 0x3f));
    return 4;
}

static int parse_string(parser *input)
{
    ++input->cursor;
    while (input->cursor < input->end) {
        if (*input->cursor == '"') {
            ++input->cursor;
            return 1;
        }
        uint32_t ignored;
        if (!string_code(&input->cursor, input->end, &ignored)) {
            return 0;
        }
    }
    return 0;
}

static void skip_space(parser *input)
{
    while (input->cursor < input->end) {
        const unsigned char byte = *input->cursor;
        if (byte != ' ' && byte != '\r' && byte != '\n' && byte != '\t') {
            break;
        }
        ++input->cursor;
    }
}

static int consume(parser *input, unsigned char expected)
{
    if (input->cursor < input->end && *input->cursor == expected) {
        ++input->cursor;
        return 1;
    }
    return 0;
}

static int literal(parser *input, const char *value)
{
    const size_t length = strlen(value);
    if ((size_t)(input->end - input->cursor) >= length &&
        memcmp(input->cursor, value, length) == 0) {
        input->cursor += length;
        return 1;
    }
    return 0;
}

static int digits(parser *input)
{
    const unsigned char *start = input->cursor;
    while (input->cursor < input->end && digit(*input->cursor)) {
        ++input->cursor;
    }
    return start != input->cursor;
}

static int parse_number(parser *input)
{
    (void)consume(input, '-');
    if (!consume(input, '0') && !digits(input)) {
        return 0;
    }
    if (consume(input, '.') && !digits(input)) {
        return 0;
    }
    if (consume(input, 'e') || consume(input, 'E')) {
        if (!consume(input, '+')) {
            (void)consume(input, '-');
        }
        if (!digits(input)) {
            return 0;
        }
    }
    return 1;
}

static int parse_value(parser *input, unsigned depth);

static int parse_compound(parser *input, unsigned depth, int object)
{
    const unsigned char end = object ? '}' : ']';
    ++input->cursor;
    skip_space(input);
    if (consume(input, end)) {
        return 1;
    }

    for (int item = 0; item < MCP_JSON_MAX_TOKENS; ++item) {
        if (object) {
            if (input->cursor == input->end || *input->cursor != '"' ||
                !parse_value(input, depth + 1)) {
                return 0;
            }
            skip_space(input);
            if (!consume(input, ':')) {
                return 0;
            }
        }

        if (!parse_value(input, depth + 1)) {
            return 0;
        }
        skip_space(input);
        if (consume(input, end)) {
            return 1;
        }
        if (!consume(input, ',')) {
            return 0;
        }
        skip_space(input);
    }
    return 0;
}

/* 每个 token 的 next 跳过整个子树，提供直接对象字段和数组项遍历。 */
static int parse_value(parser *input, unsigned depth)
{
    skip_space(input);
    if (depth > MAX_DEPTH || input->cursor == input->end ||
        input->doc->count == MCP_JSON_MAX_TOKENS) {
        return 0;
    }

    const unsigned char *text = (const unsigned char *)input->doc->text;
    mcp_json_token *token = &input->doc->tokens[input->doc->count++];
    token->start = (uint16_t)(input->cursor - text);
    int success;
    switch (*input->cursor) {
    case '{':
        token->type = MCP_JSON_OBJECT;
        success = parse_compound(input, depth, 1);
        break;
    case '[':
        token->type = MCP_JSON_ARRAY;
        success = parse_compound(input, depth, 0);
        break;
    case '"':
        token->type = MCP_JSON_STRING;
        success = parse_string(input);
        break;
    case 'n':
        token->type = MCP_JSON_NULL;
        success = literal(input, "null");
        break;
    case 't':
    case 'f':
        token->type = MCP_JSON_BOOL;
        success = literal(input, *input->cursor == 't' ? "true" : "false");
        break;
    default:
        token->type = MCP_JSON_NUMBER;
        success = parse_number(input);
        break;
    }
    token->end = (uint16_t)(input->cursor - text);
    token->next = input->doc->count;
    return success;
}

int mcp_json_parse(mcp_json_doc *doc, const char *text, size_t length)
{
    doc->text = text;
    doc->count = 0;
    if (length > MCP_JSON_MAX_BYTES) {
        return 0;
    }
    const unsigned char *start = (const unsigned char *)text;
    parser input = {.doc = doc, .cursor = start, .end = start + length};
    const int success = parse_value(&input, 1);
    skip_space(&input);
    if (!success || input.cursor != input.end) {
        doc->count = 0;
        return 0;
    }
    return 1;
}

enum mcp_json_type mcp_json_typeof(const mcp_json_doc *doc, int index)
{
    return index >= 0 && index < doc->count ? doc->tokens[index].type : MCP_JSON_MISSING;
}

const char *mcp_json_raw(const mcp_json_doc *doc, int index, size_t *length)
{
    if (mcp_json_typeof(doc, index) == MCP_JSON_MISSING) {
        *length = 0;
        return NULL;
    }
    const mcp_json_token *token = &doc->tokens[index];
    *length = token->end - token->start;
    return doc->text + token->start;
}

int mcp_json_is_string(const mcp_json_doc *doc, int index, const char *expected)
{
    if (mcp_json_typeof(doc, index) != MCP_JSON_STRING) {
        return 0;
    }
    const mcp_json_token *token = &doc->tokens[index];
    const unsigned char *cursor = (const unsigned char *)doc->text + token->start + 1;
    const unsigned char *end = (const unsigned char *)doc->text + token->end - 1;
    size_t remaining = strlen(expected);
    while (cursor < end) {
        uint32_t code;
        unsigned char bytes[4];
        if (!string_code(&cursor, end, &code)) {
            return 0;
        }
        const size_t width = encode_utf8(code, bytes);
        if (width > remaining || memcmp(expected, bytes, width) != 0) {
            return 0;
        }
        expected += width;
        remaining -= width;
    }
    return remaining == 0;
}

int mcp_json_string(const mcp_json_doc *doc, int index, char *output, size_t capacity)
{
    if (capacity == 0) {
        return 0;
    }
    output[0] = '\0';
    if (mcp_json_typeof(doc, index) != MCP_JSON_STRING) {
        return 0;
    }
    const mcp_json_token *token = &doc->tokens[index];
    const unsigned char *cursor = (const unsigned char *)doc->text + token->start + 1;
    const unsigned char *end = (const unsigned char *)doc->text + token->end - 1;
    size_t used = 0;
    while (cursor < end) {
        uint32_t code;
        unsigned char bytes[4];
        if (!string_code(&cursor, end, &code) || code == 0) {
            output[0] = '\0';
            return 0;
        }
        const size_t width = encode_utf8(code, bytes);
        if (width >= capacity - used) {
            output[0] = '\0';
            return 0;
        }
        memcpy(output + used, bytes, width);
        used += width;
    }
    output[used] = '\0';
    return 1;
}

int mcp_json_get(const mcp_json_doc *doc, int object, const char *name)
{
    if (mcp_json_typeof(doc, object) != MCP_JSON_OBJECT) {
        return -1;
    }
    int match = -1;
    for (int key = object + 1; key < doc->tokens[object].next;
         key = doc->tokens[key + 1].next) {
        if (mcp_json_is_string(doc, key, name)) {
            if (match != -1) {
                return -2;
            }
            match = key + 1;
        }
    }
    return match;
}

int mcp_json_has_only(const mcp_json_doc *doc, int object, const char *const *names, size_t count)
{
    if (mcp_json_typeof(doc, object) != MCP_JSON_OBJECT) {
        return 0;
    }
    for (int key = object + 1; key < doc->tokens[object].next;
         key = doc->tokens[key + 1].next) {
        size_t field;
        for (field = 0; field < count; ++field) {
            if (mcp_json_is_string(doc, key, names[field])) {
                break;
            }
        }
        if (field == count || mcp_json_get(doc, object, names[field]) != key + 1) {
            return 0;
        }
    }
    return 1;
}

int mcp_json_first(const mcp_json_doc *doc, int array)
{
    if (mcp_json_typeof(doc, array) == MCP_JSON_ARRAY && array + 1 < doc->tokens[array].next) {
        return array + 1;
    }
    return -1;
}

int mcp_json_next(const mcp_json_doc *doc, int array, int index)
{
    if (mcp_json_typeof(doc, array) != MCP_JSON_ARRAY ||
        index <= array || index >= doc->tokens[array].next) {
        return -1;
    }
    const int next = doc->tokens[index].next;
    return next < doc->tokens[array].next ? next : -1;
}

int mcp_json_u32(const mcp_json_doc *doc, int index, uint32_t *value)
{
    if (mcp_json_typeof(doc, index) != MCP_JSON_NUMBER) {
        return 0;
    }
    size_t length;
    const char *raw = mcp_json_raw(doc, index, &length);
    uint32_t parsed = 0;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char byte = (unsigned char)raw[i];
        if (!digit(byte)) {
            return 0;
        }
        const uint32_t digit_value = (uint32_t)(byte - '0');
        if (parsed > (UINT32_MAX - digit_value) / 10) {
            return 0;
        }
        parsed = parsed * 10 + digit_value;
    }
    *value = parsed;
    return 1;
}
