# 任务调度

> Partially Frozen · 2026-12-26 · 已确认下述职责，具体接口与文件编码仍为草案。尚未完成实施和验收。

[ADR-0039](../decisions/0039-task-execution.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-task-system-design.md)

## 归属与依赖

`Pangu::Task` 是拟新增的 Runtime Module。宿主统一配置 Worker 数量，显式向调用方提供调度能力。Task 不依赖 Asset、Renderer、Editor 或文件读取实现。工具进程按需复用调度逻辑，不能因使用缓存就启动运行时宿主。

首版提供任务提交、TaskHandle、依赖、基础优先级、协作式取消、等待、完成通知、排空和停止。CPU Worker 适合解码、解压与摘要计算。阻塞式设备读取由 [IO](../runtime/io-system.md) 的专用执行资源承担。首版不要求 Fiber、完整 Task Graph 或 ECS 自动并行化。

## 执行规则

- 只允许无环任务依赖。已接纳的后继只有全部前置成功才执行。前置失败或取消时跳过后继任务体，将失败或取消传播到其终态，每项只通知一次并解除全部存活保护。单个任务只有成功、失败或取消之一。拒绝提交时不遗留任务、引用或回调。
- Worker 不得同步等待尚需当前 Worker 集合执行的依赖。调度器只推进指定 CPU 任务及其前置，检测任务等待环和无进展。宿主线程由发起同步加载的 Asset Manager 协调，Task 不得推算产品依赖、驱动 I/O 或执行资产提交。不能借等待运行任意 Gameplay 回调。
- 等待、取消和完成通知都须保留拥有型错误及明确的执行线程。取消请求不能强行终止已运行的用户代码。安全点前继续保护任务存储、捕获值和代码。禁止脱离宿主管理的线程。
- 接入可卸载代码时遵守 [Module 声明与使用](../decisions/0027-module-declaration-use.md)。排队前取得所需业务使用和代码保护。停止接纳后排空排队项、在途工作、完成通知与捕获值析构，最后解除保护。无法排空返回 Busy，可重试。
- [Taskflow v4.1.0](https://github.com/taskflow/taskflow/releases/tag/v4.1.0) 为首选候选。按[第三方规范](../foundation/third-party.md)锁定源码提交和许可证，私有链接，不泄露第三方类型。执行机制与 Pangu 策略分开，不能用后端的全图取消代替单请求取消。
