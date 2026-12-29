# ADR-0047 长期采用 Taskflow 作为 CPU 任务执行后端

**状态**　Accepted，2026-12-29。替代 [ADR-0039](0039-task-execution.md)，保留统一调度和私有封装的约束。

## 决策

PanguEngine 长期采用 **Taskflow** 作为 `Pangu::Task` 在 Windows、Linux、macOS、Android 和 iOS 上统一的 CPU 任务执行后端。后端选型已冻结。当前固定版本为 v4.1.0，后续升级按[第三方依赖规范](../foundation/third-party.md)管理。具体 API、队列容量和调度参数仍可演进。

宿主和业务模块通过 `Pangu::Task` 提交任务。Pangu 负责依赖、优先级、协作取消、完成交付、Module 寿命保护与安全排空。Taskflow 在模块内部执行就绪工作，公共接口不暴露其类型。引擎不并行维护第二套通用 CPU 执行器。阻塞读取继续使用 [IO Dispatcher](../runtime/io-system.md) 的专用资源。

## 依据与取舍

[阶段 4 验收](../../docs/superpowers/plans/2026-12-28-asset-stage-four.md#门槛-a-验收)覆盖了三桌面双模式的无异常执行、前置传播、定向推进、取消与卸载，并提供了[同机基准](../../Benchmarks/Task/README.md)。独立的执行后端让各领域共用一套调度和寿命规则，避免自行维护工作窃取和线程池。适配层仍须承担优先级控制、接纳前校验和上游升级的兼容性验证。

## 平台验收

Android、iOS 已通过 ARM64 双模式最终链接。移动真机验收独立跟踪，取消原先将其作为选型前提的要求。仍须在设备上验证线程启动、执行、取消、排空、卸载和性能。当前验收范围见[任务调度规范](../core/task-system.md)。
