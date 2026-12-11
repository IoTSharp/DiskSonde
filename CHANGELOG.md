# 变更记录

## v0.1.4

- 新增 `--run-bounded`，为车道安装和探测提供内置进程超时和终止机制。

## v0.1.3

- LaneBoss 车道采集版静态链接 libcurl 8.24.0、OpenSSL 3.5.10。使用同一个可执行文件查询值班状态、验证上报入口和上传检测报告。
- ARMv7、i386 和 x86_64 发布包包含静态程序和第三方许可。

## v0.1.2

- 新增 `--lane-off-duty`，供 LaneBoss 的定时采集服务校验 LaneApp 状态。只有明确下班才允许采集。

## v0.1.1

- 新增纯 C Linux 诊断库与 CLI，支持 ATA/SATA SMART、SATA PHY、NVMe 健康、文件系统空间与只读状态、内核存储故障。
- 新增中文结构化启动诊断结果，以及 X02 脱敏日志回放。
- 新增纯 C eMMC 身份、EXT_CSD 寿命、备用块、块设备和主控统计，以及按目标归属的内核故障诊断。
- 新增 JSON v2 与 C ABI v2。CLI 默认静态链接，可单文件运行。
- 新增内置中英文 `--help` 与 `--help-ai`，支持 Linux 区域设置和 `--lang`。
- 新增纯 C MCP stdio 模式、`disksonde_probe` 和仓库内 DiskSonde agent 技能。
- 补充 agent 技能的远程部署与采集流程，涵盖系统和 ABI 识别、产物校验、JSON 回收和现场清理。
- 首次通过 GitHub tag 发布 ARMv7、i386 和 x86_64 Linux 静态 CLI，提供 SHA-256 校验文件。
