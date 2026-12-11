# 交接

## 2026-12-02 AI 接入

- 静态 CLI 内置中英文帮助、Linux 区域自动识别和 `--help-ai`。同一个可执行文件以 `--mcp` 启动 stdio 服务，工具 `disksonde_probe` 与 CLI 共用只读探测和 JSON v2 格式。README 和 `.agents/skills/disksonde/SKILL.md` 提供 AI 使用入口。
- Release 静态产物位于 `out/ai-20261202/arm/disksonde` 和 `out/ai-20261202/x86/disksonde`。i386 的 6 项 CTest 均通过。另驱动 i386 产物实际交换 JSON-RPC，验证 2025-11-25 的工具发现、结构化和文本结果一致、重复参数拒绝，以及 2025-03-26 的批处理和文本结果。
- 仓库技能包含远程 Linux 诊断流程。隔离 i386 容器验证了用户态 ELF 识别、暂存文件 SHA-256 校验、限时执行、JSON v2 回收和清理。现场 SSH 文件传输与真盘采集为 NOT_RUN。已安装的旧 XJETC lane runner 采集文本，结构化 eMMC 证据需要 JSON 路径。 [远程采集流程](.agents/skills/disksonde/references/remote-collection.md)

## 2026-12-02 eMMC

- 基线 `main / 1c34491`。新增 C 采集器、设备范围的内核故障统计、JSON v2 和 C ABI v2。采集要求、数据来源、告警等级和输出契约见 [eMMC 诊断与报告规范](docs/emmc.md)。
- ARM EABI5 与 i386 Release 静态 CLI 已生成在 `out/emmc-20261202/arm/disksonde` 和 `out/emmc-20261202/x86/disksonde`。两份产物通过 ELF 程序头校验，无动态装载段。i386 同构建的 5 项 CTest 通过，涵盖 EXT_CSD、定向日志及现有 ATA、文件系统与 v1 API。CLI 复核了 X02 回放、JSON 缺项和参数错误退出。
- X05 的现场寄存器来自此前的只读取证。新 ARM CLI 在 X05 真盘运行验收为 NOT_RUN。现有批量脚本仍按原文本字段汇总，机器接入 eMMC 字段使用 JSON v2。

## 初始版本

2026-12-02，Asia/Shanghai。独立项目 IoTSharp/DiskSonde，初始分支 main。源码为 C11，Linux 采集模块以静态归档链接到共享库。Linux 动态库只依赖目标 libc，公开三个 v1 函数。CLI 和 LaneApp 接入说明均使用同一 C ABI。

## 已验证

- Ubuntu WSL x86-64 与 Ubuntu 16.04 Xenial i386（glibc 2.23）执行 Release 严格编译，ATA 解析、Linux 内核日志与文件系统、公开启动 API 共三项 CTest 均通过。
- i386 包在独立目录解压并运行，X02 脱敏日志片段识别两条 SATA CRC 和两条链路重置记录，退出码为警告。包 SHA-256 为 `cbdf020676fb5a4f30488e80d287c00e52e2798de1b5beeda6abff57d745e656`。
- NVMe 模拟 ioctl 定向验证覆盖健康/告警、计数饱和和权限/不支持路径。真实 NVMe 设备验证待执行。

## 后续

先在获准的空闲 X02 上以相同设备和数据路径运行库与 smartctl 做对照，再验证目标 ARM 镜像。随后接 LaneApp 启动工作线程和提示，保留程序启动时限。已有 X02 的 smartctl 实盘记录为现场诊断证据，DiskSonde 的实盘 ATA、NVMe、ARM 和 LaneApp 启动界面仍待验证。
## LaneBoss 定时采集

服务端负责部署、调度、认证上报和汇总。CLI `--lane-off-duty` 使用已有 JSON 解析器确认 LaneApp 下班，之后的只读探测继续使用 JSON v2。

v0.1.3 在发布 CLI 中加入 `--lane-http`，依赖版本和归档 SHA-256 位于 `scripts/build-static-http.sh`。LaneBoss 定时脚本使用该入口查询本机值班状态和上报。

v0.1.4 的 `--run-bounded` 使用单调时钟和独立进程组完成限时执行，适用于旧 ARM 车道。阻塞在内核中的采集子进程保留由 LaneBoss 脚本传入的文件锁。
