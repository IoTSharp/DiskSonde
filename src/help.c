/* Embedded help keeps the static executable usable without external manuals. */
#include "help.h"

#include <stdlib.h>
#include <string.h>

static const char command_line[] =
    "  disksonde [--path PATH] [--device DEV] [--protocol auto|ata|nvme|emmc]\n"
    "            [--kernel-log FILE] [--window-seconds N] [--deadline-ms N]\n"
    "            [--format text|json]\n"
    "  disksonde --help|-h|--help-ai [--lang auto|zh|en]\n"
    "  disksonde --mcp\n"
    "  disksonde --lane-off-duty < lane-status.json\n"
    "  disksonde --run-bounded SECONDS GRACE -- COMMAND [ARG...]\n"
#ifdef DISKSONDE_LANE_HTTP
    "  disksonde --lane-http available|duty\n"
    "  disksonde --lane-http check|upload REPORT_CONF\n"
#endif
    ;

static const char manual_en[] =
    "\nOptions\n"
    "  --path PATH          Business data path. Defaults to /.\n"
    "  --device DEV         Explicit disk or partition. Defaults to the disk\n"
    "                       backing the path. Direct partitions resolve to the\n"
    "                       parent disk. Confirm the device for RAID or dm setups.\n"
    "  --protocol MODE      auto (default), ata, nvme, or emmc. eMMC probing\n"
    "                       requires Linux sysfs to identify the card as MMC.\n"
    "  --kernel-log FILE    Replay a saved log from its beginning. Defaults to\n"
    "                       live /dev/kmsg. File scans read at most 4 MiB or\n"
    "                       32768 records and can stop sooner at the budget.\n"
    "  --window-seconds N   Live kernel lookback, 1 to 86400. Defaults to 900.\n"
    "  --deadline-ms N      Collection budget, 100 to 30000. Defaults to 3000.\n"
    "                       Kernel-managed operations may outlast this budget.\n"
    "  --format MODE        text (default) or json. JSON is one UTF-8 line.\n"
    "  --help, -h           Print this manual.\n"
    "  --help-ai            Print instructions for agents and MCP clients.\n"
    "  --lang MODE          Help language only. auto checks LC_ALL, LC_MESSAGES,\n"
    "                       then LANG. Use zh or en to select explicitly.\n"
    "  --mcp                Serve the read-only probe over MCP stdio.\n"
    "  --lane-off-duty      Validate LaneApp status JSON. Exit 0 only when off duty.\n"
    "  --run-bounded        Run a child process in its own group with a bounded timeout.\n"
    "\nExamples\n"
    "  disksonde --path /EMRC-ETC/DATA\n"
    "  disksonde --path /EMRC-ETC/DATA --protocol emmc --format json\n"
    "  disksonde --path /EMRC-ETC/DATA --kernel-log ./saved-kernel.log\n"
    "  disksonde --help-ai --lang en\n"
    "\nExit codes\n"
    "  0 OK  |  1 warning  |  2 critical  |  3 unknown  |  64 invalid arguments\n"
    "\nEvidence\n"
    "  Filesystem data describes the mount containing --path. Disk geometry and\n"
    "  identity describe the selected device. The kernel section covers the host.\n"
    "  emmc.log counts lines attributed to the selected MMC device or host.\n"
    "  A truncated or unreadable log limits what can be concluded from zero counts.\n"
    "  ATA/NVMe health and live kernel logs may require additional permissions.\n"
    "  For eMMC, a live EXT_CSD read typically uses CAP_SYS_RAWIO. The report\n"
    "  records the source when sysfs cache or existing debugfs is used instead.\n";

static const char manual_zh[] =
    "\n选项\n"
    "  --path PATH          业务数据路径，默认 /。\n"
    "  --device DEV         指定磁盘或分区，默认从路径定位盘体。直接分区会解析到父盘。\n"
    "                       RAID 或 device-mapper 场景须确认实际盘体。\n"
    "  --protocol MODE      auto（默认）、ata、nvme 或 emmc。eMMC 寄存器仅在\n"
    "                       Linux sysfs 确认为 MMC 后读取。\n"
    "  --kernel-log FILE    从文件开头回放已保存的内核日志。默认读 /dev/kmsg。\n"
    "                       文件最多扫描 4 MiB 或 32768 条，也受采集预算约束。\n"
    "  --window-seconds N   实时内核日志回看 1 至 86400 秒，默认 900 秒。\n"
    "  --deadline-ms N      采集预算 100 至 30000 毫秒，默认 3000 毫秒。\n"
    "                       由内核处理的设备命令可能超过该预算。\n"
    "  --format MODE        text（默认）或 json。JSON 输出一行 UTF-8 文本。\n"
    "  --help, -h           显示完整手册。\n"
    "  --help-ai            显示 AI 和 MCP 客户端接入说明。\n"
    "  --lang MODE          仅控制帮助语言。auto 按 LC_ALL、LC_MESSAGES、LANG\n"
    "                       顺序判断，zh 和 en 显式选择对应语言。\n"
    "  --mcp                通过 MCP 标准输入输出提供只读探测。\n"
    "  --lane-off-duty      校验 LaneApp 状态 JSON，仅明确下班时返回 0。\n"
    "  --run-bounded        在独立进程组内限时运行子进程，超时后终止。\n"
    "\n示例\n"
    "  disksonde --path /EMRC-ETC/DATA\n"
    "  disksonde --path /EMRC-ETC/DATA --protocol emmc --format json\n"
    "  disksonde --path /EMRC-ETC/DATA --kernel-log ./saved-kernel.log\n"
    "  disksonde --help-ai --lang zh\n"
    "\n退出码\n"
    "  0 正常  |  1 警告  |  2 严重  |  3 未能确认  |  64 参数错误\n"
    "\n证据\n"
    "  文件系统对应 --path 所在挂载。盘体容量与识别信息对应选定设备。\n"
    "  kernel 覆盖全机。emmc.log 仅计选定盘体、分区或主控的日志行。\n"
    "  日志被截断或不可读时，零值只能覆盖实际读到的范围。\n"
    "  ATA/NVMe 健康信息和实时内核日志可能需要额外权限。eMMC 实时读\n"
    "  EXT_CSD 通常需要 CAP_SYS_RAWIO。报告标注 sysfs 缓存或现有 debugfs 等来源。\n";

