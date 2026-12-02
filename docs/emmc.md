# eMMC 诊断与报告规范

```sh
sudo ./disksonde --path /EMRC-ETC/DATA
sudo ./disksonde --path /EMRC-ETC/DATA --protocol emmc --format json
sudo ./disksonde --path /EMRC-ETC/DATA --kernel-log /var/log/kern.log --format json
```

自动模式从业务路径的 Linux 设备号解析整盘。也可用 `--device /dev/mmcblk0` 指定已确认的盘体。盘体和路径可分别指定，只有路径所在设备是该盘或其直接分区时才关联 ext4 统计。`device/type` 为 `MMC` 后采集 MMC 寄存器。`SD` 同样可使用 `mmcblkN` 命名，报告保留所识别的类型。

## 采集接口和单位

| 证据 | 字段与来源 |
| --- | --- |
| 盘体身份 | sysfs 的 CID 产品名、制造商 ID、OEM ID、制造年月和修订。厂商名称按已知 ID 映射，完整订货料号需对应厂商资料。不同内核的 `fwrev` 语义由内核决定，保存在 `sysfs_fwrev`。 |
| 容量与拓扑 | 整盘 `size`、只读、可移除、逻辑与物理扇区、擦除粒度、卡驱动、MMC 主机及主控驱动。整盘 `capacity_bytes` 与 `filesystem.capacity_bytes` 分别来自块层和文件系统。 |
| EXT_CSD | 对已核对设备号的整盘以 `O_RDONLY` 调用 `MMC_IOC_CMD`，发送一次 CMD8，方向为读，长度 512 字节。通常需要 `CAP_SYS_RAWIO`。实时接口失败时先读 sysfs 缓存。实时接口不可用且缓存缺失时可读旧内核已挂载的 debugfs `ext_csd`。一次报告采用同一个健康数据来源。寄存器读取同时保留 `ext_csd_device_type` 能力位和 `ext_csd_hs_timing` 原值。 |
| 主机 I/O | 块层累计读写操作与扇区，从设备注册开始统计。扇区按 512 字节换算，与逻辑块大小独立。 |
| 文件系统 | `mountinfo` 与 `statvfs` 提供挂载点、只读和可用空间、inode。对应 ext4 sysfs 可提供错误累计、Unix 秒时间戳及生命周期和本次挂载写入量，写入单位是 KiB。 |
| 主控 | 已挂载且可读的 debugfs `ios` 和 `err_stats` 可提供总线时钟、位宽、时序和命令/数据 CRC、命令/数据超时、ADMA 累计次数。支持取决于运行内核与主控。 |
| 内核事件 | 实时 `/dev/kmsg` 默认回看 900 秒。`--kernel-log` 回放指定日志文件开头，最多 4 MiB 或 32,768 条。计数单位为日志行。指向指定 eMMC、分区、MMC 主机或控制器的记录进入 `emmc.log`。启动时钟提示和 ext4 回放单独计数。 |

数据采集使用公开读取接口。厂商健康区输出原始十六进制字节，标准寿命字段只有区间和状态。厂商坏块数、物理擦写次数、NAND 内部写入量及精确剩余天数需要型号对应的公开资料和可验证的读取接口。 [Linux MMC ioctl](https://github.com/torvalds/linux/blob/v3.10/include/uapi/linux/mmc/ioctl.h) · [JEDEC eMMC 5.1](https://www.jedec.org/standards-documents/docs/jesd84-b51) · [Linux 块层计数](https://docs.kernel.org/block/stat.html)

## 状态判定

| 字段 | 原值 | 解释与默认等级 |
| --- | --- | --- |
| EXT_CSD 修订号 `[192]` | `0x07`、`0x08` | 分别为 eMMC 5.0 和 5.1。 |
| A/B `[268–269]` | `0x01`–`0x0A` | 已消耗寿命按 10 个百分点分档。`0x09`、`0x0A` 触发警告。 |
| A/B `[268–269]` | `0x0B` | 超过设备估计寿命，严重。 |
| PRE_EOL `[267]` | `0x01`、`0x02`、`0x03` | 备用块消耗分别为正常、达到约 80% 的警告门槛、达到约 90% 的严重门槛。 |
| 三项健康字段 | `0x00` 或保留值 | 分别标记为 `undefined` 或 `reserved`。有效 PRE_EOL 和至少一项有效 A/B 才能得出完整的 eMMC 健康判定。 |

目标块 I/O 错误、文件系统错误、只读重挂载与实际只读属于严重。目标日志中的 CRC/协议、超时和复位属于警告。主控累计错误与 ext4 历史错误属于警告。日志回放和启动时钟提示作为背景证据。存在已知警告或严重证据时，采集缺项通过证据状态和线索位继续保留。 [eMMC 字段说明](https://developer.toradex.com/software/linux-resources/linux-features/emmc-linux/#health-status-as-defined-in-the-emmc-50-standard-onwards)

2026-12-02 X05 实机取证得到 `A=0x0B`、`B=0x00`、`PRE_EOL=0x01`。按本规范，A 已超过估计寿命，B 未定义，备用块状态正常。该取证提供了寄存器原值与日志样例。

## JSON 和 C 接口

`--format json` 在 stdout 输出一行 UTF-8 JSON。退出码沿用 `0` 正常、`1` 警告、`2` 严重、`3` 未能确认和 `64` 参数错误。参数错误的说明写入 stderr。默认文本适合现场查看。

| 键 | 约定 |
| --- | --- |
| `schema_version`、`sampled_at_utc` | 版本为 `2`，采集开始 UTC 时间采用 RFC 3339。 |
| `severity`、`findings` | 字符串 `ok`、`warning`、`critical`、`unknown`，以及 `DS_FINDING_*` 位掩码。 |
| `filesystem`、`kernel`、`disk` | 业务路径、全主机日志范围、识别盘体及原 ATA/NVMe SMART 证据。 |
| `emmc` | 有 MMC 识别尝试时返回对象，否则为 `null`。身份与健康状态分别为 `ok`、`unavailable` 或 `error`。错误码是正 errno 或 `null`。健康来源为 `ioctl`、`sysfs`、`debugfs` 或 `none`。 |
| `emmc.pre_eol`、`emmc.life_a`、`emmc.life_b` | `raw` 是原寄存器整数或 `null`。`status` 可为 `unavailable`、`undefined`、`reserved`，另有 PRE_EOL 的 `normal`、`warning`、`urgent` 和 A/B 的 `estimated`、`exceeded`。`used_percent_min` 与 `used_percent_max` 只为寿命分档提供数值。 |
| `emmc.block_stats`、`emmc.ext4`、`emmc.host_errors`、`emmc.log` | 块层、文件系统、主控及定向日志各自保持计数范围。缺失数值为 `null`，有证据的零值输出 `0`。日志窗口和读取错误看 `kernel`，截断时该部分计数只覆盖已读取记录。 |

C 调用使用 `ds_options_init_v1` 初始化选项，`ds_probe_v2` 返回 `ds_report_v2`。eMMC 数值可用性由 `emmc.available` 对应位确认。`ds_finding_message_zh_v2` 返回中文提示。原 `ds_report` 布局和 v1 调用可供既有应用继续使用。 [公开头文件](../include/disksonde.h)
