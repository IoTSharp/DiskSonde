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

| 等级 | 判定 |
| --- | --- |
| 严重 | 目标存储只读、空间或 inode 耗尽、内核记录到块设备或文件系统错误，或 SMART 健康告警 |
| 警告 | 空间或 inode 偏低、传输/重置告警、CRC 或介质历史证据 |
| 未能确认 | 无已知告警，但部分来源无权读取、无法识别或扫描不完整 |
| 正常 | 各核心来源可读，未发现触发项 |

Linux `SG_IO` 和 NVMe 管理 ioctl 是内置采集入口。盘体命令限于 IDENTIFY、SMART 读取/状态和日志读取。保存日志回放最多扫描首 4 MiB 或 32,768 条，可传入清洗后的小文件进行调查。ATA 字段为原始值，无法识别的厂商字段不用于判定。USB/SAT、RAID 和不同型号的真实硬件支持度取决于驱动与桥接器。