static const char ai_en[] =
    "\nAgent workflow\n"
    "  1. Run a snapshot on the Linux host that holds the business data.\n"
    "     disksonde --path /EMRC-ETC/DATA --format json --deadline-ms 3000\n"
    "     Provide --device only when the target disk is known. Keep the JSON\n"
    "     report for exit codes 0 through 3. Exit 64 indicates invalid arguments.\n"
    "  2. Check schema_version (2), sampled_at_utc, severity and findings. Report\n"
    "     the device, filesystem and scoped events with their evidence states.\n"
    "     Check errno and kernel.truncated for incomplete evidence. JSON null\n"
    "     is unavailable. Zero is an observed count or a register encoding.\n"
    "  3. Interpret eMMC wear, spare blocks and I/O independently. A/B raw 0x00\n"
    "     is undefined. 0x01 through 0x0A are 10% wear bands. 0x0B exceeds the\n"
    "     estimated life. PRE_EOL 0x01 is normal, 0x02 is warning and 0x03 is\n"
    "     urgent. Use emmc.log for target I/O, CRC, timeout and reset events.\n"
    "     Kernel log counts refer to the observed window. Block statistics\n"
    "     measure host I/O. Manufacturer-specific bad blocks, physical erase\n"
    "     cycles and days remaining require separate evidence.\n"
    "\nMCP stdio\n"
    "  Start disksonde --mcp on the Linux host to be probed. In an MCP client,\n"
    "  set the executable to the full path to disksonde and args to [\"--mcp\"].\n"
    "  Call disksonde_probe with {\"path\":\"/EMRC-ETC/DATA\",\"deadline_ms\":3000}.\n"
    "  Optional arguments are path, device, protocol, kernel_log, window_seconds\n"
    "  and deadline_ms. They use the same defaults and ranges as the CLI flags.\n"
    "  Read structuredContent for the same report as --format json. Text content\n"
    "  contains the JSON report for clients without structured result support.\n";

static const char ai_zh[] =
    "\nAI 使用流程\n"
    "  1. 在承载业务数据的 Linux 主机上采集一次快照。\n"
    "     disksonde --path /EMRC-ETC/DATA --format json --deadline-ms 3000\n"
    "     已确认目标盘时可以传 --device。退出码 0 至 3 都有诊断报告，\n"
    "     64 表示参数错误。\n"
    "  2. 核对 schema_version（2）、sampled_at_utc、severity 和 findings。\n"
    "     记录设备、文件系统和目标存储事件及其证据状态。errno 和\n"
    "     kernel.truncated 可说明缺项。JSON null 表示不可用，0 表示\n"
    "     实际读取的零计数或寄存器编码。\n"
    "  3. 分别判断 eMMC 磨损、备用块与 I/O 故障。A/B 原值 0x00 未定义，\n"
    "     0x01 至 0x0A 每档 10%，0x0B 超过预计寿命。PRE_EOL 的 0x01、0x02、\n"
    "     0x03 分别为正常、警告和紧急。通过 emmc.log 核对目标 I/O、CRC、\n"
    "     超时与复位。日志计数按读取窗口统计，块层计数反映主机 I/O。\n"
    "     厂商坏块、物理擦写次数和剩余天数需要独立证据。\n"
    "\nMCP 标准输入输出\n"
    "  在待检查的 Linux 主机上运行 disksonde --mcp。MCP 客户端的命令\n"
    "  使用 disksonde 的绝对路径，参数设为 [\"--mcp\"]。\n"
    "  调用 disksonde_probe，示例 {\"path\":\"/EMRC-ETC/DATA\",\"deadline_ms\":3000}。\n"
    "  可省略的参数为 path、device、protocol、kernel_log、window_seconds\n"
    "  和 deadline_ms，默认值与范围同对应 CLI 参数。\n"
    "  从 structuredContent 读取与 --format json 相同的诊断报告。\n"
    "  文本内容同时提供 JSON，供未读取结构化结果的客户端使用。\n";

int ds_help_locale_is_zh(void)
{
    const char *locale = getenv("LC_ALL");
    if (locale == NULL || *locale == '\0')
        locale = getenv("LC_MESSAGES");
    if (locale == NULL || *locale == '\0')
        locale = getenv("LANG");
    return locale != NULL && (locale[0] == 'z' || locale[0] == 'Z') &&
           (locale[1] == 'h' || locale[1] == 'H') && strchr("_-.@", locale[2]) != NULL;
}

void ds_help_usage(FILE *out)
{
    fputs(command_line, out);
}

void ds_help_print(FILE *out, int zh, int ai_only)
{
    fputs(zh ? "DiskSonde 只读 Linux 存储诊断\n" :
              "DiskSonde read-only Linux storage diagnostics\n", out);
    if (!ai_only) {
        fputs(zh ? "\n用法\n" : "\nUsage\n", out);
        ds_help_usage(out);
        fputs(zh ? manual_zh : manual_en, out);
    }
    fputs(zh ? ai_zh : ai_en, out);
}
