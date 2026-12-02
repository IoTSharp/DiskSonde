/*
 * DiskSonde MCP stdio 用的有界 JSON 解析接口。
 * 2026-12-02 新增无外部依赖的 JSON 拆解和参数读取。
 */
#ifndef DISKSONDE_MCP_JSON_H
#define DISKSONDE_MCP_JSON_H

#include <stddef.h>
#include <stdint.h>

enum mcp_json_type {
    MCP_JSON_MISSING,
    MCP_JSON_NULL,
    MCP_JSON_BOOL,
    MCP_JSON_NUMBER,
    MCP_JSON_STRING,
    MCP_JSON_ARRAY,
    MCP_JSON_OBJECT
};

enum { MCP_JSON_MAX_BYTES = 32768, MCP_JSON_MAX_TOKENS = 1024 };

typedef struct mcp_json_token {
    uint16_t start;
    uint16_t end;
    int next;
    enum mcp_json_type type;
} mcp_json_token;

typedef struct mcp_json_doc {
    const char *text;
    int count;
    mcp_json_token tokens[MCP_JSON_MAX_TOKENS];
} mcp_json_doc;

/* 文档引用调用方输入缓冲区，解析成功时根 token 的索引为零。 */
int mcp_json_parse(mcp_json_doc *doc, const char *text, size_t length);
enum mcp_json_type mcp_json_typeof(const mcp_json_doc *doc, int index);
/* 字段不存在返回 -1，字段名重复返回 -2。转义后相同的字段名视为重复。 */
int mcp_json_get(const mcp_json_doc *doc, int object, const char *name);
int mcp_json_has_only(const mcp_json_doc *doc, int object, const char *const *names, size_t count);
int mcp_json_first(const mcp_json_doc *doc, int array);
int mcp_json_next(const mcp_json_doc *doc, int array, int index);
/* 原始切片保留 JSON 引号及转义，以便精确回写请求 ID。 */
const char *mcp_json_raw(const mcp_json_doc *doc, int index, size_t *length);
int mcp_json_is_string(const mcp_json_doc *doc, int index, const char *expected);
/* C 字符串参数拒绝包含 U+0000 的 JSON 字符串。 */
int mcp_json_string(const mcp_json_doc *doc, int index, char *output, size_t capacity);
int mcp_json_u32(const mcp_json_doc *doc, int index, uint32_t *value);

#endif
