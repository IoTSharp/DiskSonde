# DiskSonde

DiskSonde 是面向 Linux 应用启动检查和现场排障的纯 C 动态库。同一套 C 接口也供命令行工具使用。构建生成 `libdisksonde.so.1` 和 `disksonde`，采集模块由静态归档链接到动态库。现场运行依赖 Linux 内核接口和目标系统 libc。

## 支持的检查

| 来源 | 数据 |
| --- | --- |
| ATA/SATA SMART 和 SATA PHY | 总体状态、原始介质计数、通电时间、CRC、协商速率、PHY 计数和 ATA 错误日志累计 |
| NVMe 健康日志 | 告警位、温度、备用容量、已用寿命、介质错误和错误日志累计 |
| 目标业务目录 | 挂载设备和类型、只读状态、可用字节和 inode |
| Linux 内核日志 | SATA CRC 和重置、NVMe 重置、块设备 I/O、文件系统报错和只读重挂载 |

## 编译

需要 Linux、CMake 3.5 或更新版本、支持 C11 的 C 编译器及 Linux 开发头文件。旧 CMake 也可用以下命令。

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
./disksonde --path . --kernel-log ../tests/x02-kernel.log
```

CLI 退出码为 `0` 正常、`1` 警告、`2` 严重、`3` 未能确认、`64` 参数错误。设备可从路径对应的块设备推导，分区会解析到所属磁盘。RAID、device-mapper、虚拟盘或不兼容的桥接器可能需要显式指定设备或返回 SMART 不可用。

默认实时日志采用最近 900 秒。回放保存日志时采用文件内容和扫描上限，日志计数按整台主机汇总。查看 [排查与接入说明](docs/diagnostics.md) 获取退出状态、权限、时间预算和 X02 验证流程。
