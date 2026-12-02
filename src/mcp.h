/*
 * DiskSonde 的 MCP stdio 入口与 CLI JSON 报告格式化接口。
 * 2026-12-02 首次实现，MCP 和 CLI 共用同一个诊断对象。
 */
#ifndef DISKSONDE_MCP_H
#define DISKSONDE_MCP_H

#include "disksonde.h"

#include <time.h>

/* 返回标准进程退出码。 */
int ds_mcp_serve(void);

/* 返回调用方负责释放的单行 JSON 字符串，失败返回 NULL。 */
char *ds_cli_report_json(const ds_report_v2 *report, const ds_options *options, time_t sampled_at);

#endif
