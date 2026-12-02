/*
 * DiskSonde 的 JSON-RPC 2.0 / MCP stdio 服务。
 * 2026-12-02 首次实现，通过 MCP 提供本机只读存储诊断。
 */
#define _POSIX_C_SOURCE 200809L
#include "mcp.h"
#include "mcp_json.h"

#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef DISKSONDE_VERSION
#define DISKSONDE_VERSION "0.1.0"
#endif

enum {
    FRAME_LIMIT = MCP_JSON_MAX_BYTES,
    FRAME_TIMEOUT_MS = 30000,
    BATCH_LIMIT = 32,
    BATCH_TIMEOUT_MS = 30000
};

enum frame_status { FRAME_EOF, FRAME_READY, FRAME_INVALID, FRAME_IO_ERROR };
enum session_state { SESSION_NEW, SESSION_INITIALIZING, SESSION_READY };

struct stream {
    char pending[4096];
    size_t offset, size;
};

struct session {
    enum session_state state;
    const char *protocol;
};

struct rpc_id {
    const char *text;
    size_t length;
};

struct reply {
    size_t sent;
    int batch;
};

struct probe_arguments {
    ds_options options;
    char path[PATH_MAX];
    char device[PATH_MAX];
    char kernel_log[PATH_MAX];
};

static const char latest_protocol[] = "2025-11-25";

static const char probe_tool[] =
    "{\"name\":\"disksonde_probe\","
    "\"description\":\"Read local storage identity, health, filesystem usage "
    "and kernel error evidence. Results can include unknown or unavailable evidence.\","
    "\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"
    "\"path\":{\"type\":\"string\",\"minLength\":1,\"default\":\"/\","
        "\"description\":\"Existing local directory whose storage should be checked.\"},"
    "\"device\":{\"type\":\"string\",\"minLength\":1,"
        "\"description\":\"Optional local device node. Otherwise derive it from path.\"},"
    "\"protocol\":{\"type\":\"string\",\"enum\":[\"auto\",\"ata\",\"nvme\",\"emmc\"],"
        "\"default\":\"auto\"},"
    "\"kernel_log\":{\"type\":\"string\",\"minLength\":1,"
        "\"description\":\"Optional saved local kernel log to read instead of the live log.\"},"
    "\"window_seconds\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":86400,\"default\":900},"
    "\"deadline_ms\":{\"type\":\"integer\",\"minimum\":100,\"maximum\":30000,\"default\":3000}}},"
    "\"annotations\":{\"readOnlyHint\":true,\"destructiveHint\":false,"
    "\"idempotentHint\":true,\"openWorldHint\":false}";

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return -1;
    }
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* 空闲时等待客户端。开始接收后，整条消息共用一个读取截止时间。 */
static enum frame_status read_frame(struct stream *stream, char frame[FRAME_LIMIT], size_t *size)
{
    *size = 0;
    int64_t deadline = 0;
    for (size_t steps = 0; steps <= FRAME_LIMIT + 1; ++steps) {
        if (stream->offset == stream->size) {
            int wait_ms = -1;
            if (deadline != 0) {
                const int64_t now = monotonic_ms();
                if (now < 0 || now >= deadline) {
                    return FRAME_INVALID;
                }
                wait_ms = (int)(deadline - now);
            }

            struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
            const int ready = poll(&input, 1, wait_ms);
            if (ready <= 0) {
                return ready == 0 ? FRAME_INVALID : FRAME_IO_ERROR;
            }
            const ssize_t count = read(STDIN_FILENO, stream->pending, sizeof(stream->pending));
            if (count <= 0) {
                if (count < 0) {
                    return FRAME_IO_ERROR;
                }
                return *size == 0 ? FRAME_EOF : FRAME_INVALID;
            }
            stream->offset = 0;
            stream->size = (size_t)count;
        }

        const char *start = stream->pending + stream->offset;
        const size_t remaining = stream->size - stream->offset;
        const char *newline = memchr(start, '\n', remaining);
        const size_t bytes = newline == NULL ? remaining : (size_t)(newline - start);
        if (bytes > FRAME_LIMIT - *size) {
            return FRAME_INVALID;
        }
        memcpy(frame + *size, start, bytes);
        *size += bytes;
        stream->offset += bytes;
        if (newline != NULL) {
            ++stream->offset;
            return FRAME_READY;
        }

        if (deadline == 0) {
            const int64_t now = monotonic_ms();
            if (now < 0) {
                return FRAME_IO_ERROR;
            }
            deadline = now + FRAME_TIMEOUT_MS;
        }
    }
    return FRAME_INVALID;
}

