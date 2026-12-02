# 交接

2026-12-02，Asia/Shanghai。独立项目 IoTSharp/DiskSonde，初始分支 main。源码为 C11，Linux 采集模块以静态归档链接到共享库。Linux 动态库只依赖目标 libc，公开三个 v1 函数。CLI 和 LaneApp 接入说明均使用同一 C ABI。

## 已验证

- Ubuntu WSL x86-64 与 Ubuntu 16.04 Xenial i386（glibc 2.23）执行 Release 严格编译，ATA 解析、Linux 内核日志与文件系统、公开启动 API 共三项 CTest 均通过。
- i386 包在独立目录解压并运行，X02 脱敏日志片段识别两条 SATA CRC 和两条链路重置记录，退出码为警告。包 SHA-256 为 `cbdf020676fb5a4f30488e80d287c00e52e2798de1b5beeda6abff57d745e656`。
- NVMe 模拟 ioctl 定向验证覆盖健康/告警、计数饱和和权限/不支持路径。真实 NVMe 设备验证待执行。

## 后续

先在获准的空闲 X02 上以相同设备和数据路径运行库与 smartctl 做对照，再验证目标 ARM 镜像。随后接 LaneApp 启动工作线程和提示，保留程序启动时限。已有 X02 的 smartctl 实盘记录为现场诊断证据，DiskSonde 的实盘 ATA、NVMe、ARM 和 LaneApp 启动界面仍待验证。
