# 块读取与调度

> Partially Frozen · 2026-12-26 · 已确认下述职责，具体接口与文件编码仍为草案。尚未完成实施和验收。

[ADR-0043](../decisions/0043-chunk-dispatch.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-io-system-design.md)

## 接口与执行

按 [ADR-0035](../decisions/0035-chunk-and-content-addressing.md)，读取请求指定内部读取批次、ChunkId、优先级和完成归属。Dispatcher 负责合并请求和逻辑内容校验，后端负责物理范围读取与解压。对外只交付受保护的不可变字节或明确错误。目录在提交后改变不能让在途任务混读。普通配置、存档等仍可使用文件系统。

首版同步和异步整块读取共用实现。接入桌面散文件、Android 包成员、iOS Bundle 与测试用内存 Adapter。阻塞 I/O 使用独立执行资源，CPU 工作交给 [Task](../core/task-system.md)。不创建第二个通用线程池。先在 Asset 内部提供 Dispatcher，实现独立测试，是否拆为 Runtime 库视其他真实消费者而定。

## 优先级和取消

加载优先级从高到低为 Critical、High、Normal、Low、Background。合并后取活跃请求最高值。Asset Manager 计算 Hard 依赖的继承值，向 Dispatcher 提交或修改块请求优先级。Dispatcher 只聚合当前块等待者，取消后重算并允许降级。在途工作不强制抢占。必须在持续高负载下为低优先级任务提供服务。饥饿保护参数与 CPU 调度映射待测量。

独立取消只消除一个交付权。最后一个等待者退出时尝试停止底层操作。后台工作返回前保留输入、预算和提供方保护。块完成返回字节或错误，Dispatcher 无权驱动领域解码、Finalize 或 Gameplay。产品级同步接管由 Asset Manager 负责。完成回到宿主接纳点，不能在内部锁下运行未知回调。