static void write_json_string(const char *text)
{
    (void)fputc('"', stdout);
    for (const unsigned char *byte = (const unsigned char *)text; *byte != '\0'; ++byte) {
        if (*byte == '"' || *byte == '\\') {
            (void)fputc('\\', stdout);
            (void)fputc(*byte, stdout);
        } else if (*byte < 0x20) {
            (void)fprintf(stdout, "\\u%04x", (unsigned)*byte);
        } else {
            (void)fputc(*byte, stdout);
        }
    }
    (void)fputc('"', stdout);
}

static void begin_reply(struct reply *reply, struct rpc_id id)
{
    if (reply->batch) {
        (void)fputc(reply->sent == 0 ? '[' : ',', stdout);
    }
    ++reply->sent;
    (void)fputs("{\"jsonrpc\":\"2.0\",\"id\":", stdout);
    if (id.text == NULL) {
        (void)fputs("null", stdout);
    } else {
        (void)fwrite(id.text, 1, id.length, stdout);
    }
}

static void write_rpc_error(struct reply *reply, struct rpc_id id, int code, const char *message)
{
    begin_reply(reply, id);
    (void)fprintf(stdout, ",\"error\":{\"code\":%d,\"message\":", code);
    write_json_string(message);
    (void)fputs("}}", stdout);
}

static void write_probe_result(struct reply *reply, struct rpc_id id, const char *text,
                               int structured, int is_error)
{
    begin_reply(reply, id);
    (void)fputs(",\"result\":{\"content\":[{\"type\":\"text\",\"text\":", stdout);
    write_json_string(text);
    (void)fputs("}]", stdout);
    if (structured) {
        (void)fputs(",\"structuredContent\":", stdout);
        (void)fputs(text, stdout);
    }
    (void)fprintf(stdout, ",\"isError\":%s}}", is_error ? "true" : "false");
}

static int supports_structured(const struct session *session)
{
    return session->protocol != NULL && strcmp(session->protocol, "2025-06-18") >= 0;
}

static const char *select_protocol(const mcp_json_doc *doc, int version)
{
    static const char *const supported[] = {"2024-11-05", "2025-03-26", "2025-06-18", latest_protocol};
    for (size_t i = 0; i < sizeof(supported) / sizeof(supported[0]); ++i) {
        if (mcp_json_is_string(doc, version, supported[i])) {
            return supported[i];
        }
    }
    return latest_protocol;
}

static void initialize(struct session *session, struct reply *reply, struct rpc_id id,
                       const mcp_json_doc *doc, int params)
{
    if (session->state != SESSION_NEW) {
        write_rpc_error(reply, id, -32600, "Session already initialized");
        return;
    }

    const int version = mcp_json_get(doc, params, "protocolVersion");
    const int capabilities = mcp_json_get(doc, params, "capabilities");
    const int client = mcp_json_get(doc, params, "clientInfo");
    if (mcp_json_typeof(doc, params) != MCP_JSON_OBJECT ||
        mcp_json_typeof(doc, version) != MCP_JSON_STRING ||
        mcp_json_typeof(doc, capabilities) != MCP_JSON_OBJECT ||
        mcp_json_typeof(doc, client) != MCP_JSON_OBJECT ||
        mcp_json_typeof(doc, mcp_json_get(doc, client, "name")) != MCP_JSON_STRING ||
        mcp_json_typeof(doc, mcp_json_get(doc, client, "version")) != MCP_JSON_STRING) {
        write_rpc_error(reply, id, -32602, "Invalid initialize parameters");
        return;
    }

    session->protocol = select_protocol(doc, version);
    session->state = SESSION_INITIALIZING;
    begin_reply(reply, id);
    (void)fprintf(stdout, ",\"result\":{\"protocolVersion\":\"%s\","
                  "\"capabilities\":{\"tools\":{}},\"serverInfo\":"
                  "{\"name\":\"DiskSonde\",\"version\":\"" DISKSONDE_VERSION "\"}}}",
                  session->protocol);
}

static int read_optional_path(const mcp_json_doc *doc, int arguments, const char *key,
                              char *buffer, size_t capacity, const char **value)
{
    const int entry = mcp_json_get(doc, arguments, key);
    if (entry == -1) {
        return 1;
    }
    if (!mcp_json_string(doc, entry, buffer, capacity) || buffer[0] == '\0') {
        return 0;
    }
    *value = buffer;
    return 1;
}

