# 块读取与调度

> Partially Frozen · 2026-12-28 · Asset 内部已实现首版整块读取、独立取消和宿主同步等待。具体接口与后续容器编码仍可演进。

[ADR-0043](../decisions/0043-chunk-dispatch.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-io-system-design.md)

## 接口与执行

按 [ADR-0035](../decisions/0035-chunk-and-content-addressing.md)，读取请求指定内部读取批次、ChunkId、优先级和完成归属。Dispatcher 负责合并请求和逻辑内容校验，后端负责物理范围读取与解压。对外只交付受保护的不可变字节或明确错误。目录在提交后改变不能让在途任务混读。普通配置、存档等仍可使用文件系统。

首版同步和异步整块读取共用实现。接入桌面散文件、Android 包成员、iOS Bundle 与测试用内存 Adapter。阻塞 I/O 使用独立执行资源，CPU 工作交给 [Task](../core/task-system.md)。不创建第二个通用线程池。先在 Asset 内部提供 Dispatcher，实现独立测试，是否拆为 Runtime 库视其他真实消费者而定。

## 优先级和取消

加载优先级从高到低为 Critical、High、Normal、Low、Background。合并后取活跃请求最高值。Asset Manager 计算 Hard 依赖的继承值，向 Dispatcher 提交或修改块请求优先级。Dispatcher 只聚合当前块等待者，取消后重算并允许降级。在途工作不强制抢占。必须在持续高负载下为低优先级任务提供服务。饥饿保护参数与 CPU 调度映射待测量。

独立取消只消除一个交付权。最后一个等待者退出时尝试停止底层操作。后台工作返回前保留输入、预算和提供方保护。块完成返回字节或错误，Dispatcher 无权驱动领域解码、Finalize 或 Gameplay。产品级同步接管由 Asset Manager 负责。完成回到宿主接纳点，不能在内部锁下运行未知回调。

## 首版执行边界

[IoDispatcher](../../Source/Runtime/Asset/Private/IoDispatcher.h) 与 TaskScheduler 在同一宿主线程创建和使用，TaskScheduler 的寿命覆盖 Dispatcher。测试直接链接 Asset 的实现，Dispatcher 头文件仍保留在 Private。每个实例独立按固定的内部批次和 ChunkId 合并。已完成、已取消的尝试退出合并表，迟到结果不能用于重试。

- `Operations` 限制排队、在途和等待回收的物理尝试，`Waiters` 独立限制尚未领取的交付权。同块可以在操作槽用尽时附加等待者。读前按声明长度预留字节，实际长度不符立即失败。长度正确的成功路径只计算一次逻辑 SHA-256。失败释放存储，成功存储由未交付结果与只读 BlockLease 共同持有，最后一份可在任意线程归还。
- 阻塞读取默认用一个专用线程。每连续八次按优先级领取后，给最早排队的操作一次机会。读取线程在互斥锁下发布完成标志并推进序号。宿主按截止时间等待序号变化，每次唤醒重新检查目标的完成标志。摘要任务沿用 Task 的定向等待和进度序号。
- `Advance` 单步推进目标，完成时只交付指定订阅。`PumpCompletions` 先采样各尝试的终态，再按就绪顺序限量交付。两者在摘要提交被拒时将具体错误交给订阅者。`Wait` 直接领取指定订阅的字节或业务错误，替代该订阅的回调。其他订阅仍可独立取消或异步交付。错误线程、重入、超时或无法推进不会领取票据。截止时间限制等待和开始新工作，已开始的摘要可运行到结束。
- 既有摘要任务只通过原 Task 票据推进。仅当同步等待的目标尚未提交摘要，且 Task 拒绝接纳原因为容量用尽时，宿主可在该目标已占用的 IO 操作槽内执行同一纯摘要函数。此路径受宿主、重入与停接纳检查约束，每次只处理目标块，不新增队列、不领取无关回调。普通摘要任务终结后由宿主定向回收，若宿主已从 Task 完成队列领取，仍可通过句柄核对终态。
- `BeginClose` 停止接纳并撤销交付，未开始的操作退出队列，在途读取和已开始的摘要保持来源与预留。`TryClose` 在尚有在途工作时返回 Busy，宿主可重试。排空后再释放读取线程，随后才可关闭 Task。已交付的 Lease 可继续存活。`Inspect` 在宿主报告累计读取和摘要启动数、尚未领取的等待者数、操作占用数和就绪待交付数。

[桌面回归](../../Tests/Asset/AssetIoProgressTests.cpp) 对照内存、固定文件根和模拟短读包，覆盖单 Worker 单槽接管、后台交付、超时重试及取消排空。[移动链接专项](../../Tests/BuildSystem/MobileLink/CrossCompileTests.cmake) 使用内存包夹具，检查真实 ARM64 宿主、Asset Query 和读块调用的最终链接。Android 设备包成员与 iOS 设备 Bundle 的实际读取须分别记录设备运行证据。

## 宿主统计

Stage 通过部署视图接纳一次固定来源。包级 `InputIndex` 由 Application 的独立 Dispatcher 在装配管理器前读取。各产品 `Main` 块的存储持有从装载预留中移交的凭证，直到最后一个读取者释放。产品不会经旧 `ReadBlock` 再次计算摘要。

[AssetStats](../../Source/Runtime/Asset/Public/AssetBudget.h) 在对应工作返回时累计 `PhysicalReads` 和 `HashChecks`。一次读取指一次调用固定来源的整块后端，底层可能执行多次系统调用。读失败或长度错误不会进入摘要校验，等长损坏会执行校验但不会解码。包索引、入口与 Catalog 的读取不计入产品计数。统计同一产品的共享效果时应隔离其他产品的加载时段。[故障对照](../../Tests/Input/StageStartupTests.cpp) · [真实产物回归](../../Tests/Asset/AssetHostTests.cpp)
