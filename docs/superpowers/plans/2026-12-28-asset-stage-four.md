# 资产系统阶段 4　共享 Asset Manager 与领域 Loader Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让同一 EngineHost 的无窗口消费者、World 和预览共享按 ProductId 加载的 CPU 产品，能独立取消、同步接管、替换和安全关闭，并用 OriginGame 的真实输入验证首个项目用例。

**Architecture:** Application 在宿主装配点持有一个资产运行实例。Task 只推进 CPU 前置，Asset 内部的 IO Dispatcher 只合并固定来源的块，Asset Manager 独占产品等待图、预算和安全点提交。ProjectHost 继续打开阶段 3 入口，领域 Module 注册自己的解码器。

**Tech Stack:** C++23、Clang、CMake 4.0+、Ninja、Taskflow v4.1.0、GoogleTest、Google Benchmark、CTest、现有 EngineHost / Module / Catalog v1。

**Spec:** [资产运行时契约](../specs/2026-12-25-asset-system-design.md#运行时契约) · [验收矩阵](../specs/2026-12-25-asset-system-design.md#运行时资产管理验收) · [跨专项契约](../specs/2026-12-25-asset-system-design.md#跨专项契约复核) · [Task](../specs/2026-12-26-task-system-design.md) · [IO](../specs/2026-12-26-io-system-design.md) · [阶段 3 交接](2026-12-27-asset-stage-three.md#阶段-4-交接)

## Global Constraints

- 基线 `main@e2cf21b7`，2026-12-28 核对。实施进度和平台证据见文末验收记录。 [资产](../../../wiki/runtime/assets.md)、[任务调度](../../../wiki/core/task-system.md)、[块读取](../../../wiki/runtime/io-system.md)、[模块寿命](../../../wiki/decisions/0027-module-declaration-use.md) 优先。专项为 Partially Frozen。下文新增命名、队列容量和故障注入点为实施选择。
- 依次完成任务 1–3 的 CPU 后端验证、4–6 的整块 IO 验证，再接 7–16 的管理器。两项前置未过时不得将资产加载接到未验证的调度链。后端通过桌面契约并在移动端编译链接后可继续开发。阶段验收后的 [ADR-0047](../../../wiki/decisions/0047-adopt-taskflow.md) 确定长期采用 Taskflow，保留单一通用执行器，移动真机验收独立跟踪。
- [C++ 规范](../../../wiki/foundation/cpp-guidelines.md) 与 [构建规范](../../../wiki/foundation/build-system.md) 适用。保留 RTTI，禁用异常。公共可失败入口用 `[[nodiscard]]`、`pg::Result<T>` 或 `pg::Status`。新增和修改的 CMakeLists.txt 要求 `cmake_minimum_required(VERSION 4.0)` 并检查 Clang。两个新 Runtime Module 各自单库，第三方仅私有使用，宿主工具继续独立。禁止 Game/Server 链接 AssetTools、DDC 或 PanguBuiltinCook。
- Task 不依赖资产和读取实现。Asset 只依赖 Foundation、Task、必要的 Module 保护，不依赖 EngineHost、ECS、Input、Renderer、Window、Editor、Forge 或导入器。EngineHost 不反向链接 Asset。上下文显式传递，无全局管理器、隐式 I/O、脱管线程或锁内用户回调。
- 保留 Catalog v1、现有入口、默认旧 Game 和 Modular Editor。首版仅 `(ProductId, Main, 0)` 与 `(Package, InputIndex, 0)`。CPU Ready 与 GPU Ready 分开。阶段 5 做完整 OriginGame 副本、Renderer 上传与设备恢复，阶段 6 迁移编辑器和退役旧入口，阶段 7 做 DLC，阶段 8 做容器及流送。
- 按 [Tests 维护规范](../../../Tests/README.md) 记录测试。宿主使用 Windows 的 `Build/Windows`、Ubuntu/Mac 的 `$HOME/PanguEngineBuild/Linux` 和 `$HOME/PanguEngineBuild/macOS`。Android 为 `Build/Android`，iOS 为 `$HOME/PanguEngineBuild/iOS`。正式运行只依赖纳入版本控制的源码和固定依赖。临时产物仅进本计划的 SDD 工作区，验收后归档必要结论再清理。

## Review Focus

1. 单 Worker、就绪队列已满时，宿主同步加入已有 Hard 链。不得等待自身回调、偷跑无关 Gameplay 或泄漏提权。任务 2、6、11。
2. 同一产品路径和内容相同但宿主或来源已换。旧完成只能清理自身，不能误交给新请求。任务 4、5、8、13。
3. 两个 World 的请求重合，发起者先退出。剩余请求能取得同一结果，已移交句柄仍有效。任务 10、11、14。
4. 更新核算后、提交前新增 Worker 借用。必须复查峰值与释放收益，旧父借用只见旧子载荷。任务 9、13。
5. Loader 代码即将卸载，最后一个借用在非宿主线程释放，回调已撤销。最终析构恰好一次且早于代码解锁。任务 7、14。

---

## 前置核对与实施顺序

| 项目 | 在基线核到的事实 | 实施决定 |
| --- | --- | --- |
| CPU | 根 [CMakeLists.txt](../../../CMakeLists.txt) 没有 Runtime/Task、Runtime/Asset 或 Taskflow 目标。The Forge 自带调度代码不提供 Pangu 的 Module 寿命契约 | 任务 1–3 独立交付可测的 `Pangu::Task`，完成门槛 A |
| IO | [Entry.cpp](../../../Source/Runtime/ProjectHost/Deployment/Entry.cpp) 的 `ReadBlock` 通过 `ReadVerified` 同步定位并核对长度、摘要。[FileSource.h](../../../Source/Runtime/ProjectHost/Deployment/FileSource.h) 支持固定文件根与包回调。不存在等待者、优先级或取消协议 | 任务 4–6 接自有批次和有界队列，避免二次哈希，完成门槛 B |
| 数据边界 | [Entry.h](../../../Source/Runtime/ProjectHost/Deployment/Entry.h) 的 Startup 引用 Window、Input 类型。[CatalogSet.h](../../../Source/Runtime/ProjectHost/Deployment/CatalogSet.h) 持有 Product、VirtualKeys、Blocks 与外部声明 | 由 ProjectHost 投影不可变目录与读取能力，启动设置留在外层。工具和普通旧图不新增 Runtime 依赖 |
| 装配 | [EngineHost.h](../../../Source/Runtime/EngineHost/Public/EngineHost.h) 可 InspectDeclarations、AcquireModuleUse。已有 DeclareData、DeclareFactory、ScopeBuildContext::Own 和 ScopeBorrow。三平台 Stage 启动目前都先解码、后启动 Host | 复用声明事务，补窄的代码保护桥。分开打开入口与 Host 内加载，严格逆序关闭 |
| 项目 | [OriginGame/Project.toml](../../../Projects/OriginGame/Project.toml) 仍用旧登记，没有持久项目 id。真实 [Gameplay.input.json](../../../Projects/OriginGame/Assets/Input/Gameplay.input.json) 为 v1，Stage 夹具使用 v2 `.input` | 任务 15 加入只读 OriginGame 输入对照，用测试根副本和真实键盘动作。原项目清单、资产、启动命令不改 |

### 本次预检证据

- [上游 v4.1.0](https://github.com/taskflow/taskflow/releases/tag/v4.1.0) 的标签经 `git ls-remote` 核对为 `45366fe5bc4f2f8ec9aa590b40c504e296886865`，采用 [MIT 许可](https://github.com/taskflow/taskflow/blob/45366fe5bc4f2f8ec9aa590b40c504e296886865/LICENSE)。[错误处理](https://github.com/taskflow/taskflow/blob/45366fe5bc4f2f8ec9aa590b40c504e296886865/taskflow/core/error.hpp) 在 `TF_DISABLE_EXCEPTION_HANDLING` 下会把 `TF_THROW` 转为终止。必须在调用前排除非法参数，不能拿它传播业务错误。
- Windows Clang 23.1.5，使用现有 Release 图的 C++23、动态 CRT、预包含上下文、`-fno-exceptions -frtti -DTF_DISABLE_EXCEPTION_HANDLING=1` 做隔离探针。分别用 1 和 4 个 Worker 执行两节点依赖，再投递 256 个 `silent_async` 并 `wait_for_all`。两轮后继均读到 1，最终计数均为 257。格式和定向静态检查通过。未验证调度策略、取消、卸载、移动端或性能。此结果不替代门槛 A。
- 使用已有 Windows 阶段 3 二进制，内层 `DeploymentRead.*` 6/6 通过。根预设筛选启动组时，CTest 在 ECS 或 Foundation 的用例发现步骤超时，Input 子图也在 World 测试发现时超时。直接运行 `PanguInputIntegrationTests.exe --gtest_filter=StageStartup.*` 6/6 通过。这里没有运行阶段 4 新代码，门槛 B 仍未通过。

### 路径和通用约定

| 前缀 | 仓库相对路径 | 职责 |
| --- | --- | --- |
| T | `Source/Runtime/Task` | 任务协议、CPU 后端 |
| A | `Source/Runtime/Asset` | 身份、IO、记录、调度、预算、更新 |
| H | `Source/Runtime/ProjectHost` | 从阶段 3 入口到资产输入的适配 |
| P | `Source/Runtime/Application` | 组装、渲染产品的 CPU 适配、关闭 |
| E / I | `Source/Runtime/ECS` / `Source/Runtime/Input` | 领域 Loader |
| U / V | `Tests/Task` / `Tests/Asset` | 正式测试与可控夹具 |

`{h,cpp}` 表示同名两个文件。T 用 `pg::task`，A 用 `pg::asset`。签名略去命名空间、导出宏和 `[[nodiscard]]`。`Bytes` 为 `std::vector<std::byte>`，`ByteView` 为只读字节 span，`Clock` 为 `std::chrono::steady_clock`。`Priority` 共用 Task 定义。ID、票据和计数器均须检查溢出。测试片段为 GoogleTest 断言，所列观测量须由本步夹具从实际接口、同步点或生命周期计数取得。测试专用可控后端只替换外部输入与完成顺序。

下游新增的接口不能作为早期任务的编译前提，接口演进时同步调整测试。每个新增源在同任务登记到所属 CMakeLists.txt。根图按 `pangu_add_owned_subdirectory` 接 Runtime 与第三方。真实 Module 参照现有 Input 使用 `pangu_module_library_type`、`pangu_configure_module`、`pangu_export_module_query`，支持 Modular 和 Monolithic。新测试以 `pangu_register_gtest` 登记，`PanguTaskTests` 和 `PanguAssetTests` 均接 `pangu_stage_host_runtime`。线程用例标 `REQUIRES threads`，动态夹具另标 `subprocess`，跨编译沿用根图的交叉测试边界。

### 红绿与提交

下列代号在每个任务中复用。Windows 从根目录执行，接线变化先配置，红绿各先构建。红须命中新缺口，允许新增 API 缺失导致的编译失败。空筛选、旧二进制、测试发现超时和缺 SDK 均无效。绿须退出 0 且列出新增用例。绿灯后每项只提交该任务文件，审查暂存差异并勾选该任务。每项使用实际编译数据库执行 `clang-tidy -p`，对修改的自有文件执行 `clang-format --dry-run --Werror`，提交前 `git diff --cached --check`。命令中的正则按新增的套件前缀匹配。

```powershell
cmake --preset windows-tests
cmake --build --preset windows-full
# T
ctest --preset windows-full -R 'TaskBackend[.]|TaskGraph[.]|TaskLifetime[.]' --no-tests=error --output-on-failure
# I
ctest --preset windows-full -R 'AssetSource[.]|AssetIo[.]' --no-tests=error --output-on-failure
# A
ctest --preset windows-full -R 'Asset(Loader|Record|Budget|Request|Sync|Batch|Domain|Update|Close|Host|Origin)[.]' --no-tests=error --output-on-failure
# R
ctest --preset windows-full -R '^(BuildTools[.]PanguBuildTool[.]AssetStage|BuildTools[.]PanguBuiltinForge[.]Cook|Input[.]IndependentProject|Input[.]Deployment|Renderer[.]Headless)$|StageStartup[.]|InputParity[.]|MobileInput[.]' --no-tests=error --output-on-failure
```

移动编译和最终链接记为 M。按 [MobileLink 命令](../../../Tests/BuildSystem/README.md) 对 Android、iOS 各跑 Modular 和 Monolithic，真实查询函数必须被消费。基准记为 B，执行 `cmake -P Benchmarks/RunAcceptance.cmake`，另按任务 3 单独实测。测试配置变更后确认分类和独立链接检查能发现相应目标。

### Task 1　建立独立 Task 模块并固定 Taskflow 版本

**Files**　新增 `Source/ThirdParty/Taskflow/{CMakeLists.txt,README.md,Repo}`、`T/CMakeLists.txt`、`T/Public/{TaskModule,TaskScheduler,TaskError}.h`、`T/Private/{TaskModule,TaskScheduler,TaskflowExecutor}.cpp`、`U/{CMakeLists.txt,TaskBackendTests.cpp}`。修改 `.gitmodules`、根及 `Tests/CMakeLists.txt`、`wiki/foundation/third-party.md`。

**Interfaces**　`TaskScheduler::Create(SchedulerDesc) -> Result<std::unique_ptr<TaskScheduler>>`、`Submit(TaskDesc) -> Result<TaskHandle>`、`PumpCompletions(std::size_t limit) -> Result<std::size_t>`、`TryClose() -> Status`。`SchedulerDesc` 含 Workers、Capacity，首版实施范围分别为 1–256 和 1–65536，越界在构造后端前拒绝。`TaskState` 取 kQueued、kRunning、kSucceeded、kFailed、kCancelled。`TaskDesc` 拥有 `std::move_only_function<Status(std::stop_token) noexcept>` 工作体与 `std::move_only_function<void(TaskOutcome) noexcept>` 宿主完成项。`TaskOutcome` 含终态与按值错误。`TaskHandle` 仅移动，`Inspect() const -> TaskState`、`Cancel() -> Status`。Task 运行时类型不暴露第三方。

- [x] **1.1** 注册 `TaskBackend.NoExceptionsAndDrain`。静态确认禁用异常且有 RTTI。用 1、4 个 Worker 分别在容量 512 的调度器各跑 256 个成功体与一份显式业务错误，主线程排空。T 红应缺 `TaskScheduler`。
```cpp
EXPECT_FALSE(zeroWorkers);
EXPECT_FALSE(zeroCapacity);
EXPECT_EQ(succeeded, 256U);
EXPECT_EQ(failed, 1U);
EXPECT_EQ(hostNotifications, 257U);
EXPECT_EQ(workerNotifications, 0U);
```
- [x] **1.2** 以预检的 SHA 和 MIT 声明接固定 gitlink，`ThirdParty::Taskflow` 为 INTERFACE，只有 T 的私有源见 `TF_DISABLE_EXCEPTION_HANDLING=1`。配置期间不联网。T 导出 `Pangu::Task`、`PG_TASK_API` 和 `QueryTaskModule`，按现有 ModuleIdentity 分配未占用 ID。查询与注册不创建线程。
- [x] **1.3** 将后端隔离在 TaskflowExecutor。显式校验 Worker 范围、容量、空执行体和关闭状态，再构造 Executor、投递 `silent_async`。审查选中路径所有 `TF_THROW` 前提，禁止宿主调用要求 Worker 上下文的 `corun`。先占用工作和完成槽，再让工作可见。拒绝无通知。执行体结束、完成项交付和捕获析构分别计数。
- [x] **1.4** 运行 T，验证业务错误经 Status 返回，重复创建、排空、关闭 100 轮后计数归零。确认其他 Module 的编译命令没有 Taskflow 宏和头路径。
- [x] **1.5** 提交 `feat: 接入无异常任务调度模块与私有执行后端`。

### Task 2　实现有界前置图、取消和定向推进

**Files**　新增 `T/Private/{TaskGraph,ReadyQueue}.{h,cpp}`、`U/TaskGraphTests.cpp`，修改 `T/Public/TaskScheduler.h`、`T/Private/TaskScheduler.cpp` 和 T、U 构建文件。

**Interfaces**　TaskDesc 加 `std::vector<TaskTicket> Prerequisites` 和 `Priority`。`Priority` 从高到低为 kCritical、kHigh、kNormal、kLow、kBackground。下文省略枚举前缀 k。`TaskHandle::Ticket() const -> TaskTicket` 返回带调度器域及代次的值。`SetPriority(TaskTicket, Priority) -> Status`、`Advance(TaskTicket) -> Result<Progress>`、`Wait(TaskTicket, Clock::time_point deadline) -> Result<TaskOutcome>`。`Progress` 区分已完成、有进展、待外部事件、取消，错误走 Result。

- [x] **2.1** `TaskGraph.FanInOnClose`、`DirectedWait`、`BoundedFairness` 用 1 Worker、容量 4，A、B 汇入 C，C 指向 D。阻塞 A 后验证第五次提交拒绝，再让 A 失败、B 取消并关停。另测 A 成功、B 取消，多前置乱序失败，T 红。
```cpp
EXPECT_EQ(cRuns + dRuns, 0U);
EXPECT_EQ(cFailure, aFailure);
EXPECT_EQ(dNotifications, 1U);
EXPECT_EQ(cancelOnlyDescendants, 2U);
EXPECT_EQ(inlineCallbacks, 0U);
EXPECT_EQ(unrelatedBodiesAdvancedByWait, 0U);
```
- [x] **2.2** 在图锁内验证前置均已接纳且属本调度器。只允许新节点指向已存在的前置，去重边，拒绝跨域和失效凭证。全部前置终结后以声明顺序选首错，失败优先于取消，跳过的任务也终结一次。已运行体仅请求协作停止。终态与取消共用一次裁决。
- [x] **2.3** Pangu 自持五级 FIFO 就绪队列，后端最多领取 Worker 数量的运行许可，已入队可升降。首轮策略选每连续 8 次按优先级出队后，下一次选全队最老的可运行项。同步调用只跟踪目标闭包，禁止在锁内执行用户代码或等候 Worker 自身。用进度序号加谓词等待防丢唤醒，目标无进展或重入返回明确错误。等待不交付外部通知。
- [x] **2.4** T 绿。额外断言失效票据、Worker 等同池、回调内再次提交、取消与完成竞争、队满时关闭、无其他旧项的单一 Background 在第 9 次内开始。由屏障控制先后，无 sleep。
- [x] **2.5** 提交 `feat: 支持任务前置传播与定向推进`。

### Task 3　验证后端寿命、平台与成本（门槛 A）

**Files**　新增 `U/TaskLifetimeTests.cpp`、`U/Fixtures/TaskProvider.cpp`、`Benchmarks/Task/{CMakeLists.txt,TaskBenchmarks.cpp,README.md}`，修改 T、U 构建文件、`T/Public/TaskScheduler.h`、`T/Private/TaskScheduler.cpp`、`Benchmarks/{CMakeLists.txt,RunAcceptance.cmake,README.md}`、`Tests/BuildSystem/MobileLink/CrossCompileTests.cmake`、`wiki/core/task-system.md`。

**Interfaces**　`TaskDesc` 增加仅移动 `TaskProtection`，由提交者在宿主取得 `ModuleUse`、`ModuleCodePin`，访问具体实例的执行体另持 `ScopeBorrow<T>`。`BeginClose() -> Status` 幂等停止接纳，`InspectCounts() const -> TaskCounts` 提供排队、执行、待交付和待析构数。T 可依赖 Module 寿命类型，不能获取 EngineHost。

- [x] **3.1** `TaskLifetime.UnloadAndRetry` 在动态夹具的排队、执行、待回调、捕获析构处逐一停住，另测撤销回调。先跑 T 确认保护缺口。
```cpp
EXPECT_TRUE(unloadBusy);
EXPECT_EQ(callbacksAfterRevocation, 0U);
EXPECT_EQ(destroyedCaptures, 1U);
EXPECT_LT(destroySequence, unpinSequence);
EXPECT_EQ(remainingProtections, 0U);
EXPECT_TRUE(secondClose);
```
- [x] **3.2** Submit 的失败路径和已接纳工作都先析构执行体、结果及捕获，再释放借用、业务使用与代码保护。通知可撤销但内部清理不可省略。TryClose 仅在排空后 join，仍有未交付项时返回 Busy 供宿主继续推进。
- [x] **3.3** B 登记 `PanguTaskBenchmarks`，在 `Benchmarks/Task/README.md` 写明每种模式运行 `PanguTaskBenchmarks --benchmark_repetitions=10 --benchmark_out=<本机结果文件> --benchmark_out_format=json`。每组先预热，再对 1 和 4 Worker 各做 10 轮、每轮 10000 个空体、链及扇入任务。使用同机串行和直连同版后端作对照，输出每任务耗时、吞吐、排队 P95/P99、峰值分配和退出耗时。验证提交数等于终态数，干跑不代替实测。记录设备、配置、样本、排队上限和未抢占情况。
- [x] **3.4** T、B、M 绿。移动链接夹具显式引用 Task 查询和一次创建/关闭，查真实最终链接，禁止只检查静态归档。记录三桌面两种链接模式、移动两种模式及可用设备证据。若无异常、等待、取消或排空无法满足，保留失败用例和替代评估，回到 1–2 修正后再过门槛。
- [x] **3.5** 提交 `test: 验证任务后端寿命与五平台接线`。

### Task 4　从阶段三投影固定来源，建立独立 Asset 模块

**Files**　新增 `A/CMakeLists.txt`、`A/Public/{AssetModule,AssetIdentityTypes,AssetSource,AssetError}.h`、`A/Private/{AssetModule,AssetSource}.cpp`、`H/Deployment/AssetSourceAdapter.{h,cpp}`、`V/{CMakeLists.txt,AssetSourceTests.cpp,AssetFixture.h}`。修改根、`Tests/CMakeLists.txt` 和 `cmake/PanguApplication.cmake`。

**Interfaces**　`pg::asset::ProductId` 由 16 字节非零 AssetId 与 `uint32_t SubId` 组成，主产品为 0。`ChunkId` 沿用产品主块与包级索引的判别语义。`MakeAssetSource(std::shared_ptr<const deployment::DeploymentView>) -> Result<AssetSource>` 只在 H 的消费侧定义。`ProductInfo` 是目录投影的拥有型产品值。AssetSource 拥有规范化产品、依赖、键、安装状态和块表，内部读取函数 `ReadStored(ChunkId, uint64_t limit) const -> Result<Bytes>` 只读未验摘要的物理字节。每次独立接纳分配不可复用的内部 `BatchId`，同视图的所有请求复用该值。

- [x] **4.1** `AssetSource.PinnedRoots`、`AssetSource.PackageIndex` 和 `AssetSource.NoReverseLink` 复用真实 `OpenDeployment` 与可计数包源。在相同 Catalog 和相同相对路径下构造不同物理根，打开 B 后从 A 读。先跑 I 确认缺少投影接口。
```cpp
EXPECT_NE(batchA, batchB);
EXPECT_EQ(oldReadRoot, rootA);
EXPECT_NE(mainChunk, inputIndexChunk);
EXPECT_EQ(readsAtOpen, 0U);
EXPECT_FALSE(assetLinksInputOrRenderer);
```
- [x] **4.2** A 导出 `Pangu::Asset`、`PG_ASSET_API`、`QueryAssetModule`。明确分配独立 ModuleId。公共头不包含 H 的头或开发侧 AssetIdentity.h。用真实无窗口链接命令及头依赖核对禁用边。测试夹具中才接入 H 的适配器与目录源码。
- [x] **4.3** 投影保留完整 ProductId、稳定 Kind、编码和版本、可选键、Owner、Provider、每条字段策略与外部声明。Catalog v1 的 `location` 是 `Local` 或 `External`，`scope` 为 `Runtime`。不得把 `location` 当字段指针，保留条目序号、重复次数，读取领域 Recipe 后再关联具体位置。用目录序号和 `BlockMemberPath` 预计算相对定位，复用绑定后的 `Source::Read`，不再拼物理根或重开 Current.json。每个来源拥有后端及其代码保护。只在 H 内保留窗口和映射设置。构造时拒绝错误 ID、未知块和缺席的必需提供方。已声明但未安装的 Soft External 保留未安装状态，不制造产品。
- [x] **4.4** I、R 绿。同步兼容入口 `ReadBlock` 保留原验证；新 IO 读取未验证块只能交给下一任务的校验步骤。测试同时检查单域、多域、相同 AssetId 的 0、1、3 三项、缺 2 和大小写别名。
- [x] **4.5** 提交 `feat: 接入独立资产模块和固定块来源`。

### Task 5　实现同批整块合并与独立取消

**Files**　新增 `A/Private/{IoDispatcher,BlockRead,IoQueue}.{h,cpp}`、`V/{AssetIoTests.cpp,ControlledSource.h}`，修改 A、V 构建文件。测试通过私有测试支持目标复用相同实现，不能向公共接口暴露内部批次选择。

**Interfaces**　`IoDispatcher::Request(const AssetSource&, ChunkId, Priority, BlockCompletion) -> Result<ReadTicket>`、`Reprioritize(ReadTicket, Priority) -> Status`、`Cancel(ReadTicket) -> Status`、`Advance(ReadTicket) -> Result<Progress>`、`BeginClose() -> Status`、`TryClose() -> Status`。`BlockCompletion` 交付 `Result<BlockLease>`，BlockLease 只读且拥有受保护存储。`ReadTicket` 同时标识操作尝试和单个等待者。操作容量与等待者容量由宿主显式提供，任务 6 必须允许一个操作和至少两个等待者。等待者容量不足只拒绝新增订阅，不能取消已有读取。

- [x] **5.1** `AssetIo.SharesAndDemotes`、`LateCompletion` 在物理读取前插入屏障。先后以 Background、High、Critical 订阅，按相反顺序取消后两者。再让全部取消的旧物理操作晚于同键重试完成。I 红。
```cpp
EXPECT_EQ(physicalReads, 1U);
EXPECT_EQ(logicalChecks, 1U);
EXPECT_EQ(afterCritical, Priority::kHigh);
EXPECT_EQ(afterHigh, Priority::kBackground);
EXPECT_EQ(oldAttemptDeliveriesToRetry, 0U);
EXPECT_EQ(remainingNotifications, 1U);
```
- [x] **5.2** 以管理器域内的 BatchId、ChunkId 和固定输入身份合并。登记时冻结实际根、路径、大小及摘要。表中活动尝试、每个等待者的交付权分开管理。最后一人取消才请求底层停止，迟到结果仅释放原尝试。排队项随活跃等待者升降，连续高压沿用任务 2 的防饥饿策略。
- [x] **5.3** 使用有界专用阻塞读取队列，默认一个受宿主管理的读取线程。读前检查可表示的长度，先在 IO 层申请按字节计的临时预留（任务 9 接入统一账本）。摘要交给 Task，按 `ContentSha256` 校验一次原始逻辑字节，失败不交付载荷。把结果投递给所属宿主的内部队列。禁止 IO 线程进入 Loader 或 Gameplay。队满拒绝时不得留下票据、预算或回调。
- [x] **5.4** I、T 绿。覆盖不同域、同字节异批次、零长度、短读、尾随、同长损坏、权限错误、重试、各阶段取消和关闭；实际读取和摘要计数从后端取得。
- [x] **5.5** 提交 `feat: 合并固定来源的整块读取并独立取消等待者`。

### Task 6　证明单 Worker 下的整块进度与排空（门槛 B）

**Files**　新增 `V/AssetIoProgressTests.cpp`，修改 `A/Private/IoDispatcher.{h,cpp}`、`V/CMakeLists.txt`、`Tests/BuildSystem/MobileLink/CrossCompileTests.cmake`、`wiki/runtime/io-system.md`。

**Interfaces**　`IoDispatcher::Wait(ReadTicket, Clock::time_point deadline) -> Result<BlockLease>` 复用 Request 和 Advance；`Inspect() const -> IoCounts` 返回读、校验、等待者、在途和待交付计数。携带可等待的进度序号，唤醒后重查谓词。宿主才能推进内部完成。

- [x] **6.1** `AssetIo.OneWorkerTakeover` 和 `DrainAfterCancel` 用一个 CPU Worker、一个阻塞读取线程、容量 1。对已占队列的同一块附加等待者，另一块触发拒绝。先跑 I 观察缺失的目标推进与回收行为。
```cpp
EXPECT_EQ(syncBytes, asyncBytes);
EXPECT_EQ(readerStarts, 1U);
EXPECT_EQ(hashStarts, 1U);
EXPECT_EQ(unrelatedCallbacks, 0U);
EXPECT_TRUE(firstCloseBusy);
EXPECT_EQ(reservedAfterDrain, 0U);
```
- [x] **6.2** 物理操作容量与等待者容量分开。为已接纳的后继校验留出推进途径，不能在占满的同一 Worker 上递归等待。等待只让目标链经过物理读取、校验和内部交付。不可重入与无进展返回明确错误，原异步等待者仍有效。
- [x] **6.3** 先停接纳并撤销上游，保持读取器、Task 和内部队列可用，排空读后校验及交付后再释放。运行同一测试向量通过内存、桌面文件及仿压缩短读包。M 增加 Asset 查询与真实调用，Android 与 iOS 分别记录包内读证据。
- [x] **6.4** T、I、M 绿。用计数证明无重复读取、双重哈希或重复通知，背景请求最终完成。门槛 A、B 的宿主证据与移动端编译、链接、设备状态分别写入验收表。
- [x] **6.5** 提交 `test: 验证单工作线程下的块读取接管与关闭`。

### Task 7　用 Module 声明事务接入 Loader

**Files**　新增 `A/Public/AssetLoader.h`、`A/Private/LoaderRegistry.{h,cpp}`、`P/Private/AssetLoaderBridge.{h,cpp}`、`V/{LoaderRegistryTests.cpp,Fixtures/LoaderProvider.cpp}`。修改 `Source/Runtime/EngineHost/Public/HostServiceAccess.h`、`Source/Runtime/EngineHost/Private/EngineHost.cpp` 及所属构建文件。

**Interfaces**　`DeclareLoader(module::RegistrationContext&, const LoaderDeclaration&, module::ScopeFactory) -> Status`。声明拥有 Kind、Encoding、MinVersion、MaxVersion、FactoryId，Owner 来自注册事务。`LoaderRegistry::Resolve(const ProductInfo&) -> Result<LoaderLease>`。`LoaderOps` 提供 `Estimate(const ProductInfo&) -> Result<Footprint>`、`Decode(const DecodeInput&) -> Result<DecodedPayload>`、`Finalize(DecodedPayload, DependencyView) -> Result<PreparedPayload>`。DecodeInput 包含产品描述、块租约及停止令牌。DependencyView 仅借用已就绪的 Hard 子载荷，Finalize 返回前转移所需持有。Footprint 报告常驻和额外暂存字节。两种 Payload 均为带提供方销毁函数与代码保护的仅移动值。

- [x] **7.1** `AssetLoader.DeclarationTransaction` 用真实注册事务制造缺工厂、重复声明、版本 [1,2] 与 [2,3] 重叠、错误 Owner 和两个宿主。A 红。
```cpp
EXPECT_FALSE(overlap);
EXPECT_EQ(visibleAfterFailure, 0U);
EXPECT_NE(firstInstance, secondInstance);
EXPECT_EQ(implicitModuleStarts, 0U);
```
- [x] **7.2** `DeclareData` 只复制版本化元数据，工厂经 `DeclareFactory` 与 Host Scope 的 `Own` 提供同一协议类型的实例。按 Kind、Encoding 和闭区间解析唯一 Loader。只接纳已激活贡献，记录已选装载代次，失败撤销全部本次贡献。
- [x] **7.3** Application 注册桥读取 `InspectDeclarations`。在现有 HostResourceAccess 上补 `TryPin(const EngineHost&, ModuleId) -> Result<ModuleCodePin>`，使用 CheckedManager、Find、TryPinForBusiness 并校验预期代次。每个宿主域只在宿主线程通过 `AcquireModuleUse`、ScopeAccess::TryBorrow 与代码 Pin 组装 LoaderLease。Worker 只使用已取得的保护，不能并发查询 EngineHost。注册表不长期持有业务使用权。
- [x] **7.4** A 绿。验证未使用时可卸载，拒绝无 Loader 的候选，已退出提供方的工厂不可重入。无窗口测试用实际 ModuleManager 和独立 Host 桥接夹具，直接编入同一桥接源码，不链接整个图形宿主。
- [x] **7.5** 提交 `feat: 通过宿主声明事务解析领域资产加载器`。

### Task 8　建立稳定记录、软引用、强弱句柄与借用

**Files**　新增 `A/Public/{AssetManager,AssetRef,AssetHandle,AssetBudget}.h`、`A/Private/AssetManager.cpp`、`A/Private/{RecordTable,Payload}.{h,cpp}`、`V/AssetRecordTests.cpp`。修改 A、V 构建文件。

**Interfaces**　`AssetManager::Create(ManagerDesc) -> Result<std::unique_ptr<AssetManager>>`，描述拥有来源、宿主域、预算配置、Loader 访问入口并显式借用长寿命的 TaskScheduler。此步先声明 `BudgetLimits{Resident, ReplacementExtra, Hard}` 三个 uint64_t 字段，任务 9 实现准入。`AssetRef<T>` 提供 `IsNull()`、`GetProductId()`、`IsValid(manager)`、`IsPending(manager)`、`Get(manager) -> Result<AssetHandle<T>>`、`ResetWeakPtr()`、`Reset()`。`AssetHandle<T>::Share() const -> Result<AssetHandle<T>>`、`Weak() const -> AssetWeakHandle<T>`、`Borrow() const -> Result<AssetBorrow<T>>`。`AssetWeakHandle<T>::Lock() const -> Result<AssetHandle<T>>`，失效返回空，关闭返回错误。Borrow 仅在自身存活期间提供只读访问。

- [x] **8.1** `AssetRecord.IdentityAndLifetime`、`WeakPromotionRace` 用私有记录夹具经正式提交原语安装产品。同一 AssetId 的 0、1、3 三条记录，两个管理器，同槽退役复用。A 红。
```cpp
EXPECT_TRUE(empty.IsNull());
EXPECT_TRUE(unloaded.IsPending(manager));
EXPECT_EQ(readsFromQueries, 0U);
EXPECT_EQ(liveProducts, 3U);
EXPECT_EQ(firstRevision, 1U);
EXPECT_FALSE(stalePromoted);
EXPECT_NE(currentGeneration, retiredGeneration);
```
- [x] **8.2** 每宿主按完整 ProductId 唯一建记录。未加载、加载中、Ready、Idle、失败及 Retiring 明确区分。以稳定 Kind 和已登记类型契约校验 T，禁止把任意同名类型强转。强句柄、借用仅移动，软引用与弱句柄可复制。软引用序列化和散列只看 ProductId，弱缓存核对域、身份、Kind、槽和 Generation。只查询不启动任务，已知错型返回错误。
- [x] **8.3** 记录与不可变载荷分离。借用固定精确载荷与其依赖保护。弱提升和退役使用同一线性化点，Idle 可提升，Retiring 不得复活。弱句柄不延长宿主寿命。最后释放允许在任意线程发生，只安排宿主回收。计数到上限时停用该槽或拒绝新操作。
- [x] **8.4** A 绿。用静态断言固定拷贝、移动约束。屏障交错复用槽位、跨管理器缓存、跨帧移动借用、清除软缓存和宿主销毁后 Lock，检查无悬垂访问。
- [x] **8.5** 提交 `feat: 引入稳定资产记录和受保护的跨帧借用`。

### Task 9　实行 CPU 预算与可回收闭包核算

**Files**　新增 `A/Private/{BudgetLedger,Residency}.{h,cpp}`、`V/AssetBudgetTests.cpp`。修改 AssetManager、RecordTable、BlockRead 及 A、V 构建文件。

**Interfaces**　`BudgetLimits{Resident, ReplacementExtra, Hard}` 分别表示 R、B、H。`Reserve(const ReservationPlan&) -> Result<Reservation>`、`Recheck(const Reservation&) -> Status`。`AssetManager::TryUnload(ProductId) -> Status`。`TrimIdle(uint64_t targetIdleBytes) -> Result<uint64_t>`、`ClearIdle() -> Result<uint64_t>` 返回实际释放量，`Inspect() const -> AssetStats`。已有 IO 预留并入同一 Ledger，不重计底层字节。

- [x] **9.1** `AssetBudget.SharedParents`、`ReplacementPeak`。总量 10，两个调用方共享 6，再申请 5。替换用 R=100、B=30、H=130，把 70 换为 60。另设 H=120 和仍有旧借用。A 红。
```cpp
EXPECT_EQ(sharedCharge, 6U);
EXPECT_FALSE(heldSixPlusFive);
EXPECT_TRUE(afterLastRelease);
EXPECT_TRUE(replaceWithTwoStrongHandles);
EXPECT_EQ(physicalReadsAtHardRejection, 0U);
EXPECT_FALSE(replaceWithOldBorrow);
EXPECT_EQ(peakBytes, 130U);
```
- [x] **9.2** 校验 R ≤ H，单限额兼容为 R=H、B=0。普通准入占用与并发预留合计不得超过 R。替换同时满足峰值 ≤ H、峰值超过 R 的部分 ≤ B、提交后常驻 ≤ R。用受检加法，读取或分配前预留块、解码、暂存及重叠旧载荷。提交前复核保护，预估不足先补足差额。失败或取消等最后底层访问结束再归还。
- [x] **9.3** Idle 保留数据与必要依赖。优先考虑超过分类软预算的候选，再按 LRU 和可真正释放的依赖闭包计算，稳定 ProductId 破同序。共享子项只计一次，活跃父链、借用与在途项不计收益。所有入口和弱提升同步。Texture、Mesh、Audio、Animation、Others 和已配置的 Plugin 类别共享闲余额度。记录占用、预留、峰值、命中、持有来源及各阶段耗时，快照不增持。
- [x] **9.4** A、I 绿。加入 64 位溢出、并发争抢同一 B、两个闲置父共享子项、显式 Busy 与恢复。预算失败不缓存为内容失败，状态不变时推进 60 帧不能重复尝试。
- [x] **9.5** 提交 `feat: 按实际载荷与替换峰值管理资产预算`。

### Task 10　合并异步产品请求并执行 Hard 依赖图

**Files**　新增 `A/Public/AssetLoadHandle.h`、`A/Private/{RequestTable,LoadGraph,LoadAttempt}.{h,cpp}`、`V/AssetRequestTests.cpp`。修改 AssetManager、AssetRef、LoaderRegistry、Payload 和 A、V 构建文件。

**Interfaces**　`AssetManager::LoadAsync(LoadSpec, LoadOptions) -> Result<AssetLoadHandle>`，LoadSpec 拥有 ProductId 和期望 Kind，选项含调用方 ClientId、优先级、一次通知。此任务先提供 `OpenClient() -> Result<ClientId>` 和 `CloseClient(ClientId) -> Status`，任务 14 补齐关闭及提供方排空约束。`AssetRef<T>::LoadAsync(AssetManager&, LoadOptions) const` 委托同一入口。`Pump(std::size_t limit) -> Result<std::size_t>` 限宿主线程。`AssetLoadHandle` 仅移动，提供 `IsActive()`、`IsComplete()`、`Cancel() -> Status`、`Release()`、`Get<T>(std::size_t index = 0) const -> Result<AssetHandle<T>>` 和 `InspectItem(std::size_t) -> Result<LoadReport>`。

- [x] **10.1** `AssetRequest.ThreeConsumers`、`CancelAndRetry`、`MixedEdges`。预览和两个 World 同时请求同一材质，首个请求方退出并 Reset 软引用。对一份纹理保留不同位置的 Hard 和 Soft 字段。A 红。
```cpp
EXPECT_EQ(materialReads, 1U);
EXPECT_EQ(textureDecodes, 1U);
EXPECT_EQ(textureDependencyHolds, 1U);
EXPECT_EQ(survivingRequests, 2U);
EXPECT_EQ(callbacksInSubmit, 0U);
EXPECT_EQ(releasedAttemptPublications, 0U);
```
- [x] **10.2** LoadAsync 可从 Worker 调用，复制身份并占请求槽，宿主完成接纳与 Loader 保护取得。区分未安装 External、未知产品、错型、缺 Loader 和读取失败。检查 Hard 图、实际等待图与强持有图。相同目标去重等待及持有，同时保留每个字段的诊断位置。Soft 不触发读取。Hard 子项取全部活跃父和直接等待者的最高优先级，取消一路时递归重算。
- [x] **10.3** 每次尝试捕获域、Generation、批次与尝试号。IO → Task Decode → 必需子项 Ready → 宿主 Finalize → 原子发布 CPU Ready。禁止未声明依赖与 Worker 等待。失败仅撤销本次新增保护。取消最后等待者使当前尝试失效，旧完成不能清除新尝试。LoadReport 保存阶段、宿主域、ProductId、批次、Generation、Revision、尝试号、成员、期望及实际类型、字段链和底层原因。`Retry(const LoadReport&, LoadOptions) -> Result<AssetLoadHandle>` 仅显式重试仍匹配的失败，返回新尝试。故障缓存按来源及尝试匹配，成功读取后解码失败不逐帧重读原字节。
- [x] **10.4** 已命中也只在宿主推进点交付。Cancel 只撤销尚未完成的等待者，Release 或析构放弃未交付通知与请求持有。成功时完成且活跃可同时为真，反复 Get 获得独立强持有，错类型不消耗结果。验证回调中释放自身与提交另一请求。
- [x] **10.5** A、I、T 绿。补排队/解码/Finalize 前后取消、两次并发失败、恢复、混合环和 Soft 自环。失败诊断必须保留从场景位置至最终缺项的链。
- [x] **10.6** 提交 `feat: 合并资产加载并协调必需依赖与独立交付`。

### Task 11　接管同步请求并支持两种批量策略

**Files**　新增 `A/Private/{SynchronousLoad,BatchLoad}.cpp`、`V/{AssetSyncTests,AssetBatchTests}.cpp`。修改 AssetManager、AssetRef、AssetLoadHandle、LoadGraph 和 A、V 构建文件。

**Interfaces**　`AssetRef<T>::LoadSynchronous(AssetManager&) const -> Result<AssetHandle<T>>`、`AssetManager::LoadBatch(std::span<const LoadSpec>, BatchPolicy, LoadOptions) -> Result<AssetLoadHandle>`。省略策略的双参重载默认 `BatchPolicy::kAllOrNothing`，另一枚举为 `kAllowPartial`。批量返回前复制参数。

- [x] **11.1** `AssetSync.SingleWorkerTakeover` 复现 T01。单 Worker 预加载 Material 和 Hard Texture，另加独立等待者；宿主同步加入，同时取消预加载。`AssetBatch.OrderAndPartial` 以两成功一失败及重复产品验证。A 红。
```cpp
EXPECT_EQ(textureReads, 1U);
EXPECT_EQ(unrelatedNotifications, 0U);
EXPECT_EQ(priorityAfterCycle, previousPriority);
EXPECT_EQ(allDelivered, 0U);
EXPECT_EQ(partialDelivered, 2U);
EXPECT_EQ(batchCallbacks, 1U);
```
- [x] **11.2** 同步仅宿主线程，在目标上增加独立 Critical 等待者，传播至所有未完成 Hard 前置。管理器内部推进目标的 IO、CPU 前置、Finalize 及接纳。无活可做时等待目标进度信号。检测等待环、回调重入及无进展并提供拥有型错误。不在持锁区等待。任意退出都撤回临时提权，既有异步请求仍可交付。
- [x] **11.3** 批量按输入顺序保留逐项状态和诊断，重复项共享实际工作。全部结束后只通知一次。默认策略有失败时不交付任何句柄并归还本组新增持有；允许部分成功时可按索引反复领取。其他消费者不受影响。无 FailFast。
- [x] **11.4** A、I、T 绿。另测错误线程、全取消、等待队列满、命中回调延后、空批次和重入失败后的异步交付。队列拒绝不保留孤立任务。
- [x] **11.5** 提交 `feat: 支持宿主同步接管与分项资产加载结果`。

### Task 12　接入场景、映射和渲染资源的 CPU Loader

**Files**　新增 `E/Public/SceneAsset.h`、`I/Public/MappingAsset.h`、`P/Public/RenderAssets.h`、`E/Private/Content/SceneAssetLoader.cpp`、`I/Private/Content/MappingAssetLoader.cpp`、`P/Private/RenderAssetLoaders.cpp`、`V/AssetDomainTests.cpp`。修改 `E/Private/EcsModule.cpp`、`I/Private/InputModule.cpp`、`P/Private/ApplicationModule.cpp`、`H/StageStartup.cpp` 与相应构建文件。共享的纯封套规则从 `H/Deployment/RecipeEnvelope.h` 抽到 `Source/Runtime/Foundation/Public/AssetRecipeEnvelope.h`，为原包含点保留转接，工具图独立编译。

**Interfaces**　用任务 7 的 LoaderOps。领域各自提供 `RegisterSceneLoader`、`RegisterMappingLoader`、`RegisterRenderLoaders`，均为 `(module::RegistrationContext&) -> Status`。登记基线的 Scene / scene-recipe、InputMapping / input-recipe、Material / material-recipe、Mesh / geometry-tf、Texture / dds、ktx，首版编码版本区间为 [1,1]，未知版本在读取前拒绝。用单一的稳定类型声明将 Kind 与该领域的具体 C++ 类型关联，启用 RTTI 复核实际类型。CPU 产品分别对应只读 SceneRecipe 与资源引用表、MappingContext、材质描述、几何和纹理的格式化只读数据。在 E、I、P 的 Public 目录分别以 `SceneAsset.h`、`MappingAsset.h`、`RenderAssets.h` 提供领域产品类型和 Kind 适配。A 不包含这些领域头。独立 Input、ECS 的注册不能强制装配图形模块。

- [x] **12.1** `AssetDomain.HeadlessScene`、`MaterialFailureRollback`、`TwoReferencePolicies` 使用真实 Stage 封套、Material 与 mesh/texture 样本。对同一产品设置两个不同字段的 Hard、Soft 边，再去掉 Hard。A 红。
```cpp
EXPECT_EQ(defaultSceneMeshReads, 0U);
EXPECT_EQ(defaultSceneTextureReads, 0U);
EXPECT_EQ(explicitHardTextureReads, 1U);
EXPECT_EQ(sharedMeshReads, 1U);
EXPECT_EQ(deviceCreations, 0U);
EXPECT_EQ(holdsAfterFailure, originalHolds);
```
- [x] **12.2** 统一验证有界 PGSCENE、PGMATERIAL v1、Recipe 身份、资源令牌及依赖多重集。材质封套最多 256 字节，场景继续采用 `scene::kMaxSceneRecipeBytes + 128 + 128 × 目录依赖数` 的受检上限。ECS 调用 `scene::detail::DecodeSceneRecipe`，Input 使用 `input::content::DecodeRecipe`。同一份映射字节要分别符合索引的 `input::content::RecipeDigest`（uint64_t）和 Catalog 的 SHA-256，前者由输入领域验证，后者由 IO 验证。两者不能直接互比。解码不得再次读取文件或重复校验同一物理块。
- [x] **12.3** 默认场景的 Mesh、Material 是 Soft + Local + Runtime；材质基色纹理默认 Hard + Local + Runtime。以目录有效字段为准。纹理和网格验证实际编码、头部、尺寸、范围与截断，复用现有可独立检查的格式约束，禁止仅以扩展名判定。解码值与所借数据共寿命，独立 CPU 准备不创建设备。
- [x] **12.4** A、R 绿。对 T10 断言删掉 Hard 字段后 Soft 身份保持且不再阻止回收。覆盖未声明引用、场景原始 ID 被改、索引内未激活映射损坏、错误 Kind 和不支持的编码版本。检查头文件和链接依赖，独立 Input 图不得获得窗口和渲染依赖。
- [x] **12.5** 提交 `feat: 通过领域加载器装配无设备资产产品`。

### Task 13　按依赖组接纳变更并保护旧载荷

**Files**　新增 `A/Public/AssetUpdate.h`、`A/Private/{UpdateGroup,Retirement}.{h,cpp}`、`V/AssetUpdateTests.cpp`，修改 AssetManager、LoadGraph、BudgetLedger、Payload 和 A、V 构建文件。

**Interfaces**　`UpdateReason` 区分内容刷新、来源迁移与回退。宿主装配入口 `PrepareUpdate(AssetSource, UpdateReason) -> Result<UpdateTicket>`、`CommitUpdate(UpdateTicket) -> Status`、`AbortUpdate(UpdateTicket) -> Status`。稳定句柄提供 `Revision() const -> Result<uint64_t>`。领域为每个受影响的使用方提供可失败的准备、不可失败的提交与撤销，首版用可控 CPU 参与方验证协调协议。业务查询禁止指定来源或 Revision。

- [x] **13.1** `AssetUpdate.CrossFrameDependency`、`RejectMixedBatch`、`LatestAttemptWins`。T06 用两个 World 各持同一材质，Worker 持旧借用。A → B 更新时让第二个参与方失败，随后重试，再回退 A。A 红。
```cpp
EXPECT_EQ(revisionAfterFailure, 1U);
EXPECT_EQ(revisionAfterRetry, 2U);
EXPECT_EQ(revisionAfterRollback, 3U);
EXPECT_EQ(generationAfterRetry, originalGeneration);
EXPECT_EQ(oldBorrowTexture, textureA);
EXPECT_EQ(newBorrowTexture, textureB);
EXPECT_EQ(staleCommits, 0U);
```
- [x] **13.2** 从内容、有效依赖及来源差异生成受影响闭包。缓存具体子数据的父项加入同组，单持逻辑身份的父项不额外保留历史载荷。相交组串行并复核期望修订。候选只在私有视图准备，所有可失败工作及预算复核先完成；任一失败保留旧映射、旧来源和持有，拒绝候选独有的新产品。
- [x] **13.3** 宿主安全点以一次提交切换映射、准备结果和依赖绑定，强句柄、弱提升及软引用指向同一记录。内容或有效绑定变化只递增一次，纯重打包仅更新受保护的来源。旧借用继续沿原绑定读取。通知在提交后锁外交付，失败不回滚且不递归提交。
- [x] **13.4** A、I 绿。覆盖重叠两轮旧尝试最后返回、重复通知、重打包同字节、无关组部分成功、候选准备后新增借用使预算超限、旧依赖释放前不得计作可回收。真实多设备上传和 Fence 留阶段 5。
- [x] **13.5** 提交 `feat: 在宿主安全点提交资产依赖组与新来源`。

### Task 14　关闭请求方、Loader 与宿主

**Files**　新增 `A/Private/AssetShutdown.cpp`、`V/AssetCloseTests.cpp`，扩展任务 7 的 LoaderProvider、AssetManager、RequestTable、LoaderRegistry、Retirement 和 A、V 构建文件。

**Interfaces**　`OpenClient() -> Result<ClientId>`、`CloseClient(ClientId) -> Status`、`DrainLoader(module::ModuleId, DrainReport&) -> Status`、`BeginClose() -> Status`、`TryClose(DrainReport&) -> Status`。DrainReport 保存阻塞的产品、持有类型、数量、字节及提供方，诊断不增加持有。

- [x] **14.1** `AssetClose.WorldLeavesFirst`、`ProviderUnload`、`BusyAndRetry`。T07 用两个真实 Host 和可卸载夹具，分别卡住排队、执行、Idle、借用和完成通知。Worker 释放最后一个借用。A 红。
```cpp
EXPECT_EQ(closedWorldNotifications, 0U);
EXPECT_TRUE(previewResultStillUsable);
EXPECT_TRUE(busyWithBorrow);
EXPECT_EQ(destructions, 1U);
EXPECT_TRUE(destroyedOnHost);
EXPECT_LT(lastDestructor, codeReleased);
EXPECT_TRUE(retrySucceeded);
```
- [x] **14.2** 单客户关闭只撤销自己的交付、提权和请求持有，已转移的强句柄有效。禁止已进入排空的提供方通过缓存、Share 或 Lock 取得新使用。清退相应 Idle 父链、缓存与回调，保留活跃阶段的保护。先排空再提交 Module 卸载，不能在 Module 停止回调里等待自身业务使用权释放。
- [x] **14.3** 整体关闭幂等，禁止新加载、提升、注销后重试和新借用。已成功的请求继续保活至 Release。停止上游，保持宿主和两个执行资源可推进，排空块、校验、解码、候选、交付和剩余析构。仍有保护则 Busy，保留读取器供重试。完成后关闭 IO，再关 Task，最后由外层关闭 EngineHost。
- [x] **14.4** T、I、A 绿。覆盖回调撤销但捕获仍需析构、跨宿主弱引用、最后 Release 与 TryClose 竞争。每轮检查活跃任务、预算、队列和受保护 Module 均归零。
- [x] **14.5** 提交 `feat: 按请求方和提供方排空共享资产运行实例`。

### Task 15　接入实际 Host 并用 OriginGame 输入做可选对照

**Files**　新增 `P/Public/HostAssets.h`、`P/Private/HostAssets.cpp`、`V/{AssetHostTests.cpp,OriginInputTests.cpp,StageOriginInput.cmake}`。修改 `I/Public/InputAssets.h`、`I/Private/InputAssets.cpp`、`H/StageStartup.{h,cpp}`、`H/GameInputAssets.cpp`、`H/ProjectLaunch.cpp`、`H/AndroidGame.cpp`、`H/IOSApplication.mm`、`H/ProjectHost.h`、`H/CMakeLists.txt`、`cmake/PanguApplication.cmake`、P、V 构建文件和 `Tests/Input/StageStartupTests.cpp`。

**Interfaces**　`OpenHostAssets(engine::EngineHost&, AssetSource, BudgetLimits) -> Result<std::unique_ptr<HostAssets>>`。`HostAssets::Manager() -> AssetManager&`，同一 Host 重复装配返回冲突。`OpenStageView(const Path&, const DeploymentRequest&, deployment::Layout, std::string&) -> Result<deployment::DeploymentView>`。`LoadStageStartup(HostAssets&, const deployment::Startup&, std::string_view scene, std::string& diagnostic) -> Result<LoadedStage>`。LoadedStage 保留启动所需强句柄、场景与输入的领域结果。宿主外层持有固定来源直到本次会话排空。

- [x] **15.1** `AssetHost.TwoWorldsOneManager` 用真实 Host、两个 World 和无 World 的预览；另开第二个 Host。`AssetOrigin.Interact` 同时测作者输入与发布输入。先跑 A，确认现有 StageStartup 没有共享记录与任务计数。
```cpp
EXPECT_EQ(firstHostManagers, 1U);
EXPECT_EQ(secondHostManagers, 1U);
EXPECT_EQ(firstHostMappingDecodes, 1U);
EXPECT_EQ(secondHostMappingDecodes, 1U);
EXPECT_EQ(originAction, "OriginGame.Interact");
EXPECT_EQ(originalProjectChanges, 0U);
```
- [x] **15.2** 拆开启动时序。Host 前只打开并验证目录、读取窗口配置，保留命令行覆盖。Android 用现有 AAssetManager 回调，iOS 用 NSBundle 资源根。将 Task、Asset 查询加入 Stage 宿主实际装配清单。Host Ready 后解析 Loader 并启动调度，加载所有选中映射和命中场景，再交给已有输入会话和 Game。空选择或未命中继续交给 Game，坏入口不回退。
- [x] **15.3** 索引按 Package 块读一次，核对目录映射全集、顺序、优先级、RecipeMember 和摘要。在 `I/Public/InputAssets.h`、`I/Private/InputAssets.cpp` 从 LoadCookedMappings 拆出索引检查，提供 `ValidateCookedIndex(ByteView, std::span<const MappingId>, std::span<const MappingActivation>, std::string&) -> Result<std::vector<MappingMember>>`。MappingMember 包含 ID、RecipeMember 与 uint64_t Digest。把期望 Digest 作为当前来源的输入领域校验资料，先于首次映射请求安装，禁止绕过 Loader。复用这一检查并接收已解码的 MappingContext，避免 `LoadCookedMappings` 二次解码。保留旧入口兼容与零映射零读取。原场景键和 `.scene.json` 别名解析同一产品。按原生 Forge 约束继续传递已接纳的文件来源。
- [x] **15.4** 在 Application 装配层持有运行实例，ProjectHost 负责在宿主关闭前完成排空，所有提前返回路径采用相同次序。`RunProjectHost` 不能在资产 Busy 时销毁栈上 Host；跨帧宿主保留实例，作用域宿主在返回前释放消费者并泵完清理。iOS 显式 Stop 顺序保持一致。禁止进程全局静态表。
- [x] **15.5** `StageOriginInput.cmake` 只读 `Projects/OriginGame/Project.toml` 与 `Assets/Input/Gameplay.input.json`，提取 `00000000000000000000000000003000`、优先级 0 和完整 bindings。沿用阶段 3 夹具项目 ID，在用例目录将副本升级为 v2 `Gameplay.input`，保留真实 Keyboard.E、Gamepad.FaceSouth、Touch.Primary。通过正式 `stage-assets` 生产空场景加一份映射，断开副本源和缓存，测试进程使用 `OpenSession`、`SetFocus`、`Submit`、`BeginStep` 重放按下和释放 E，对照 v1 作者路径的同一动作轨迹。生产者与消费者使用不同进程，源文件摘要和 git 状态前后不变。
- [x] **15.6** A、R 绿。单独运行 `ctest --preset windows-full -R 'AssetOrigin[.]Interact' --no-tests=error --output-on-failure` 可复看该项目用例；它是 OriginGame 输入的可选验证，不把项目原件升级、Renderer 迁移或设备恢复计入本阶段。
- [x] **15.7** 提交 `feat: 在宿主中共享启动资产并验证原始项目输入`。

### Task 16　验收跨层契约并交接阶段 5

**Files**　修改 `Tests/README.md`、`wiki/core/task-system.md`、`wiki/runtime/io-system.md`、`wiki/runtime/assets.md` 和本计划。扩展 `V/AssetHostTests.cpp`、`Tests/BuildSystem/ProjectIntegration/{Desktop,Android,iOS}/AssetStageTests.cmake` 及 `Tests/BuildSystem/ProjectIntegration/StageGame.cpp.in`。若有实际架构取舍变更，同步相关 ADR。

**Interfaces**　沿用 T、I、A、R、B、M。阶段 3 的三份生产脚本保持从仓库根使用 `cmake -P` 直接执行。将 `AssetStats` 的真实快照接到夹具，在启动和关停前后核对来源与计数，生产包不加入诊断文件。

- [x] **16.1** 先给旧版阶段 3 包运行路径增加消费证据断言，确认缺少管理器域和共享计数时专项失败。保留三端原有映射和空场景交付，给夹具增加只读的宿主计数观察。双 World、材质和纹理由 `V/AssetHostTests.cpp` 用真实 Forge 产物独立验收。下列计数按同一共享产品归集，核对释放 World 后的真实持有，禁止将机器路径写入游戏包。
```cpp
EXPECT_EQ(hostDomains, 1U);
EXPECT_EQ(sharedPhysicalReads, 1U);
EXPECT_EQ(sharedHashChecks, 1U);
EXPECT_EQ(sharedCpuReservations, 1U);
EXPECT_EQ(leasesAfterClose, 0U);
EXPECT_EQ(callbacksAfterClose, 0U);
```
- [x] **16.2** 在干净提交执行 Windows 的 T、I、A、R 及 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake`、`cmake -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake`，再执行 `cmake --preset windows` 和 `cmake --build --preset windows --target PanguEditor`。无窗口夹具不创建设备，确认旧项目、Editor 和独立 Input 仍可用。
- [x] **16.3** SSH 至 `moozen-ubuntu` 的 `/home/moozen/WindowsGit/PanguEngine` 和 `moozen-macos` 的 `/Users/moozen/WindowsGit/PanguEngine`，使用 `-o BatchMode=yes`。从共享根原地把 Windows 命令的 preset 分别替换为 `linux-tests` / `linux-full`、`macos-tests` / `macos-full`，执行 T、I、A、R、桌面专项和 B。按[原生桌面指南](../../misc/unlock-ubuntu-screen.md)检查并恢复 seat0。Mac 另跑 `cmake -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake`。移动执行 M，实际包链接与设备运行单列。
- [x] **16.4** 记录同一提交的宿主、架构、编译器、命令、内层计数和耗时。每个异步故障点循环 100 次，验证无重复完成、无永久等待、零遗留保护。仅在工具链支持时补 TSan 或 ASan，区分未运行、平台不支持与失败。记录 1 / 4 Worker 峰值、P95/P99、吞吐、关停时间及内存预算，不用单次墙钟比较作正确性门槛。
- [x] **16.5** 对照下表完成整分支评审。明确列出可供 Renderer 绑定的只读载荷、可重开来源、Prepare/Commit 撤销约束及设备未验项。先归档必要结论，确认无任务占用后仅清理本计划 SDD 工作区；未完成则保留。
- [x] **16.6** 提交 `test: 验收跨宿主资产管理与领域加载契约`。

## 验收记录与交接

| 边界 | 对应用例与验收证据 | 当前状态 |
| --- | --- | --- |
| A　CPU 后端 | 1–3，TaskBackend、TaskGraph、TaskLifetime，性能和五平台矩阵 | 通过开发门槛。三桌面双模式各 17/17，Android 和 iOS 双模式均完成 ARM64 最终链接。移动设备未运行 |
| B　整块读取 | 4–6，AssetSource、AssetIo，内存与固定文件、移动包 | 三桌面单 Worker 接管、排空及两移动平台双模式最终链接通过。移动夹具使用内存包，真机读取待验 |
| 引用与回收 | 7–9、14，弱提升、代次、借用、LRU、统计与硬上限 | 已验。旧借用、外部强持有和在途保护均可阻止关闭，归还后可重试 |
| T01 / T10 | 10–12，单 Worker 接管、独立取消、同目标多策略、领域错型 | 已通过单 Worker 接管、按策略交付、领域错型和实际依赖绑定测试 |
| T06 / T07 | 13–14，跨帧借用、失败保留、卸载、排空后重试 | 已验 CPU 更新与提供方排空。设备上传和 Fence 留待阶段 5 |
| 宿主与项目 | 15，OriginGame 输入对照、两个宿主、无窗口和独立 Input | 三桌面输入对照、双宿主隔离和独立项目已验，原项目保持不变 |
| 平台与后续 | 16，三桌面、Android/iOS 双模式、原生运行与设备证据分列 | 三桌面和两移动平台的包、最终链接已验。移动实机和 GPU 恢复未验 |

阶段 5 接入完整 OriginGame 副本前，须有任务 13 的失败隔离与旧载荷释放证据、任务 14 的真实卸载证据及任务 15 的无窗口结果。上述三项 CPU 侧证据已取得，移动设备执行与实际设备恢复仍待验证。

### 门槛 A 验收

任务 1 接入固定后端（`1c2306c7`），任务 2 实现调度图和定向推进（`797ddad7`），补齐 4 槽连续高压回归（`05c18a40`），任务 3 验证寿命与平台接线（`65d95c61`）。三项均通过独立评审。现有 Task 目标已公开链接 Module，任务 3 复用该接线。缺少 `std::move_only_function` 的 libc++ 使用仅移动、拥有捕获的 `TaskFunction`，维持 noexcept 调用契约。

桌面按 T 构建 `PanguTaskTests` 与 `PanguTaskLifetimeTests`。Modular 使用宿主测试 preset，Monolithic 使用独立 Game 测试目录，选择同一批 Task 用例。每种模式含 12 项单元测试及 5 项寿命测试。Windows 的 `TestInfrastructure.DependencyIsolation` 另通过 1/1。移动按 M 检查宿主查询、创建和关闭符号。验收时未发现可用的移动设备。平台范围见[任务调度](../../../wiki/core/task-system.md#2026-12-28-验收范围)。

三桌面首次[实测](../../../Benchmarks/Task/README.md#2026-12-28-实测)共 1080 轮。等待移动交叉编译结束后，在同一 Windows 和 macOS 宿主按相同命令再测 720 轮。每轮提交和终态均为 10000。下表摘录 SchedulerFanIn 各 10 轮的中位数，末项等待另外 9999 项。吞吐和排队时间分别统计，4 Worker 在两台机器上均缩短了该负载的排队 P99，同时降低了吞吐。

| 宿主 | 模式 | Worker | 项/秒 | 排队 P95 μs | 排队 P99 μs | 堆采样最大值 MiB | 退出 μs |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | Modular | 1 | 1052105 | 63.0 | 111.8 | 5.7 | 195.1 |
| Windows | Modular | 4 | 789443 | 7.8 | 24.3 | 5.7 | 234.3 |
| Windows | Monolithic | 1 | 1043789 | 95.8 | 168.0 | 5.7 | 181.9 |
| Windows | Monolithic | 4 | 802817 | 10.2 | 28.8 | 5.7 | 243.3 |
| macOS | Modular | 1 | 577506 | 499.4 | 608.5 | 3.9 | 1766.1 |
| macOS | Modular | 4 | 272942 | 206.8 | 276.7 | 3.9 | 3476.1 |
| macOS | Monolithic | 1 | 646771 | 670.0 | 864.6 | 3.9 | 1632.7 |
| macOS | Monolithic | 4 | 253549 | 121.7 | 188.8 | 3.9 | 3357.8 |

直连对照的计时含逐项终态检查。Windows 堆遍历失败返回零，三次取最大值可能掩盖单次漏采。Taskflow 的 `async.hpp`、`wsq.hpp` 各有一处静态泄漏诊断，当时仅核对异步节点和旧数组的回收路径。末轮 Linux ASan 已启用泄漏检测，未逐条验证上游诊断。

### 门槛 B 验收

任务 4 固定目录和物理来源（`b9e8f1ae`）。Windows 双模式各通过 6 项来源测试，核对实际头依赖和链接命令未见 Asset 反向依赖领域模块。R 首轮通过 28/31，独立项目、部署和无窗口渲染因工作区改动触发版本锁。允许本地开发覆盖后补测三项全部通过，配置已恢复 OFF。严格版本锁下的整组回归留给任务 16。

任务 5 合并同批次的块请求（`fdaf0a85`）。评审后分离终态与在途尝试，按 FIFO 限量交付并保留重入错误（`e8e69830`）。Windows 两种模式各通过 20 项 I，每种模式的 14 项 AssetIo 用例连续运行 500 轮通过。

任务 6 验证单槽定向接管（`72a02cbc`）。Windows 两种模式、Ubuntu 和 macOS Modular 均通过 T 17 项与 I 25 项。Windows 双模式各重复 100 轮 19 项 AssetIo。内存、固定文件与模拟压缩短读使用相同字节；重叠等待者共享一次物理读取与一次摘要。定向等待不派发其他通知，已接纳的内部任务可单独回收。若 Task 容量被无关工作占用，宿主可在已预留的目标操作槽内完成该块的摘要。

Android 与 iOS 按 M 构建，测试根使用各自 BuildRoot 的 `Tests/M6/<模式>`。ARM64 的 Modular 宿主从 Asset 动态库导入模块查询、创建、请求、等待、关闭及字节访问，Monolithic 宿主包含六项定义。验收时无可用移动设备，APK 和 Bundle 的实机包内读取均未运行。

评审后以桌面测试专用同步点固定真实摘要完成与终态发布的顺序（`0b1f2405`）。`AssetIo.CancelRunningDigest` 在 Windows 两种模式各重复 1000 轮，在 Ubuntu、macOS 各重复 100 轮，全部通过。Android 增量重建后导出符号集合保持 34 项。

### 记录、预算与共享请求

| 任务 | 关键提交 | 验收结果 |
| --- | --- | --- |
| 7　Loader 声明与租约 | `7b6db502` | 两个宿主分别解析实例。卸载及重载后拒绝旧注册表，原生模块在最后的析构返回后才释放。Windows 双模式、Ubuntu 和 macOS Modular 的 Loader 专项各 3/3。Linux 夹具导出共享 RTTI |
| 8　稳定记录 | `4315d0a3`、`c7b6f934` | 三桌面 Modular 首轮各 31/31。Ubuntu 复现拒绝提交时旧子版本过早释放；显式控制父子析构顺序后，Windows 与 Ubuntu 的 Loader、Record 回归各 7/7，覆盖父析构重入回收 |
| 9　预算 | `2a6d9129`、`9d15b844` | 退役后最后借用归还可回收。Loader 分配前调用 Grow。替换按预留峰值与实际常驻量分别复核。Windows Modular 含受影响的模块测试 159/159，Windows 单体与 Ubuntu、macOS Modular 的资产回归各 42/42 |
| 10　共享请求 | `3515e60d`、`b3a66045`、`bdfd6863` | 在 Finalize 期间连续交接三份请求只读、解码、装配一次。撤回重试仍可用原报告恢复，两个子项分别失败后可按报告逐项恢复。Windows A、I、T 共 79/79，20 项请求测试连续 100 轮通过。Ubuntu 和 macOS Modular 请求专项各 20/20 |
| 11　定向同步与批量 | `2cc53978` | Windows 双模式、Ubuntu 和 macOS Modular 的 A、I、T 各 87/87。Windows 的请求、同步、批量 28 项连续 100 轮通过。已接纳的目标链在单 Worker 上定向推进。无关任务占满槽时只拒绝同步方，异步请求保留。空批次拒绝，多项请求按输入次序保留超额项的容量错误 |
| 12　领域 Loader | `e754516e`、`babc21f2` | Windows A 59/59，Ubuntu 与 macOS 的 A、I、T 加输入启动回归各 111/111。复审修正输入 DOM 预留、空 Placement 根身份和内建字段校验。修复后 Windows 子图定向 61/61，两台远程主机各 33/33 |

任务 12 在干净提交 `e754516e` 保持版本锁运行 Windows R。首轮 29/31，发布栅栏和千纹理 Cook 超时。将 `PANGU_TEST_BUILD_JOBS` 从 4 临时降至 1，保留时限串行补验，AssetStage 52/52（65.52 秒），Forge Cook 11/11（239.03 秒），随后恢复并行度。内层数量不与根筛选相加。修复提交仅重验受影响项。

### 更新与排空

任务 13（`540c9c59`、`e931acae`）覆盖同组失败保留旧内容、独立组同字节迁移、提交前新增借用、删除时复查新读取、回退及跨宿主参与方隔离。三桌面 Modular 的 A、I 各 100/100。宿主同步准备，同一参与方实例只对应一个宿主的一项产品。过期票据逆序提交与旧来源普通读取最后返回分别验证，未测试并发的两次 Prepare 逆序完成。

任务 14（`3a7a295f`、`4fd09232`）验证客户退出、真实提供方卸载、Worker 最后归还、旧版本阻塞诊断、回调撤销和可重试关闭。Windows 双模式、Ubuntu 与 macOS Modular 首轮 T、I、A 各 124/124。补齐通知自身所属模块的撤销后，Windows Modular 125/125、模块专项 15/15，Ubuntu 和 macOS 的关闭与任务寿命各 13/13。TaskProtection 布局发生变化，使用方需同步重建。

### 真实宿主与输入对照

任务 15（`e88372cb`）让 Stage 先打开部署视图，Host 就绪后再装配管理器，所有消费者退出后先排空资产、关闭调度器，再关闭 Host。Windows A 85/85，严格 R 32/33。Forge Cook 发现阶段超时，保持配置单独复验 11/11。Ubuntu 和 macOS Modular 各 139/139，覆盖两个 World、无 World 预览、独立 Host、启动回滚及 OriginGame.Interact。对照测试只在副本升级作者映射，输入原件与项目清单内容及 Git 状态未变。

评审修正 Forge 使用已安装的 Soft 材质前的显式校验（`987d3497`）。无窗口加载场景仍不读该材质。缺文件、等长损坏、摘要正确但纹理身份错误均拒绝，Windows 定向复核 30/30。

### 跨层验收与阶段 5 交接

验收使用 `3c3c8eda`，Git tree 为 `fed338b4d2efb8990712302868c5bb976008aea8`。这是包含正式夹具、观测代码与规范的干净提交。后续归档与评审修改单列。2026-12-28 至 29 日，三桌面均从共享源码根配置 `<host>-tests`，构建 `<host>-full`，运行前文 T、I、A、R 的 CTest 筛选。使用 Release、Modular 和严格 Git 版本锁。以下计数只加总同层用例，矩阵按本计划的专项筛选统计。

| 宿主 | 工具链与并行度 | T、I、A | R 首轮 | Desktop 双模式 | B 双模式 |
| --- | --- | --- | --- | --- | --- |
| Windows 11 26100 x64，Ryzen 5 7500F | Clang 23.1.5、CMake 4.4.3，构建 6、嵌入 1 | 17/17、25/25、87/87，9.10、4.48、34.71 秒 | 32/34，4615.62 秒 | 2724.41 秒 | 185.96 秒 |
| Ubuntu x86_64，内核 7.0.0-44，i5-7400 | Clang 23.1.0、CMake 4.4.2，构建 4、嵌入 8 | 129/129，6.29 秒 | 34/34，2906.62 秒 | 2037 秒 | 71 秒 |
| macOS 14.8.9 x86_64，Skylake 2 vCPU | Clang 23.1.2、CMake 4.4.3，构建 2、嵌入 8 | 129/129，47.44 秒 | 33/34，5052.68 秒 | 4671 秒 | 151 秒 |

**复验及环境**。R 使用 `--parallel 1`。Windows 首轮独立 Input 项目与千纹理 Cook 超时，均按原时限单跑通过。独立项目用时 1684.88 秒，Forge 组第一次复验仍超时，再次错峰后 201.43 秒通过，千纹理 157.26 秒。Windows B 前两次在 Log 双输出基准异常退出（`0xc0000409`），第三次完成，根因未确定。AssetStage 工具内层 Windows 52/52、Ubuntu 和 macOS 各 56/56，Forge Cook 三平台各 11/11。Windows 嵌入并发恢复为 4。另以 `cmake --preset windows` 和 `cmake --build --preset windows --target PanguEditor` 完成旧 Modular Editor 链接（配置 8.79 秒，构建 107.14 秒）。

Mac 共享的 Taskflow、TheForge 子模块按 Windows 配置使用 CRLF。首轮 iOS 专项因 Git 行尾识别不同拒绝。后续仅在验收进程使用 `GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=true GIT_OPTIONAL_LOCKS=0`，确认严格状态干净，未开启本地覆盖。Mac 的独立 Input 项目首次在 1800 秒时限内未完成。改用 3、5、4 路嵌入构建仍在单体编译阶段超时。单独运行注册的 CMake 脚本完整通过（1776.41 秒），随后以 4 路从正式 CTest 入口按原时限复验通过（1714.76 秒），恢复原并发 8。三台宿主的 R 均已覆盖 34 项，Windows 和 Mac 的合计包含定向复验。

**发布与运行**。从仓库根执行 `cmake -P Tests/BuildSystem/ProjectIntegration/<平台>/AssetStageTests.cmake`，平台目录为 Desktop、Android 或 iOS。三桌面各完成 Modular 与 Monolithic 的开发部署、发布部署和未选择场景，共 18 次。映射和场景命中时，各次读取、校验、CPU 预留、解码和启动持有均为 2；未选择时均为 1。观测到同一宿主域与读取批次，排空完成后关闭 Host。Ubuntu 原生 GNOME Wayland 在 seat0 解锁后运行，结束后核实恢复锁屏。Mac 启动和输入回放未覆盖 Metal 呈现。

| 移动目标 | 正式 Stage | M 动态 / 单体 |
| --- | --- | --- |
| Android arm64-v8a，NDK 30.0.16248370，Clang 21，API 29 | 2081.22 秒。两模式 APK、增量恢复、包成员反例和 ELF；22 条命令含 7 条预期拒绝 | 1951.14 / 1150.89 秒 |
| iOS arm64，MacPorts Clang 23.1.2 | 行尾配置对齐后 1939 秒，两模式 Bundle、旧入口及反例 | 2062 / 2039 秒 |

M 按 [MobileLink 命令](../../../Tests/BuildSystem/README.md) 运行，测试目录为各平台 BuildRoot 的 `Tests/M16/<模式>`。四组均验证实际 Runtime、业务、宿主与调用方链接及目标架构。动态宿主导入 Task 和 Asset，单体宿主包含其定义。未连接移动设备，未验真机线程、包内读取、卸载、签名安装和图形呈现。

**压力与内存**。Windows 对 T、I、A 的 129 项及 StageStartup 的 9 项执行 `--gtest_repeat=100`，合计 13800 次通过。四个 Host 用例各复用对应正式部署，未在每轮重跑生产者。Linux 用独立的 `Tests/AssetStageFourAsanClang` 构建图，首次直接设置编译标志覆盖了工具链的 libc++ 参数，改用环境 `CFLAGS=-fsanitize=address CXXFLAGS=-fsanitize=address` 配置 `linux-tests`。核对编译标志与 `__asan_init` 后，构建 Task、TaskLifetime、Asset、AssetLoader 四个测试程序，以 `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` 运行相同 T、I、A 正则，95/95 通过。未跑 TSan 或其他平台的消毒器。保留 XInput 链接、已有字段初始化、Module 旧行格式和 `AssetRef.h` 移动构造静态诊断。

真实 Forge DDS、KTX 样本在两个 World 共享纹理时实测读取、摘要和 CPU 预留各一次，关闭后无残留。两种格式各自的预算峰值在 Windows、Ubuntu、macOS 依次为 3604、3564、3588 字节（上限 16 MiB），Origin 输入样本为 17042、16946、16946 字节（上限 512 MiB）。这些数字只反映夹具负载。

**性能复核**。同一提交按[基准命令](../../../Benchmarks/Task/README.md)单独实测。每种模式 18 组、每组 10 轮，1080 轮均满足 `submitted == terminal == 10000`，且 P95 不高于 P99。下表为调度器各组中位数；堆采样含进程本底，按三次采样中的最大值统计，不能视为连续峰值。

| 宿主 | 模式 | 负载 | Worker | 项/秒 | 排队 P95 μs | 排队 P99 μs | 堆采样 MiB | 退出 μs |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | Modular | Empty | 1 | 1124955 | 78.6 | 106.7 | 5.82 | 143.0 |
| Windows | Modular | Empty | 4 | 709975 | 13.4 | 36.9 | 5.85 | 276.7 |
| Windows | Modular | Chain | 1 | 723419 | 154.2 | 262.5 | 6.09 | 260.6 |
| Windows | Modular | Chain | 4 | 746514 | 221.2 | 303.5 | 6.14 | 241.2 |
| Windows | Modular | FanIn | 1 | 928848 | 89.3 | 182.4 | 5.82 | 180.1 |
| Windows | Modular | FanIn | 4 | 807414 | 8.0 | 30.1 | 5.85 | 215.5 |
| Windows | Monolithic | Empty | 1 | 1108533 | 70.1 | 126.0 | 5.81 | 158.6 |
| Windows | Monolithic | Empty | 4 | 885748 | 8.9 | 29.2 | 5.84 | 222.6 |
| Windows | Monolithic | Chain | 1 | 787730 | 148.7 | 212.0 | 6.09 | 210.1 |
| Windows | Monolithic | Chain | 4 | 964339 | 222.2 | 319.8 | 6.14 | 209.9 |
| Windows | Monolithic | FanIn | 1 | 1157334 | 67.6 | 111.3 | 5.81 | 171.4 |
| Windows | Monolithic | FanIn | 4 | 717329 | 8.5 | 22.3 | 5.84 | 222.5 |
| Ubuntu | Modular | Empty | 1 | 676864 | 3595.9 | 3751.8 | 4.82 | 945.7 |
| Ubuntu | Modular | Empty | 4 | 475024 | 9.0 | 14.0 | 4.49 | 365.2 |
| Ubuntu | Modular | Chain | 1 | 568572 | 6547.4 | 6672.0 | 5.30 | 1048.3 |
| Ubuntu | Modular | Chain | 4 | 546732 | 2799.4 | 2904.4 | 5.20 | 933.5 |
| Ubuntu | Modular | FanIn | 1 | 559999 | 5250.2 | 5391.8 | 4.86 | 268.6 |
| Ubuntu | Modular | FanIn | 4 | 430518 | 9.7 | 39.5 | 4.49 | 557.9 |
| Ubuntu | Monolithic | Empty | 1 | 668971 | 3756.1 | 3921.0 | 4.80 | 909.8 |
| Ubuntu | Monolithic | Empty | 4 | 487303 | 9.3 | 19.1 | 4.49 | 769.5 |
| Ubuntu | Monolithic | Chain | 1 | 587793 | 6660.9 | 6764.7 | 5.31 | 1005.1 |
| Ubuntu | Monolithic | Chain | 4 | 556571 | 2250.1 | 2542.0 | 5.10 | 924.7 |
| Ubuntu | Monolithic | FanIn | 1 | 575956 | 5123.5 | 5227.2 | 4.84 | 291.0 |
| Ubuntu | Monolithic | FanIn | 4 | 441122 | 9.9 | 20.5 | 4.50 | 763.8 |
| macOS | Modular | Empty | 1 | 854676 | 138.2 | 214.4 | 4.07 | 488.1 |
| macOS | Modular | Empty | 4 | 248716 | 249.6 | 437.5 | 4.09 | 4040.3 |
| macOS | Modular | Chain | 1 | 703822 | 539.8 | 1226.7 | 4.36 | 2045.8 |
| macOS | Modular | Chain | 4 | 221880 | 480.4 | 661.8 | 4.39 | 4350.2 |
| macOS | Modular | FanIn | 1 | 545679 | 1150.5 | 1899.6 | 4.05 | 2187.3 |
| macOS | Modular | FanIn | 4 | 231545 | 153.8 | 349.6 | 4.08 | 3494.1 |
| macOS | Monolithic | Empty | 1 | 956421 | 916.0 | 1308.3 | 4.06 | 320.7 |
| macOS | Monolithic | Empty | 4 | 289016 | 409.7 | 573.8 | 4.09 | 3135.1 |
| macOS | Monolithic | Chain | 1 | 741242 | 191.3 | 282.1 | 4.36 | 754.9 |
| macOS | Monolithic | Chain | 4 | 265830 | 385.0 | 691.2 | 4.39 | 3953.9 |
| macOS | Monolithic | FanIn | 1 | 601207 | 3431.5 | 3623.8 | 4.05 | 1958.8 |
| macOS | Monolithic | FanIn | 4 | 241454 | 1501.5 | 2136.7 | 4.09 | 1644.9 |

阶段 5 可通过受保护的只读借用消费 MeshAsset 的绘制范围、索引、位置与纹理坐标，MaterialAsset 的基色引用及 Hard 纹理绑定，TextureAsset 的尺寸和 RGBA8 sRGB 像素。重开必须使用所属组最近成功接纳的来源。准备失败者负责清理自身，已准备项只能提交一次或逆序撤销，通知失败独立报告。完整 OriginGame 副本、GPU 上传、Fence 和设备恢复仍待[阶段 5](../../../wiki/runtime/assets.md)验证。

### 整分支评审与修复

对 `e2cf21b7..98e628f7` 做跨模块评审后，`cc6a87bb` 修复同一 Host 重开管理器时旧客户端和失败报告可重用的问题。ClientId 与 LoadReport 通过弱凭证验证签发实例，过期客户端不能发起请求或关闭新客户，旧错误报告不能重试新实例。此改动涉及类型布局和宿主 API，相关调用方需同步重编。另补索引错误信息、首次装配工厂基准、旧版持有归零、观察者只交付一次和异常字段保护。复审未发现新增阻塞问题。

Windows、Ubuntu 和 macOS Modular 以 T、I、A 加 `MobileInput`、`InputParity` 和 `StageStartup` 各通过 160/160；Windows Monolithic 定向 8/8。Linux 独立 ASan 构建图以泄漏检测复验 96/96。Android 两种模式增量构建 Runtime 和 Stage 原生宿主，iOS 两种模式增量构建正式 Runtime 根。该轮验证不包含重新打包、移动实机运行或重复整套平台矩阵。测试发现超时后原命令复验通过。

单次冷加载在同一轮有 256 个 IO 槽，超额会明确拒绝；已覆盖 257 节点的 Hard 依赖图。定向接纳可能重复扫描无关请求的依赖图，大批量锁争用仍待测量。动态读取器别名须独立保护其代码到析构结束。单项卸载返回 Busy 时可通过 Inspect 的持有快照查明原因。