static int read_optional_u32(const mcp_json_doc *doc, int arguments, const char *key,
                             uint32_t minimum, uint32_t maximum, uint32_t *value)
{
    const int entry = mcp_json_get(doc, arguments, key);
    return entry == -1 ||
           (mcp_json_u32(doc, entry, value) && *value >= minimum && *value <= maximum);
}

static const char *read_probe_arguments(const mcp_json_doc *doc, int arguments,
                                        struct probe_arguments *probe)
{
    static const char *const keys[] = {"path", "device", "protocol", "kernel_log",
                                       "window_seconds", "deadline_ms"};
    ds_options_init_v1(&probe->options);
    if (arguments == -1) {
        return NULL;
    }
    if (!mcp_json_has_only(doc, arguments, keys, sizeof(keys) / sizeof(keys[0]))) {
        return "Use only path, device, protocol, kernel_log, window_seconds and deadline_ms";
    }

    if (!read_optional_path(doc, arguments, "path", probe->path, sizeof(probe->path), &probe->options.path) ||
        !read_optional_path(doc, arguments, "device", probe->device, sizeof(probe->device), &probe->options.device) ||
        !read_optional_path(doc, arguments, "kernel_log", probe->kernel_log, sizeof(probe->kernel_log),
                            &probe->options.kernel_log_path)) {
        return "path, device and kernel_log must be nonempty local path strings";
    }

    const int protocol = mcp_json_get(doc, arguments, "protocol");
    if (protocol != -1) {
        if (mcp_json_is_string(doc, protocol, "ata")) {
            probe->options.protocol = DS_PROTOCOL_ATA;
        } else if (mcp_json_is_string(doc, protocol, "nvme")) {
            probe->options.protocol = DS_PROTOCOL_NVME;
        } else if (mcp_json_is_string(doc, protocol, "emmc")) {
            probe->options.protocol = DS_PROTOCOL_EMMC;
        } else if (!mcp_json_is_string(doc, protocol, "auto")) {
            return "protocol must be auto, ata, nvme or emmc";
        }
    }

    if (!read_optional_u32(doc, arguments, "window_seconds", 1, 86400,
                           &probe->options.kernel_window_seconds)) {
        return "window_seconds must be an integer from 1 through 86400";
    }
    if (!read_optional_u32(doc, arguments, "deadline_ms", 100, 30000, &probe->options.deadline_ms)) {
        return "deadline_ms must be an integer from 100 through 30000";
    }
    return NULL;
}

static void call_probe(const struct session *session, struct reply *reply, struct rpc_id id,
                       const mcp_json_doc *doc, int params)
{
    const int tool = mcp_json_get(doc, params, "name");
    const int arguments = mcp_json_get(doc, params, "arguments");
    if (mcp_json_typeof(doc, params) != MCP_JSON_OBJECT ||
        mcp_json_typeof(doc, tool) != MCP_JSON_STRING || arguments < -1 ||
        (arguments != -1 && mcp_json_typeof(doc, arguments) != MCP_JSON_OBJECT)) {
        write_rpc_error(reply, id, -32602, "Invalid tools/call parameters");
        return;
    }
    if (!mcp_json_is_string(doc, tool, "disksonde_probe")) {
        write_rpc_error(reply, id, -32602, "Unknown tool");
        return;
    }

    struct probe_arguments probe;
    const char *invalid = read_probe_arguments(doc, arguments, &probe);
    if (invalid != NULL) {
        write_probe_result(reply, id, invalid, 0, 1);
        return;
    }

    ds_report_v2 report;
    const time_t sampled_at = time(NULL);
    if (ds_probe_v2(&probe.options, &report) != 0) {
        write_probe_result(reply, id, "DiskSonde could not start the probe", 0, 1);
        return;
    }
    char *json = ds_cli_report_json(&report, &probe.options, sampled_at);
    if (json == NULL) {
        write_rpc_error(reply, id, -32603, "Unable to serialize DiskSonde report");
        return;
    }
    write_probe_result(reply, id, json, supports_structured(session), 0);
    free(json);
}

