# DiskSonde

DiskSonde 是面向 Linux 应用启动检查和现场排障的纯 C 诊断工具。默认生成可独立复制运行的静态 `disksonde`，同时构建供应用接入的 `libdisksonde.so.1`。

## 支持的检查

| 来源 | 数据 |
| --- | --- |
| ATA/SATA SMART 和 SATA PHY | 总体状态、原始介质计数、通电时间、CRC、协商速率、PHY 计数和 ATA 错误日志累计 |
| NVMe 健康日志 | 告警位、温度、备用容量、已用寿命、介质错误和错误日志累计 |
| eMMC / Linux MMC | CID 产品和厂商、容量、EXT_CSD 寿命 A/B 与备用块、设备与主控统计、定向存储日志 |
| 目标业务目录 | 挂载设备和类型、只读状态、可用字节和 inode |
| Linux 内核日志 | SATA CRC 和重置、NVMe 重置、块设备 I/O、文件系统报错和只读重挂载 |

## 编译

需要 Linux、CMake 3.5 或更新版本、支持 C11 的 C 编译器及 Linux 开发头文件。静态 CLI 需要目标架构的 libc 静态归档。配置 `-DDISKSONDE_STATIC_CLI=OFF` 可使用动态链接 CLI。

```sh
mkdir -p build
cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -- -j2
ctest --output-on-failure
```

## 使用

在构建目录中运行。访问设备 SMART 或 `/dev/kmsg` 可能需要 root 或相应权限。

```sh
sudo ./disksonde --path /EMRC-ETC/DATA
sudo ./disksonde --path /EMRC-ETC/DATA --device /dev/sda
sudo ./disksonde --path /EMRC-ETC/DATA --protocol emmc --format json
./disksonde --path . --kernel-log ../tests/x02-kernel.log
./disksonde --help --lang zh
./disksonde --help --lang en
./disksonde --help-ai
```

CLI 退出码为 `0` 正常、`1` 警告、`2` 严重、`3` 未能确认、`64` 参数错误。设备可从路径对应的块设备推导，分区会解析到所属磁盘。RAID、device-mapper、虚拟盘或不兼容的桥接器可能需要显式指定设备或返回 SMART 不可用。

默认实时日志回看 900 秒。保存日志按文件范围回放。报告包含全主机日志计数，eMMC 还提供按目标盘、分区和主控归属的计数。 [排查与接入](docs/diagnostics.md) · [eMMC 采集和 JSON 规范](docs/emmc.md)

## 让 AI 使用 DiskSonde

将对应 Linux 架构的静态 `disksonde` 放到待检查主机上。MCP 以标准输入输出通信，采集该进程所在 Linux 主机。以 Linux 上的 Codex 为例，使用实际绝对路径注册。

```sh
codex mcp add disksonde -- /opt/disksonde/disksonde --mcp
codex mcp list
```

支持 stdio 的其他 MCP 客户端可将命令设为 `/opt/disksonde/disksonde`，参数设为 `["--mcp"]`。启动后让 AI 调用 `disksonde_probe`，参数示例如下。

```json
{"path":"/EMRC-ETC/DATA","deadline_ms":3000}
```

可以直接向 AI 提出「检查这台 Linux 主机的车道数据目录，分别说明盘体寿命、备用块、运行故障及缺失证据」。从仓库运行 Codex 时可用 `$disksonde` 加载随仓库提供的技能。没有配置 MCP 时，技能可使用 `disksonde --path /EMRC-ETC/DATA --format json`。 [DiskSonde 技能](.agents/skills/disksonde/SKILL.md) · [Codex MCP 配置说明](https://developers.openai.com/codex/mcp)

输出取 `structuredContent`，兼容客户端也可解析工具结果中的文本 JSON。Windows 客户端可通过 WSL 启动 Linux 程序，采样范围是该 WSL 实例。车道采样需在目标 Linux 上启动 DiskSonde。 [MCP 参数、结果和示例](docs/diagnostics.md#mcp-接入)

### 让 AI 检测远程设备

在 AI 请求中给出设备的 SSH 别名或明确资产名，以及待检查的数据目录。例如「用 $disksonde 检查 lab-arm 的 `/srv/data`，回传原始 JSON，说明寿命、运行故障和缺失证据」。技能会先核对目标 Linux 和用户态架构，再选用匹配的静态文件，校验上传文件，限时检测，回收报告并清理临时部署。XJETC 车道使用既有资产解析、SSH 和值班检查入口。 [远程部署与采集流程](.agents/skills/disksonde/references/remote-collection.md)
