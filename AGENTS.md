# DiskSonde 协作规则

使用 C11、CMake 和 Linux 内核公开接口。采集模块静态链接到 `libdisksonde.so.1`，保持已发布 v1 结构与符号兼容。盘体操作限于读取识别数据、状态和日志。返回独立证据状态，读取失败和无故障证据分别表达。

Windows 命令使用 PowerShell 7。搜索、构建、等待和重试设定明确边界。只清理核对为当前任务所建的临时资源。禁止 Graphify。现场日志和夹具须先移除凭据、主机身份和业务流水。

验证用 Release 构建与 `ctest --output-on-failure`。真实硬件验收与夹具分开记录。更新行为时同步 README、接入说明、变更记录和交接。
