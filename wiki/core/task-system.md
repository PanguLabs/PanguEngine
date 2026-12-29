# 任务调度

> Partially Frozen · 2026-12-29 · 已冻结 Taskflow 后端选型和私有封装边界。首版 CPU 调度及宿主交付已实现，具体接口与调度参数仍可演进。

[ADR-0047](../decisions/0047-adopt-taskflow.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-task-system-design.md)

## 归属与依赖

`Pangu::Task` 是独立 Runtime Module。宿主统一配置 Worker 数量，显式向调用方提供调度能力。Task 不依赖 EngineHost、Asset、Renderer、Editor 或文件读取实现。工具进程按需复用调度逻辑，不能因使用缓存就启动运行时宿主。

首版提供任务提交、TaskHandle、依赖、基础优先级、协作式取消、等待、完成通知、排空和停止。CPU Worker 适合解码、解压与摘要计算。阻塞式设备读取由 [IO](../runtime/io-system.md) 的专用执行资源承担。首版不要求 Fiber、完整 Task Graph 或 ECS 自动并行化。

## 执行规则

- 只允许无环任务依赖。已接纳的后继只有全部前置成功才执行。前置失败或取消时跳过后继任务体，将失败或取消传播到其终态，每项只通知一次并解除全部存活保护。单个任务只有成功、失败或取消之一。拒绝提交时不遗留任务、引用或回调。
- Worker 不得同步等待尚需当前 Worker 集合执行的依赖。调度器只推进指定 CPU 任务及其前置，检测任务等待环和无进展。宿主线程由发起同步加载的 Asset Manager 协调，Task 不得推算产品依赖、驱动 I/O 或执行资产提交。不能借等待运行任意 Gameplay 回调。
- 等待、取消和完成通知都须保留拥有型错误及明确的执行线程。取消请求不能强行终止已运行的用户代码。安全点前继续保护任务存储、捕获值和代码。禁止脱离宿主管理的线程。
- 接入可卸载代码时遵守 [Module 声明与使用](../decisions/0027-module-declaration-use.md)。排队前取得所需业务使用和代码保护。停止接纳后排空排队项、在途工作、完成通知与捕获值析构，最后解除保护。无法排空返回 Busy，可重试。
- `Pangu::Task` 在五个平台长期统一使用 Taskflow 执行 CPU 任务，不并行维护第二套通用执行器。当前按[第三方规范](../foundation/third-party.md)固定 [v4.1.0](https://github.com/taskflow/taskflow/releases/tag/v4.1.0)，私有链接，不泄露第三方类型。执行机制与 Pangu 策略分开，不能用后端的全图取消代替单请求取消。

## 首版实现边界

下述数值及接口描述[当前实现](../../Source/Runtime/Task/Public/TaskScheduler.h)，不冻结具体布局。

- 每个调度器有 1–256 个 Worker，容量为 1–65536 项。排队、执行、等待宿主交付和正在交付或析构的项均占用容量。`InspectCounts` 在图锁内遍历节点取得一致快照，等待前置的项计入排队。普通就绪队列按优先级及同级 FIFO 调度，每连续 8 次按优先级领取后给最老就绪项一次机会。调整优先级不抢占运行项。
- 仅可依赖同一调度器中仍保留的已有任务。失败优先于取消，多个失败按去重后的前置声明顺序选取。宿主的 `Advance` 和有截止时间的 `Wait` 只帮助执行指定闭包，不交付完成回调。截止时间限制等待和开始新工作，不中断进行中的回调。
- 上层宿主可在等待外部输入前用 `CheckHostProgress` 检查线程、重入和停接纳状态。没有完成回调的任务进入终态后，宿主可用 `ReleaseCompletion` 定向回收，保持其余完成项的顺序。仍在执行或带回调的任务返回 Busy，已被领取的票据失效。
- 工作体与完成通知都是拥有型、仅移动的 `noexcept` 可调用对象。标准库提供时使用 `std::move_only_function`，缺失时用独占堆对象擦除相同签名。接入可卸载提供方时，提交者先在宿主取得 `ModuleUse`、`ModuleCodePin`，若要访问实例，再取得 `ScopeBorrow<T>`。将三者移动进 `TaskDesc::Protection`，借用对象的访问权限仍由该实例的线程契约决定。空保护适用于宿主自行保证寿命的工作。
- 正常执行后在执行线程释放工作体。未执行的工作体、完成捕获及其保护在宿主清理，拒绝接纳时在提交线程清理。所有路径都在锁外清理结果和捕获，随后释放借用、业务使用和代码保护。句柄可继续观察终态，不持有上述保护。`TaskHandle::RevokeCompletion` 必须先于宿主领取完成项才生效，领取后返回 Busy。撤销仅抑制外部通知，仍需 `PumpCompletions` 回收。
- 创建线程负责交付、关闭及析构。`BeginClose` 幂等停止接纳，取消未开始工作并向运行项请求协作停止。等待前置的项继续汇合。`TryClose` 隐含上述操作，尚未排空时返回 Busy。宿主继续交付后重试，成功时后端线程均已退出。禁止从工作体或回调析构所属调度器。

桌面回归见 [Task 测试](../../Tests/Task/)，包括动态提供方卸载、撤销及销毁顺序。[性能基准](../../Benchmarks/Task/README.md) 对照串行和同版 Taskflow。移动端通过 [MobileLink](../../Tests/BuildSystem/MobileLink/CrossCompileTests.cmake) 检查真实 ARM64 宿主最终链接，构建证据不覆盖设备运行。

## 资产宿主中的使用

[HostAssets](../../Source/Runtime/Application/Private/HostAssets.cpp) 当前为选用 Stage 的宿主装配 2 个 Worker、容量 256 的调度器。IO 的摘要和 Asset 的解码共享该调度器。同步加载只沿目标 Hard 链帮助执行和回收 CPU 任务，产品通知仍由管理器在宿主推进。退出时先归还游戏侧的请求、强句柄和借用，排空管理器与 IO，最后销毁调度器并归还 Module 使用权。1 / 4 Worker 基准用于观察调度成本，不作为产品默认配置或加载时限。[阶段 4 验收](../../docs/superpowers/plans/2026-12-28-asset-stage-four.md#验收记录与交接)

## 2026-12-28 验收范围

Windows、Ubuntu、macOS 的 Modular 和 Monolithic 均通过 17 项 Task 测试。Modular 在真实共享库中观察提供方捕获销毁及物理卸载，Monolithic 使用静态 Query。三桌面共实测 1080 轮，设备配置、分配采样范围及并行负载影响见[实测记录](../../Benchmarks/Task/README.md#2026-12-28-实测)。

Android 和 iOS 的两种模式均通过 ARM64 最终链接。Modular 宿主导入 `QueryTaskModule`、`TaskScheduler::Create` 和 `TryClose`，Task 动态库提供定义。Monolithic 宿主直接包含三项定义。验收时未发现可用移动设备，真机上的线程启动、执行、取消、排空、卸载和性能仍待验证。