static void handle_request(struct session *session, struct reply *reply, const mcp_json_doc *doc,
                           int message, int can_execute)
{
    const int version = mcp_json_get(doc, message, "jsonrpc");
    const int method = mcp_json_get(doc, message, "method");
    const int request_id = mcp_json_get(doc, message, "id");
    const enum mcp_json_type id_type = mcp_json_typeof(doc, request_id);
    struct rpc_id id = {0};
    if (mcp_json_typeof(doc, message) != MCP_JSON_OBJECT ||
        !mcp_json_is_string(doc, version, "2.0") || mcp_json_typeof(doc, method) != MCP_JSON_STRING ||
        (request_id != -1 && id_type != MCP_JSON_STRING && id_type != MCP_JSON_NUMBER)) {
        write_rpc_error(reply, id, -32600, "Invalid Request");
        return;
    }

    if (request_id == -1) {
        if (session->state == SESSION_INITIALIZING &&
            mcp_json_is_string(doc, method, "notifications/initialized")) {
            session->state = SESSION_READY;
        }
        return;
    }

    id.text = mcp_json_raw(doc, request_id, &id.length);
    if (!can_execute) {
        write_rpc_error(reply, id, -32000, "Batch processing deadline reached");
        return;
    }

    const int params = mcp_json_get(doc, message, "params");
    if (params != -1 && mcp_json_typeof(doc, params) != MCP_JSON_OBJECT) {
        write_rpc_error(reply, id, -32602, "Invalid params");
    } else if (mcp_json_is_string(doc, method, "initialize")) {
        initialize(session, reply, id, doc, params);
    } else if (mcp_json_is_string(doc, method, "ping")) {
        begin_reply(reply, id);
        (void)fputs(",\"result\":{}}", stdout);
    } else if (session->state != SESSION_READY) {
        write_rpc_error(reply, id, -32002, "Server is not initialized");
    } else if (mcp_json_is_string(doc, method, "tools/list")) {
        if (mcp_json_get(doc, params, "cursor") != -1) {
            write_rpc_error(reply, id, -32602, "Unknown cursor");
            return;
        }
        begin_reply(reply, id);
        (void)fputs(",\"result\":{\"tools\":[", stdout);
        (void)fputs(probe_tool, stdout);
        if (supports_structured(session)) {
            (void)fputs(",\"outputSchema\":{\"type\":\"object\"}", stdout);
        }
        (void)fputs("}]}}", stdout);
    } else if (mcp_json_is_string(doc, method, "tools/call")) {
        call_probe(session, reply, id, doc, params);
    } else {
        write_rpc_error(reply, id, -32601, "Method not found");
    }
}

static void handle_batch(struct session *session, struct reply *reply, const mcp_json_doc *doc)
{
    int entries[BATCH_LIMIT];
    size_t count = 0;
    int entry = mcp_json_first(doc, 0);
    for (; count < BATCH_LIMIT && entry >= 0; entry = mcp_json_next(doc, 0, entry)) {
        entries[count++] = entry;
    }

    if (count == 0 || entry >= 0) {
        write_rpc_error(reply, (struct rpc_id){0}, -32600, "Invalid or oversized batch");
        return;
    }
    reply->batch = 1;
    const int64_t start = monotonic_ms();
    for (size_t i = 0; i < count; ++i) {
        const int64_t now = monotonic_ms();
        const int can_execute = start >= 0 && now >= start && now - start < BATCH_TIMEOUT_MS;
        handle_request(session, reply, doc, entries[i], can_execute);
    }
}

static void handle_frame(struct session *session, struct reply *reply, const char *frame, size_t size)
{
    mcp_json_doc doc;
    if (!mcp_json_parse(&doc, frame, size)) {
        write_rpc_error(reply, (struct rpc_id){0}, -32700, "Parse error");
    } else if (mcp_json_typeof(&doc, 0) != MCP_JSON_ARRAY) {
        handle_request(session, reply, &doc, 0, 1);
    } else if (session->protocol != NULL && strcmp(session->protocol, "2025-03-26") == 0) {
        handle_batch(session, reply, &doc);
    } else {
        write_rpc_error(reply, (struct rpc_id){0}, -32600, "Batch is unavailable in this protocol version");
    }
}

/* stdio 连接随客户端退出。单条请求、分帧和批处理都设独立上限。 */
int ds_mcp_serve(void)
{
    struct stream stream = {0};
    struct session session = {0};
    char frame[FRAME_LIMIT];
    for (;;) {
        size_t size;
        const enum frame_status status = read_frame(&stream, frame, &size);
        if (status == FRAME_EOF) {
            return 0;
        }
        if (status == FRAME_IO_ERROR) {
            return 1;
        }

        struct reply reply = {0};
        if (status == FRAME_INVALID) {
            write_rpc_error(&reply, (struct rpc_id){0}, -32700, "Invalid stdio frame");
        } else {
            handle_frame(&session, &reply, frame, size);
        }

        if (reply.sent != 0) {
            if (reply.batch) {
                (void)fputc(']', stdout);
            }
            (void)fputc('\n', stdout);
            if (fflush(stdout) == EOF || ferror(stdout)) {
                return 1;
            }
        }
        if (status == FRAME_INVALID) {
            return 1;
        }
    }
}
