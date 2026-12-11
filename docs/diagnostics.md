# 排查与接入

## X02 如何形成诊断

1. 用业务路径定位文件系统，核对文件系统是否只读，检查剩余空间和 inode。对收费数据，应传入实际数据目录，例如 `/EMRC-ETC/DATA`。
2. 用 Linux 内核日志对齐 SATA `BadCRC`、握手失败和链路重置。正常建链、`errors=remount-ro` 挂载选项、内核只读保护文字均不作为故障。
3. 用目标盘 SMART 核对 CRC、速率和介质信号。ATA 属性 199 是累计 CRC，复查时比较增长量。Samsung SSD 的属性 179/183 描述备用块和运行时坏块。同一批重映射可反映在多个字段，不能求和。SMART 总体状态通过可以与历史故障计数同时存在。
4. 保留各来源的证据范围。整个主机的内核事件需结合现场设备映射和时间核对。SMART 不可用或读取失败通过独立状态和 errno 返回。采集采用读取接口，权限不足或未识别属性会在结果中体现。
5. 首次盘故障排查可按操作系统软件源安装 `smartmontools` 做对照。在 Ubuntu 16.04 i386 上，已知包为 `6.4+svn4214-1`。原镜像不可用时使用 Ubuntu 官方归档，核对本机 APT 索引的 SHA-256。安装时避免让配套 `smartd` 意外启动或持久启用。实盘只读对照示例为 `smartctl -i -H -A -l error -l sataphy /dev/sda`。DiskSonde 启动采集无需安装该包。

## 接入车道启动

应用包含 [disksonde.h](../include/disksonde.h) 并链接 `libdisksonde.so.1`。初始化 `ds_options_init_v1`，设置实际业务数据路径，由启动后台线程调用 `ds_probe_v1`。将 `ds_report.severity` 和 `findings` 交给界面，使用 `ds_finding_message_zh_v1` 取得中文 UTF-8 提示。进程使用 GBK 界面时，在界面边界做一次转码。

```c
#include <disksonde.h>

int check_startup_storage(ds_report *report)
{
    ds_options options;
    ds_options_init_v1(&options);
    options.path = "/EMRC-ETC/DATA";
    return ds_probe_v1(&options, report);
}
```

默认 3000 ms 用于日志扫描和硬件命令预算，设备故障恢复或阻塞在内核的 I/O 可能超出预算。调用应在工作线程，启动 UI 单独等待有限时长。避免连续启动多个阻塞探测。监测结果用于提示，业务停收和下班条件由车道既有状态机决定。

应用需要 eMMC 证据时使用 `ds_report_v2`、`ds_probe_v2` 和 `ds_finding_message_zh_v2`。初始化选项仍用 `ds_options_init_v1`。旧二进制可以继续调用原 v1 符号。 [eMMC 字段、等级和命令](emmc.md)

| 等级 | 判定 |
| --- | --- |
| 严重 | 目标存储只读、空间或 inode 耗尽、内核记录到块设备或文件系统错误，或 SMART 健康告警 |
| 警告 | 空间或 inode 偏低、传输/重置告警、CRC 或介质历史证据 |
| 未能确认 | 无已知告警，但部分来源无权读取、无法识别或扫描不完整 |
| 正常 | 各核心来源可读，未发现触发项 |

Linux `SG_IO`、NVMe 管理 ioctl 和 MMC ioctl 是内置采集入口。盘体命令限于识别和状态读取，包括 eMMC SEND_EXT_CSD。保存日志回放最多扫描首 4 MiB 或 32,768 条，可传入清洗后的小文件进行调查。ATA 字段为原始值，无法识别的厂商字段不用于判定。USB/SAT、RAID 和不同型号的真实硬件支持度取决于驱动与桥接器。

## LaneBoss 定时采集

`--run-bounded SECONDS GRACE -- COMMAND [ARG...]` 在独立进程组启动命令。达到超时后发送 SIGTERM，宽限期结束后发送 SIGKILL。超时退出码为 `124`，启动失败返回 `125` 或 `127`。如果进程阻塞在不可中断的内核调用中，它会继续持有继承的文件锁，直到内核允许其退出。车道安装与探测使用此入口。

发布版的 `--lane-http duty` 查询本机 LaneApp 值班接口。`--lane-http check REPORT_CONF` 验证上报入口，`--lane-http upload REPORT_CONF` 从标准输入读取报告并返回 HTTP 状态码。配置文件依次保存 HTTPS 地址、车道令牌和可选 CA 文件路径，每项独占一行。HTTPS 上报校验证书链与地址，优先使用下发的 CA。

`scripts/build-static-http.sh` 从已核对 SHA-256 的源码归档生成三份静态库，将工作目录下的 `prefix` 传给 CMake 的 `DISKSONDE_HTTP_PREFIX` 即可生成带 HTTP 功能的静态 CLI。发布流程为 ARMv7、i386 和 x86_64 执行同一构建脚本。

`disksonde --lane-off-duty` 从标准输入读取 LaneApp `POST /api/status` 的响应。JSON 中 `code` 必须为数字 `0`，`data.loginStatus` 必须为字符串 `"0"`。字段重复、数据缺失、无效 JSON 和在班均返回 `1`，该命令只解析状态。LaneBoss 安装的调度脚本采集前查询两次，成功后调用普通只读 JSON 探测，经 HTTPS 上报。

## MCP 接入

`disksonde --mcp` 启动只读 stdio 服务。客户端完成 MCP 初始化后，通过 `tools/list` 发现 `disksonde_probe`。调用与 CLI 使用同一套 Linux 采集权限。

| 工具参数 | CLI 对应项 | 默认值 |
| --- | --- | --- |
| `path` | `--path` | `/` |
| `device` | `--device` | 根据挂载定位 |
| `protocol` | `--protocol` | `auto`，另接受 `ata`、`nvme`、`emmc` |
| `kernel_log` | `--kernel-log` | 实时 `/dev/kmsg` |
| `window_seconds` | `--window-seconds` | 900，允许 1 至 86400 |
| `deadline_ms` | `--deadline-ms` | 3000，允许 100 至 30000 |

工具结果包含与 `--format json` 相同的诊断报告。支持结构化结果的协议版本提供 `structuredContent`，各支持版本均提供含 JSON 的文本结果。`critical`、`warning` 和 `unknown` 是诊断等级。无效参数等调用错误用 `isError` 或 JSON-RPC 错误表示。

可在客户端配置中使用以下 Codex TOML。

```toml
[mcp_servers.disksonde]
command = "/opt/disksonde/disksonde"
args = ["--mcp"]
```

`disksonde --help` 按 `LC_ALL`、`LC_MESSAGES`、`LANG` 的顺序选择帮助语言。中文区域显示中文，其他区域回退为英文。`--lang zh` 或 `--lang en` 显式覆盖。`--help-ai` 直接显示 AI 调用与判读说明。 [Codex MCP 配置说明](https://developers.openai.com/codex/mcp) · [eMMC JSON 字段](emmc.md#json-和-c-接口)
