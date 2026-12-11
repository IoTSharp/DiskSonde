# DiskSonde

发布版内置静态 libcurl、OpenSSL 和进程超时控制。LaneBoss 可用 DiskSonde 查询值班状态、限时执行只读探测和通过 HTTPS 上报。 [定时采集接入](docs/diagnostics.md#laneboss-定时采集)

DiskSonde 是纯 C 的 Linux 存储诊断工具。它从业务目录定位磁盘和文件系统，检查盘体健康、可用空间、只读状态和内核存储错误。支持 ATA/SATA SMART、NVMe 健康日志和 eMMC 的 EXT_CSD 寿命、备用块及主控故障。可用静态单文件在现场采集，也可通过 MCP stdio 交给 AI 调用。

## 快速开始

从 GitHub Release 下载与目标 Linux 架构匹配的压缩包，按 `SHA256SUMS` 校验并解压。提供 ARMv7 EABI、i386 和 x86_64 版本。 [下载最新版本](https://github.com/IoTSharp/DiskSonde/releases/latest)

```sh
./disksonde --help
./disksonde --help-ai --lang zh
./disksonde --path /srv/data --format json
```

将 `/srv/data` 换成实际业务目录。采集 SMART、EXT_CSD 或实时内核日志时可能需要额外权限。JSON 会保留证据来源、权限错误和未能读取的字段。 [诊断与接入](docs/diagnostics.md) · [eMMC 字段与 JSON 格式](docs/emmc.md)

## 让 AI 使用 DiskSonde

在待检查的 Linux 主机上注册 MCP，将命令中的路径换成实际安装位置。Codex 可用以下命令注册，其他 MCP 客户端可将同一可执行文件和 `--mcp` 配置为 stdio 服务。 [MCP 配置和工具参数](docs/diagnostics.md#mcp-接入)

```sh
codex mcp add disksonde -- /opt/disksonde/disksonde --mcp
```

**远程部署并诊断**

> 用 `$disksonde` 检查 SSH 主机 `lab-arm` 上的 `/srv/data`。先核对 Linux 系统和用户态架构，再选匹配的静态版本，临时上传并校验 SHA-256。限时运行只读诊断，回传原始 JSON，确认临时文件已清理。分别说明盘体寿命、备用块、运行故障和未取得的证据。

**通过 MCP 诊断**

> 调用 `disksonde_probe` 检查 `/EMRC-ETC/DATA`。根据结构化结果给出采样时间、盘体型号、文件系统状态、寿命和 I/O 故障。保留原值、来源和读取失败的字段。

**分析已收集的报告**

> 分析这份 DiskSonde JSON。分别列出当前 I/O 或文件系统故障、寿命和备用块状态，以及日志范围和缺失数据。区分现场读到的零值、未读到的数据和历史计数。

从仓库运行 Codex 可使用随仓库分发的技能。 [DiskSonde 技能](.agents/skills/disksonde/SKILL.md) · [远程采集流程](.agents/skills/disksonde/references/remote-collection.md)

## 从源码构建

需要 Linux、C11 编译器、CMake 3.5 及目标架构的静态 libc。默认同时构建静态 CLI 和 C 接口共享库。

```sh
mkdir -p build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -- -j2
ctest --output-on-failure
```
