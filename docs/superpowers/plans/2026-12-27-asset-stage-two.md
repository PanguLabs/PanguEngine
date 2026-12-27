# 资产系统阶段 2　DerivedDataCache 与内建 Cook Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 PanguBuildTool 按选定闭包生成可独立交付的内建产品候选，保证与禁用缓存的干净 Cook 逐块一致，无变化时零重转。

**Architecture:** 宿主静态库 DerivedDataCache（DDC）管理通用命名值、跨进程保护和内容寻址存储（CAS）。AssetTools 从阶段 1 的磁盘快照规划闭包、真实输入和交付集合。PanguBuildTool 驱动各领域编码，在保护期内绑定本次身份并物化候选，阶段 3 接手 Catalog、部署入口和平台暂存。

**Tech Stack:** C++23、Clang、CMake 4.0+、Ninja、NlohmannJson、ForgeAssetPipeline、GoogleTest、CTest。

**Spec:** [派生数据缓存](../specs/2026-12-26-derived-data-cache-design.md) · [选择性 Cook](../specs/2026-12-25-asset-system-design.md#选择性-cook) · [分期](../specs/2026-12-25-asset-system-design.md#专项依赖与验收范围) · [缓存规范](../../../wiki/foundation/derived-data-cache.md) · [资产规范](../../../wiki/runtime/assets.md) · [ADR-0046](../../../wiki/decisions/0046-developer-libraries.md)

## Global Constraints

- 基线 `main@5662ec48`。复用[阶段 0](2026-12-26-asset-stage-zero.md) 的 GeometryTF 确定性和[阶段 1](2026-12-26-asset-stage-one.md) 的 Registry。阶段 2 的实现及三桌面验收结果已记录。下文接口、格式和工具参数为实施选择，专项仍为 Partially Frozen。
- 保留 RTTI，禁用异常。遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[构建规范](../../../wiki/foundation/build-system.md#developer-共享开发库)、[命名规范](../../../wiki/foundation/cmake-naming.md)及[测试维护规范](../../../Tests/README.md)。CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)` 并按平台校验 Clang，普通 Developer 目标不设 `Pangu::` 别名。
- 使用文件存储和跨进程保护，首版无常驻服务。DDC 不要求 AssetId、ProductId、World 或 EngineHost。Game、Server 和移动目标不链接开发库。无 Taskflow、IO 或插件进程前置依赖。
- 使用本机原生 BuildRoot。Windows、Android 分别在 `Build/Windows`、`Build/Android`，Linux、macOS、iOS 分别在 `$HOME/PanguEngineBuild/Linux`、`$HOME/PanguEngineBuild/macOS`、`$HOME/PanguEngineBuild/iOS`。同宿主同 Engine checkout 共享公共转换，项目及其 Plugin 按实际工作区隔离。项目私有输入或生效覆盖不得提升到 Engine 域。
- 每次显式 Cook 只读扫描已挂载根。沿 Runtime Local 的 Hard 和 Soft 引用求传递闭包。External 不自动打包，EditorOnly 不进入 Game。全局身份冲突和无法确定成员集合始终阻断。Shipping 必须按闭包裁剪。
- 保留现有 OriginGame、旧清单和默认构建入口，新增入口显式调用。阶段 2 验收截止到已复核的候选与工具侧输入清单。阶段 3 以真实 Catalog 摘要和输入清单摘要提交部署入口、更新最近发布状态并验收平台包。阶段 4 至 7 分别接续加载、设备、编辑器迁移和扩展工具。
- 缓存、分析库、候选与已发布内容独立。禁止修改 Forge 子模块或事后修补字节。正式测试写入用例工作目录，临时日志放 `.superpowers/sdd/2026-12-27-asset-stage-two/`。

## Review Focus

1. 两个项目共用 Engine 纹理，项目 A 改了实际生效的预设，项目 B 仍应命中公共结果。同 ProjectId 的另一个 checkout 看不到 A 的变体。任务 1、6。
2. 两个进程不同键写出相同内容，各自的命名值和元数据保持独立，清理其中一条后另一条仍能读取。任务 3、4。
3. 首块已写、第二块未写时启动清理或杀掉写者，任何读者都拿不到半条记录，存活的写者可继续提交。任务 4。
4. 放置覆盖移除默认材质，同一目标另有 Hard 和 Soft 两处使用。只选实际依赖，排除冲突须定位到具体放置与字段。任务 5、7。
5. 等长改写并恢复时间戳，或扫描后新增文件，旧候选不能成功交接。重试只重转实际变化的任务。任务 9、10。

---

## 文件与执行入口

| 简写 | 路径 | 职责 |
| --- | --- | --- |
| D | `Source/Developer/DerivedDataCache/` | 任务键、命名值、受保护结果、存储及回收 |
| A | `Source/Developer/AssetTools/` | 快照选择、输入描述、产品绑定与原件排除 |
| B | `BuildTools/PanguBuildTool/` | 工具编排、领域编码、候选交接 |
| F | `BuildTools/ForgeAssetPipeline/` | 已有验证、暂存、转换器 |
| T | `Tests/BuildTools/PanguBuildTool/` | 通用缓存、进程交错、内建 Cook 与故障夹具 |

以下相对路径按此表展开。`{h,cpp}` 表示同名两个文件。新增源同步登记到对应 CMakeLists.txt。各新增根组使用 B 为 SOURCE_DIR，BUILD_TARGETS 包含对应测试可执行文件及其需要的命令入口。D、C 用 integration / precommit，F 用 system / full。内层用 pangu_register_gtest 登记，统一 AREA build，使用子进程的组声明 REQUIRES subprocess。D 使用 `pg::ddc`，A 使用 `pg::asset_tools`，B 使用 `pg::build`。签名省略所在命名空间，`Path` 表示 `std::filesystem::path`，`Bytes` 表示 `std::vector<std::byte>`，`Result<T>` 表示各库的 `std::expected<T, Error>`，错误带阶段、键或位置和原因。测试块列出 GoogleTest 名和关键断言，局部变量由该步描述的夹具生成。

从根目录运行。首次或接线变化后配置。每个红、绿步骤都先构建，成功后逐个运行指定组。缺接口时以该符号编译失败为红，禁止用旧二进制、空筛选或无关环境错误代替。D、C、F 为下文新增组，H、E、R 沿用现有回归。

```powershell
cmake --preset windows-tests
cmake --build --preset windows-full
# D
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]DerivedDataCache$' --no-tests=error --output-on-failure
# C
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]BuiltinCook$' --no-tests=error --output-on-failure
# F
ctest --preset windows-full -R '^BuildTools[.]PanguBuiltinForge[.]Cook$' --no-tests=error --output-on-failure
# H
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]AssetTools$' --no-tests=error --output-on-failure
# E
ctest --preset windows-full -R '^PanguSceneEditorCoreTests[.]AssetRegistryParity[.]' --no-tests=error --output-on-failure
# R
ctest --preset windows-full -R '^(BuildTools[.]PanguBuildTool[.](SceneCook|AssetBatch)|Input[.]Deployment|Renderer[.]ConvertAssets)$' --no-tests=error --output-on-failure
```

逐项核对内层名称与断言，R 核对各已注册套件。每项绿后对改动的自有 C++ 文件执行 `clang-format --dry-run --Werror <文件>`、`clang-tidy -p <所属实际编译数据库目录> <文件>`，检查 `git diff --check`。只暂存本任务文件，按各步标题执行 `git commit -m`。

### Task 1: 确定缓存域与稳定任务键

**文件**　新增 `D/CMakeLists.txt`、`D/Public/DerivedDataKey.h`、`D/Private/DerivedDataKey.cpp`、`D/Private/Sha256.{h,cpp}`、`T/DerivedDataKeyTests.cpp`。修改 `B/CMakeLists.txt`、`T/CMakeLists.txt`、`Tests/CMakeLists.txt`。

**接口**　输入为宿主提供的原生 BuildRoot、实际 checkout 和域类型。输出 `Result<Domain> ResolveDomain(const DomainRequest& request)`、`Result<BuildKey> MakeBuildKey(const KeyInputs& inputs)`、`ContentHash HashBytes(std::span<const std::byte> bytes)`。BuildKey、ContentHash 各自封装 32 字节。Domain 持有类型、规范根与隔离目录，KeyInputs 持有生成器、算法及键格式版本、参数、输入摘要、目标参数和有序 ValueSpec（名称、格式、版本）。

- [x] 新建普通静态库 PanguDerivedDataCache 和独立 PanguDerivedDataCacheTests。仿照 AssetTools 组用 `pangu_add_build_tools_tests` 注册 D，内层匹配 `^PanguDerivedDataCacheTests[.]`，不链接 AssetTools。加入无资产身份的 Shader 和纹理输入。

```cpp
// DerivedDataKey.Workspaces
EXPECT_EQ(engineA.Directory, engineB.Directory);
EXPECT_NE(projectA.Directory, secondCheckout.Directory);
EXPECT_EQ(projectA.Directory, sameRootAlias.Directory);
// DerivedDataKey.Canonical
EXPECT_EQ(shader, reorderedParameters);
EXPECT_NE(shader, changedAlgorithm);
EXPECT_NE(splitAB_C, splitA_BC);
EXPECT_EQ(emptyHex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
```

- [x] 运行 D，确认键计算或域解析缺失。
- [x] 在 DerivedDataKey.cpp 按真实根隔离域目录，拒绝越根链接。域选择与键分开，同键在不同域互不查询。用 SHA-256 对带类型、长度、固定字节序的版本化序列取摘要，映射按键排序，保持有意义的列表顺序，拒绝重复名称。预算与物理根不进键。添加跨块、空输入和内嵌零的标准向量对照。
- [x] 运行 D，确认所有键和摘要断言通过。
- [x] 提交 `feat: 定义派生缓存域与稳定任务键`。

### Task 2: 整项命中、校验与直出

**文件**　新增 `D/Public/DerivedDataCache.h`、`D/Private/DerivedDataCache.cpp`、`D/Private/RecordStore.{h,cpp}`、`T/DerivedDataCacheTests.cpp`。

**接口**　消费任务 1 的 Domain、BuildKey、ValueSpec、HashBytes。提供 `Result<Cache> OpenCache(const Domain& domain, const CacheOptions& options)`、`Result<Lease> Cache::GetOrBuild(const Request& request, const Generator& generate)`。Request 持有键、期望值和领域校验器 `std::function<Result<void>(std::span<const Value>)>`，Generator 为同步 `std::function<Result<std::vector<Value>>()>`，Value 拥有 ValueSpec、Bytes 和元数据。只移动 Lease 提供 `std::span<const Value> Values() const`、`Outcome Status() const`，析构自动释放保护。

- [x] 用两个命名值模拟一个多产品任务，分别注入记录截断、重复名称、缺块、错格式、超限长度、合法摘要但领域解码失败、写入失败与生成失败。

```cpp
// DerivedDataCache.CompleteResult
EXPECT_EQ(hot.Status(), Outcome::kHit);
EXPECT_EQ(callsAfterHit, 1);
EXPECT_EQ(rebuilt.Values().size(), 2U);
EXPECT_EQ(callsAfterOneCorruption, 2);
// DerivedDataCache.NoPartialRecord
EXPECT_FALSE(missingOutput.has_value());
EXPECT_FALSE(extraOutput.has_value());
EXPECT_EQ(readOnlyMiss.Status(), Outcome::kDirect);
EXPECT_EQ(readOnlyHit.Status(), Outcome::kHit);
EXPECT_EQ(writesInReadOnly, 0);
```

- [x] 运行 D，确认缺失整项校验或只读降级。
- [x] 在 `D/Private/RecordStore.h` 定义仅供内部测试替换的存储适配器，支持注入读写失败、移除指定记录、空间读数、访问时钟和提交检查点。生产路径在 RecordStore 中按域维护 Records、Content、Temporary、Quarantine。记录封套校验版本、键、长度和摘要，限制分配，值路径只从固定长度摘要生成。先验证完整值集合、格式、元数据和内容，再按去重摘要安装对象，最后同目录原子替换整条记录。禁止读取缓存指定的任意路径。
- [x] 在 DerivedDataCache.cpp 实现禁用、只读、读写和强制复算校验四种模式。命中与生成都调用领域校验器，损坏整项最多自动重建一次。只读或写失败时持有已验证私有结果并报告降级。生成失败无记录。强制复算发现同键合法结果的值、顺序或元数据不同，报告首差、封禁该键的复用并阻止交付。增加 `DerivedDataCache.Nondeterministic`，断言 `EXPECT_EQ(conflict.error().Code, ErrorCode::kConflict)`。
- [x] 运行 D，核对损坏后仍无效的生成结果直接失败，其他键仍可命中。
- [x] 提交 `feat: 实现派生缓存整项事务与只读直出`。

### Task 3: 跨进程协调与租约转移

**文件**　新增 `D/Private/CacheLocks.{h,cpp}`、`D/Private/CacheObserver.h`、`T/DerivedDataWorker.cpp`、`T/DerivedDataProcessTests.cpp`。修改任务 2 两个实现、`T/CMakeLists.txt`。参照 `T/AssetDatabaseProcess.h` 的子进程启动方式。

**接口**　保持 GetOrBuild 签名。内部 `Result<Guard> Acquire(const Path& lockFile, LockMode mode)` 返回只移动 RAII 保护，模式区分共享、独占和非阻塞独占。测试注入 `void CacheObserver::Reached(Checkpoint point, const BuildKey& key)`，通过父子进程屏障控制交错。

- [x] 登记 PanguDerivedDataWorker，两个独立进程先请求同键，再用不同键和不同元数据生成同一内容（T02），最后并发请求同一损坏键。

```cpp
// DerivedDataProcess.SingleWriter
EXPECT_EQ(coldGenerations, 1);
EXPECT_EQ(repairGenerations, 1);
// DerivedDataProcess.SharedContent
EXPECT_EQ(a.Payload, b.Payload);
EXPECT_NE(a.Metadata, b.Metadata);
EXPECT_NE(a.Name, b.Name);
EXPECT_TRUE(bReadableAfterRemovingA);
```

- [x] 运行 D，在首个写者生成期间放行第二进程，确认重复生成或缺少保护。
- [x] 实现 Windows 与 POSIX 的进程退出自动释放锁，补齐同进程线程互斥。按域及 BuildKey 串行写者，获锁后二查，失败的同一轮修复向等待者传递失败。生成期间不递归调度依赖或调用发布器。
- [x] 写前按摘要排序去重，为全部对象建立写保护，每个对象在独占安装锁内复查。坏对象拒绝新命中，活跃读者退出前不得替换，可退至已验证直出。命中先取索引快照、释放索引锁、按序取得对象互斥，再短暂回查版本并建立租约。记录变化则释放重试。提交成功先建立读租约再撤写保护，领域回调在索引和对象互斥外运行。
- [x] 运行 D，核对同键单次生成、双键可独立读、读者存活期间损坏隔离和杀进程后可重试。用屏障和有界超时判定，禁止按休眠时间猜测。
- [x] 提交 `feat: 协调派生缓存跨进程写入与读取租约`。

### Task 4: 预算、回收和中断恢复

**文件**　新增 `D/Private/CacheCleanup.cpp`、`T/DerivedDataCleanupTests.cpp`。修改 `D/Public/DerivedDataCache.h`、`D/Private/RecordStore.{h,cpp}`、`D/Private/DerivedDataCache.cpp`、`T/DerivedDataWorker.cpp`、`D/README.md`。

**接口**　消费任务 3 的 Acquire 与 Reached。增加 `Result<CacheStats> Cache::Statistics() const`、`Result<CleanupReport> Cache::Cleanup()`。CacheOptions 提供按域字节预算、最低空闲字节、高低水位和自动清理开关。统计分别报告任务命中、生成次数、唯一对象、CAS 新写与复用字节、实际占用、清理和降级原因。

- [x] 用可控空间读数和时钟测试 LRU。T03 在首对象安装后、记录提交前暂停，分别继续、终止写者、保留另一个键或读租约，另测清理进程中断和无法建立保护。

```cpp
// DerivedDataCleanup.InFlight
EXPECT_EQ(visiblePartialRecords, 0U);
EXPECT_EQ(deletedWhileProtected, 0U);
EXPECT_EQ(resumed.Values().size(), 2U);
EXPECT_EQ(reclaimedAfterAbandoningOnlyWriter, 1U);
// DerivedDataCleanup.Watermarks
EXPECT_FALSE(equalWatermarksAccepted);
EXPECT_EQ(twoKeyStats.UniqueObjects, 1U);
EXPECT_LE(unpinnedUsageAfterCleanup, lowBytes);
EXPECT_EQ(lowSpaceMiss.Status(), Outcome::kDirect);
```

- [x] 运行 D，确认统计、清理或崩溃恢复缺失。
- [x] 在 CacheCleanup.cpp 校验 `0 <= low < high <= 1`。100 GB、0.90、0.75、20 GB、自动清理开启只作测试输入。高水位触发按最近访问淘汰记录，低水位停止，最低空闲优先。临时和隔离区独立限额。缺乏安全保护时跳过删除，空间不足时停止写入。
- [x] 清理先撤冷记录，释放索引后取得对象互斥，在删除前复查全体记录、读租约和写保护，判定到删除期间禁止新保护。重启从记录重算可达性，只凭宿主锁确认孤儿。补测两域独立回收、自动清理与离线清理，断言 `EXPECT_EQ(otherDomainBefore, otherDomainAfter)`。
- [x] 运行 D，逐项对应[缓存验收 T02、T03](../specs/2026-12-26-derived-data-cache-design.md#验收)，更新 D 的实际使用约束。
- [x] 提交 `feat: 支持派生缓存预算清理与中断恢复`。

### Task 5: 选择闭包与原件交付集合

**文件**　新增 `A/Public/AssetCookPlan.h`、`A/Private/AssetCookPlan.cpp`、`T/AssetCookPlanTests.cpp`。修改 `A/CMakeLists.txt`、`T/CMakeLists.txt`、`Tests/CMakeLists.txt`，复用 `T/AssetFixture.h`。

**接口**　消费 `RefreshResult`、`RegistrySnapshot::EffectiveReferences(ProductId) const` 和 `Dependencies(const GraphNode&, GraphRelation) const`。提供 `Result<CookPlan> PlanCook(const RefreshResult& scan, const CookSelection& selection)`。CookSelection 含挂载归属、产品根、初始映射、消费者默认资源、目录、标签、Plugin ID、排除规则、原件候选和模式。CookPlan 持有快照、按 Owner 和完整 ProductId 排序的 PlannedProduct、逐位置有效边、实际输入、外部提供方、原件集合和非阻断诊断，跨调用保留的字符串须自有。

- [x] 建立 PanguBuiltinCookTests，C 组匹配 `^PanguBuiltinCookTests[.]`。用 origin 场景、panel 两次放置、1020 覆盖、仅覆盖的独立场景、初始映射和无关坏模型构造夹具。设 `/Game/UI/Common/` 和 `Preload.Common` 为 AlwaysCook，`/Game/Development/` 和 `EditorOnly` 为 Exclude。

```cpp
// AssetCookPlan.EffectiveClosure
EXPECT_EQ(selected, expectedRuntimeLocalProducts);
EXPECT_EQ(overriddenOnly.count(brick), 0U);
EXPECT_EQ(selected.count(wall), 1U);
EXPECT_EQ(sharedTargetSites.size(), 2U);
EXPECT_EQ(excludedChain, expectedChainVia1020AndBaseColorTexture);
// AssetCookPlan.SelectionErrors
EXPECT_TRUE(unselectedBadModel.has_value());
EXPECT_FALSE(duplicateOutsideClosure.has_value());
EXPECT_FALSE(staleScan.has_value());
EXPECT_FALSE(shippingAll.has_value());
EXPECT_EQ(rawMembers, expectedUnmanagedFiles);
```

- [x] 运行 C，确认缺失选择入口。
- [x] 在 AssetCookPlan.cpp 要求完整、新鲜、已判权快照，拒绝 GlobalIssues。按规范目录段、精确或点分前缀标签和已启用 Plugin 取根，加入初始项和默认资源。开发全量、闭包及全项目 CI 分开。未知成员资格阻断，局部错误仅阻断受选产品及实际构建输入，CI 同时报未选错误。
- [x] 沿合成后的有效边带访问集合遍历，逐位置保留策略、Kind、Provider 和诊断路径。沿构建图收集递归 Prefab、Schema、预设和实际缓冲。复用四图诊断，验证 Soft 自环及混合环可终止、Hard 环失败、Soft External 有匹配声明即可、Hard External 需必达提供方。增加 `AssetCookPlan.ExternalAndCycles`，断言 `EXPECT_EQ(externalCopies, 0U)`、`EXPECT_FALSE(missingRequiredProvider.has_value())`。
- [x] 从开发复制候选排除全体受管源、伴随文件和辅助输入，包括未选来源。Shipping 仅接收显式允许项。显式原样规则冲突报告双方位置。补测根级文件、空集合、同前缀不同目录、未选坏源和目录新增后重扫。
- [x] 运行 C、H、E，要求相同磁盘输入下工具与编辑器继续给出一致分析。
- [x] 提交 `feat: 按有效引用规划资产闭包与原件排除`。

### Task 6: 从真实输入构造任务并绑定当前产品

**文件**　新增 `A/Public/AssetBuildTask.h`、`A/Private/AssetBuildTask.cpp`、`B/Private/BuiltinBuilder.{h,cpp}`、`T/BuiltinBuilderTests.cpp`。修改 `A/CMakeLists.txt`、`B/CMakeLists.txt`、`T/CMakeLists.txt`。

**接口**　A 提供 `Result<std::vector<BuildTask>> PlanTasks(const CookPlan& plan, const BuildSettings& settings)`。BuildSettings 指定目标、工具指纹和版本。BuildTask 拥有生成器、规范参数、具名输入快照、输出计划、域归属与产品映射。A 输出规范输入字节及来源标记，B 在 DescribeTask 内用 HashBytes 计算各输入摘要，再调用 MakeBuildKey。B 新建静态库 PanguBuiltinCook，链接 A、D 和已有 CookCore，提供 `Result<ddc::Request> DescribeTask(const BuildTask& task)`、`Result<std::vector<BoundProduct>> BindProducts(const BuildTask& task, const ddc::Lease& lease)`。BoundProduct 拥有本次 Owner、ProductId、Kind、边、成员、块用途、长度、摘要及独立字节。A 不依赖 D。

- [x] 用两个不同 ID 的相同 PNG、含身份的两个场景、两个项目和多值假生成器验证下表。Android 预设 2048、通用 4096、单资产 8192，设备允许 8192。

```cpp
// BuiltinBuilder.BindCurrentIdentity
EXPECT_EQ(textureCalls, 1);
EXPECT_NE(first.Id, second.Id);
EXPECT_EQ(first.Hash, second.Hash);
EXPECT_NE(sceneAKey, sceneBKey);
EXPECT_FALSE(wrongKind.has_value());
// BuiltinBuilder.EffectiveInputs
EXPECT_EQ(androidMaxSize, 8192U);
EXPECT_EQ(keyBefore, keyAfterShadowedPresetChange);
EXPECT_EQ(sharedEngineCallsAfterProjectB, 1);
EXPECT_EQ(privateVariantCalls, 1);
EXPECT_NE(oldToolKey, newToolKey);
EXPECT_EQ(newToolCasBytesWritten, 0U);
```

- [x] 运行 C，确认缺少任务描述和绑定。
- [x] 在 AssetBuildTask.cpp 按来源、生成器和目标分组，每产品一个生产者。读入有界不可变输入，复核阶段 1 文件记录，按实际读入的完整字节或规范语义计算键。分开保存发布证据中的原始输入与用于复用的参数。分析库的 64 位摘要不能直接当作 CAS 地址。

| 任务 | 进入键的特有输入 | 不引起该任务重转 |
| --- | --- | --- |
| Scene | 场景与递归放置文档的有效作者值、Schema、合成器版本、内嵌身份、资源 Kind 和策略 | 引用产品像素、几何字节 |
| Material | 版本、自身身份、纹理完整身份、Kind 和生效策略 | 纹理字节 |
| InputMapping | 映射 ID、规范映射内容、编码版本 | 其他映射、初始顺序 |
| 输入索引 | 有序成员 ID、路径、成员摘要、初始项和优先级 | 未选映射 |
| Mesh | glTF、实际读取的缓冲内容及其用途、转换设置、Forge 工具和补丁指纹 | 无关缓冲、无影响的路径移动 |
| Texture | PNG、最终 maxSize、DDS 或 KTX、转换器指纹 | 纯转换的 ID、路径、标签和被覆盖设置 |

- [x] 在 BuiltinBuilder.cpp 组装版本化 KeyInputs，按实际私有输入选择域。只纳入影响结果的参数，保留影响字节的路径和身份。排除搜索标签时只移除已知作者元数据，保留普通业务字段。验证值集合、编码、逐项 Kind、依赖和输出路径。通用值名按输出槽定义，禁止缓存其他项目的绑定。首版主块由完整 ProductId 与主用途确定。索引为包级任务。
- [x] 运行 C、D，核对纯转换一次、独立绑定两次，重复生产者、缺值、伪造依赖、越根及路径别名均拒绝。
- [x] 提交 `feat: 按有效输入生成构建键并绑定当前产品`。

### Task 7: 场景、材质、映射与索引编码

**文件**　新增 `B/Private/BuiltinRecipes.h`、`B/Private/SceneAssetCook.cpp`、`B/Private/MaterialCook.cpp`、`B/Private/MappingAssetCook.cpp`、`T/BuiltinRecipeTests.cpp`。修改 `B/CMakeLists.txt`、`T/CMakeLists.txt`。对照 `B/Private/SceneCook.cpp`、`B/Private/InputCook.cpp`、`A/Private/NativeAssets.cpp` 和 `A/Private/AssetGraphs.cpp`。

**接口**　消费任务 6 的 BuildTask 与 BoundProduct。分别提供 `Result<Bytes> EncodeSceneAsset(const BuildTask& task)`、`Result<Bytes> EncodeMaterial(const BuildTask& task)`、`Result<Bytes> EncodeMapping(const BuildTask& task)`、`Result<BuildTask> MakeIndexTask(std::span<const BoundProduct> mappings, std::span<const input::MappingActivation> initial)`、`Result<Bytes> EncodeMappingIndex(const BuildTask& task)` 和共享校验入口 `Result<void> ValidateRecipe(const BuildTask& task, std::span<const std::byte> bytes)`。

- [x] 先写独立解码断言。普通数值取区别于分析占位值的变换，资源含显式 SubId 3，两处策略分别 Hard 和 Soft。映射尾号 3000、优先级 0，另有未激活成员。

```cpp
// BuiltinRecipes.RealSceneValues
EXPECT_EQ(decodedTransform, authoredTransform);
EXPECT_EQ(decodedResource.SubId, 3U);
EXPECT_EQ(decodedSites, plannedRuntimeSites);
EXPECT_EQ(materialMember, "Materials/00000000000000000000000000006000.material.recipe");
// BuiltinRecipes.MappingIndex
EXPECT_EQ(initialPriority, 0);
EXPECT_EQ(decodedBindings, authoredBindings);
EXPECT_EQ(rebuiltAfterPriorityChange, indexOnly);
EXPECT_FALSE(corruptInactiveMember.has_value());
```

- [x] 运行 C，确认编码或往返失败。
- [x] 在 SceneAssetCook.cpp 从任务快照重新用 DecodeSceneSourceV2 读取真实值，复用 ComposePrefab 和现有 SceneRecipeCodec 的普通字段编解码。为新版资源建立带版本的二进制封套，把新版资源 JSON 在合成前替换为逐位置令牌，合成后只保留实际生效的令牌并按稳定次序重新编号。封套包含普通 Recipe 字节和资源表，按实例、对象和字段定位保存 Kind、完整 ProductId 和有效策略，解码后逐位置对照计划。不得编码 Registry 的占位文本或丢失覆盖。旧版路径入口保持原状。
- [x] 在 MaterialCook.cpp 编解码 v1 二进制描述，含自身 ID、baseColorTexture 身份、Kind 和运行策略。用有版本的 CBOR 数组表达固定顺序，拒绝尾随数据、错版、未知 Kind 和错身份。Scene 和 Material 的命中也走 ValidateRecipe。
- [x] 在 MappingAssetCook.cpp 复用 `input::content::EncodeRecipe`、`DecodeRecipe`、`RecipeMember`、`RecipeDigest` 和 `EncodeInputIndex`。只在所有受选映射验证后构造索引任务。保持 `Input/<id>.input.recipe` 和 `Input/index.json`。校验全部成员、唯一性和初始项，禁止为索引、Prefab、Schema、预设或外部缓冲发明 ProductId。
- [x] 运行 C、R，核对绑定变化仅更新对应映射和受影响索引，初始优先级变化只更新索引，旧场景和输入回归通过。
- [x] 提交 `feat: 编码内建场景材质与逐项输入产品`。

### Task 8: 将真实 Forge 转换接入任务生成器

**文件**　新增 `B/Private/ForgeCook.{h,cpp}`、`T/ForgeCookTests.cpp`。修改 `F/Private/RenderAssetInputs.{h,cpp}`、`F/Private/Main.cpp`、`F/CMakeLists.txt`、`B/CMakeLists.txt`、`T/CMakeLists.txt`、`Tests/CMakeLists.txt`。参照 `cmake/ConvertRenderAsset.cmake` 和 `cmake/PanguBuildTool.cmake`。

**接口**　消费 BuildTask。提供 `Result<Bytes> RunForge(const BuildTask& task, const ForgeTools& tools, const Path& scratch)`、`Result<void> ValidateForge(const BuildTask& task, std::span<const std::byte> bytes, const ForgeTools& tools)`。ForgeTools 指向宿主 PanguRenderAssetTool 与 ForgeAssetPipelineCmd，并记录可执行文件与 `Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch` 的真实指纹。

- [x] F 组用独立 TOOL_NAME `PanguBuiltinForge` 和相同 B 源目录，传 `-DPANGU_BUILD_FORGE_ASSET_PIPELINE=ON` 及宿主 C、Apple Objective-C++ 编译器参数。仅此配置登记 PanguForgeCookTests，内层匹配 `^PanguForgeCookTests[.]`，显式依赖两个工具。用实际 wall、外部缓冲和 PNG 做独立转换。

```cpp
// ForgeCook.FullBytes
EXPECT_EQ(meshRun1, meshRun2);
EXPECT_NE(meshKey, changedPatchKey);
EXPECT_NE(meshHash, changedVerticesHash);
EXPECT_FALSE(movedMeshWithoutBuffer.has_value());
// ForgeCook.TargetAndSize
EXPECT_EQ(desktopMagic, "44445320");
EXPECT_EQ(mobileMagic, "ab4b5458203131bb0d0a1a0a");
EXPECT_EQ(longestEdgeAfterLimit, 4);
EXPECT_EQ(converterStartsOnHit, 0);
```

- [x] 运行 F，确认现有暂存不处理尺寸限制或适配入口缺失。
- [x] 在 PanguRenderAssetTool 为 texture 增加可选正整数上限，保持原参数兼容。复用现有 PNG 解码，超限时用 Forge 已带的 stb_image_resize 和 stb_image_write 在私有目录生成等比缩小的 PNG，长边取上限、短边就近取整且至少 1，不放大。用 8×4 到 4×2、无上限、损坏输入验证。缩放规则纳入版本。
- [x] 在 ForgeCook.cpp 按任务输入复原私有相对布局，禁止读未声明 URI。用等长 src、out 目录执行现有 mesh 或 texture 暂存及 `-pgltf` 或 `-pt --out-dds`、`-pt --out-ktx` 转换，显式 `--force`。子进程失败、超时或取消均丢弃暂存。对 mesh 复用 validate-mesh，纹理复核完整容器、尺寸和格式。命中只验证，统计时区分验证与实际转换。
- [x] 运行 F、R。确认完整 GeometryTF 字节稳定，Android、iOS 选 KTX，三个桌面选 DDS，移动文件后 URI 以新位置解析。宿主转换证据与移动设备运行分列。
- [x] 提交 `feat: 接入可复用的 Forge 网格和纹理转换`。

### Task 9: 候选物化、输入复核和事务交接

**文件**　新增 `A/Public/AssetCookSession.h`、`A/Private/AssetCookSession.cpp`、`B/Private/CookCandidate.{h,cpp}`、`T/CookCandidateTests.cpp`。修改 `A/Private/AssetDatabase.{h,cpp}`、`A/Public/AssetRegistry.h`、`A/Private/AssetRegistry.cpp`、`T/AssetDatabaseWorker.cpp` 和对应构建接线。

**接口**　提供 `Result<CookSession> BeginCook(const ScanRequest& scan, const Path& destination)`、`RefreshResult CookSession::Refresh()`、`Result<void> CookSession::Revalidate(const CookPlan& plan) const`。B 提供 `Result<Candidate> Materialize(const CookPlan& plan, std::span<const BoundProduct> products, const std::optional<Bytes>& index, const Path& scratch)`。Candidate 拥有私有目录、按域成员表、输入清单摘要和逐任务证据。只移动会话持锁至交接回调结束。

- [x] 在同配置不同根、不同配置同根及别名根上并发，注入新文件、等长恢复时间戳、已读缓冲变化、成员碰撞、写满和交接失败。用模拟接收方保留上次成功凭据。

```cpp
// CookCandidate.SingleWriter
EXPECT_EQ(successfulConcurrentWriters, 1);
EXPECT_TRUE(retryAfterSecondLockFailure);
// CookCandidate.SnapshotChanged
EXPECT_EQ(handOffsAfterSourceChange, 0);
EXPECT_EQ(previousReceipt, receiptAfterFailure);
EXPECT_EQ(sameOutput.ContentHash, original.ContentHash);
EXPECT_NE(sameOutput.InputManifestHash, original.InputManifestHash);
EXPECT_EQ(bytesAfterDeletingCache, originalBytes);
```

- [x] 运行 C，确认阶段 1 的单次 Refresh 写锁不能保护完整交接。
- [x] 从 AssetDatabase 提取可由会话持有的现有 writer.lock 保护。固定先取项目与目标配置的数据库锁，再锁定解析别名后的实际目标根。第二锁失败释放第一锁并报告忙，Refresh 复用同一写权，编辑器只读不取写锁。进程退出可恢复，禁止持 DDC 锁调用交接。独立解析缓存可更新，不能冒充最近发布状态。
- [x] 在 CookCandidate.cpp 按 Owner 隔离私有输出。沿用 `Meshes/<相对键换为 .bin>`、`Textures/<相对键换为 .tex>`、Scenes 下的 `.scene.recipe`、`Materials/<id>.material.recipe` 和任务 7 的 Input 路径。检查规范键、物理别名、越根、重复归属、缺失和额外文件。独立写出并重读校验长度及摘要，禁止链接回 CAS。按 ProductId 排序，在 BuildRoot 以摘要保存不可变输入清单，含原始输入摘要、BuildKey、产物摘要及包级索引证据。绝对路径、临时名、命中统计不进产品。
- [x] 在 Revalidate 重新枚举成员并对照本轮源、伴随、辅助文件、策略、工具和原件读集，防止生成期间文件变化污染键。生成器只读取已核对的快照，返回 DDC 前核对输入及输出，交接前再次复核全组。失败丢弃私有候选，保留已验证 DDC 记录。新增 `CookCandidate.ReadersDuringReplace`，断言 `EXPECT_TRUE(completeOld || completeNew || freshRescan)`。
- [x] 运行 C、H，确认旧入口不变、清理缓存不破坏候选、杀进程后可重试。
- [x] 提交 `feat: 固定构建输入并交接独立的产品候选`。

### Task 10: 串接 PanguBuildTool 并证明零重转

**文件**　新增 `B/Private/BuiltinCook.{h,cpp}`、`B/Private/BuiltinCookCommand.{h,cpp}`、`T/BuiltinCookIntegrationTests.cpp`、`T/BuiltinCookFixture.h`。修改 `B/Private/Main.cpp`、`B/CMakeLists.txt`、`T/CMakeLists.txt`。真实转换端到端测试编入 F，命令行解析与无 Forge 闭包编入 C。

**接口**　提供 `Result<CookReport> CookBuiltin(const BuiltinCookRequest& request, const CandidateSink& accept)`。请求组合 ScanRequest、CookSelection、BuildSettings、ForgeTools、缓存选项、BuildRoot 和目标根。CandidateSink 为 `std::function<Result<void>(const Candidate&)>`。CookReport 记录所选成员、逐任务 BuildKey、各块 ContentHash、实际编码集合及统计。命令入口 `int RunBuiltinCook(std::span<const std::string_view> args)`，成功返回 0，失败非零并输出定位信息。

- [x] 构造[OriginGame 同构夹具](../specs/2026-12-25-asset-system-design.md#origingame-验收样例)，复用真实 PNG、wall.gltf 和 wall-data.bin。两个放置共享 wall，1020 覆盖到 tile，right-panel 保留在源树但无根不选。固定目标、工具，打乱枚举顺序做两次禁用缓存的干净 Cook，再做冷、热和故障重试。

```cpp
// BuiltinCook.CleanParity
EXPECT_EQ(cleanA.TaskKeys, cleanB.TaskKeys);
EXPECT_EQ(cleanA.Products, warm.Products);
EXPECT_EQ(cleanA.ChunkHashes, warm.ChunkHashes);
EXPECT_EQ(cleanA.MemberBytes, warm.MemberBytes);
EXPECT_TRUE(warm.Encoded.empty());
// BuiltinCook.Invalidation
EXPECT_EQ(afterPixelEdit.Encoded, tileTextureOnly);
EXPECT_EQ(afterBufferEdit.Encoded, wallOnly);
EXPECT_TRUE(afterDatabaseRemoval.Encoded.empty());
EXPECT_EQ(afterRecordsRemoval.CasBytesWritten, 0U);
EXPECT_TRUE(retryAfterSinkFailure.Encoded.empty());
```

- [x] 运行 C、F，确认新入口缺失或热构建仍调用编码器。
- [x] 在 BuiltinCook.cpp 依次调用 BeginCook、Refresh、PlanCook、PlanTasks。按构建依赖稳定排序，在进入 GetOrBuild 前完成前置任务，在生成回调内调用任务 7、8 的编码器。命中与生成共用校验和 BindProducts。最后单独构建映射索引，Materialize 后 Revalidate 并调用 accept。按实际调用计数，记录首个差异任务，禁止以 CAS 复用数推算重转次数。
- [x] 在 Main.cpp 接入显式 `PanguBuildTool cook-builtin --request <request.json>`。内部 v1 请求以 UTF-8 JSON 承载 `version`、`engineRoot`、`projectRoot`、`buildRoot`、`destination`、`target`、`mounts`、`owners`、`initialMappings`、`cook`、`cache` 和 `tools`，对应上述类型。`cook` 使用[规格示例](../specs/2026-12-25-asset-system-design.md#选择性-cook)的五个键，另支持 `plugins` 和 `defaults`。拒绝未知版本、缺失必需值、可写目录与作者根重叠。工具路径由可信宿主给出。命令接收方将完整候选保存在指定根下新的独立目录，成功后输出该路径与清单摘要，失败不返回旧目录。测试用请求不改变 Project.toml。
- [x] 补 `BuiltinCook.RecoveryMatrix`，每行从相同基线独立执行，与该变体的禁用缓存结果逐成员核对。对缓存内容的故障操作集中在测试存储适配器，业务层只调用公开接口。

| 变体 | 断言 |
| --- | --- |
| 改 tile 像素并恢复时间戳，再单改 wall-data.bin | 分别仅 Texture、Mesh 重转，wall 主产品 0 仍含两个 Mesh、三个 Primitive |
| 移动 brick.png 和 .meta，改非导出标签，修改被遮蔽的预设 | 路径或证据随之更新，转换次数为 0，作者文件未被 Cook 改写 |
| 删除再恢复 tile 材质，缺失、损坏和复制伴随文件 | 报 1020 引用链或配对冲突，无成功交接，恢复后不要求修改引用者 |
| 仅删分析库、仅删 Records、清空整个域 | 分别重分析仍命中、重算仍复用 CAS、全部冷建，身份与产品相同 |
| 双值任务缺一块，重排 1、3 后加入已登记 4 | 整项重建，无关任务命中，编号稳定，已删 2 不回退到主产品 |
| 只读空缓存、低空间、提交 DDC 后接收方失败 | 前两者完整直出，后者不改变上次凭据，恢复可写后重试复用已提交任务 |
| 两次干净构建中人为改变同键输出 | 对比器报告首个不同生成器、键和值名，校验模式拒绝交接 |
| 切换桌面和移动目标、关闭 Forge 工具 | 格式不串用，无渲染请求可独立成功，有请求且需生成时明确失败 |

- [x] 运行 D、C、F、H、E、R，核对进程退出码、内层断言和物理字节。额外执行 `BuiltinCook.Command` 的路径含空格和中文用例，要求 `EXPECT_EQ(cliReport.ChunkHashes, directReport.ChunkHashes)`。
- [x] 提交 `feat: 串接内建增量 Cook 并验证干净构建一致性`。

### Task 11: 三桌面成本基线与回归验收

**文件**　新增 `T/BuiltinCookCostsTests.cpp`，修改 `B/Private/BuiltinCook.{h,cpp}`、`T/CMakeLists.txt`、`Tests/README.md`、`Source/Developer/README.md`、`A/README.md`、`D/README.md`、`wiki/foundation/derived-data-cache.md`、`wiki/runtime/assets.md` 和本计划。

**接口**　消费 CookBuiltin 返回的 CookReport 及阶段 1 的 RegistryScanCosts，沿用 F 组，新增 `BuiltinCookCosts.OriginAndTexture1000`。无新增产品接口。

- [x] 对同构场景与 1000 对纹理及伴随文件各执行冷、热、单文件修改，显式选中扩充纹理。区分重复内容与独立内容，修改目标选用尚未入库的像素，断言 `EXPECT_EQ(selectedTextures, 1000U)`、`EXPECT_EQ(hotConversions, 0U)`、`EXPECT_EQ(editedConversions, 1U)`、`EXPECT_EQ(editedMembers, cleanEditedMembers)`。在同一用例校验统计完整性，断言 `EXPECT_EQ(reportedEncodedSet, observedGeneratorCalls)`、`EXPECT_EQ(reportedCandidateBytes, measuredMemberBytes)`。
- [x] 运行 F，确认缺失统计字段或未采集真实转换计数。
- [x] 补齐 `B/Private/BuiltinCook.{h,cpp}` 中的计时与统计。逐轮输出枚举数、摘要字节、解析命中、建图和数据库读写耗时、数据库大小、峰值内存、DDC 命中任务、唯一内容、CAS 新写与复用字节、各域物理占用、重编码集合及耗时、候选写出字节和总耗时。候选字节单列，真实发布字节留给阶段 3。耗时只作基线。
- [x] Windows 执行开头配置、构建与 D、C、F、H、E、R。检查实际链接命令和部署清单，验证宿主独立工具图和 Modular Editor 可构建、现有 Game 无 DDC 或 AssetTools 依赖。分开记录两种链接模式的现有证据与本次实测。
- [x] Ubuntu、macOS 分别执行以下命令，在相应目录按开头六组逐一运行 CTest，将 `windows-full` 对应替换为 `linux-full`、`macos-full`。只执行无窗口用例。核对各宿主独立锁、替换、杀进程恢复和同宿主确定性。不同宿主的工具指纹可不同。

```powershell
ssh -o BatchMode=yes moozen-ubuntu 'cd /home/moozen/WindowsGit/PanguEngine && cmake --preset linux-tests && cmake --build --preset linux-full'
ssh -o BatchMode=yes moozen-macos 'cd /Users/moozen/WindowsGit/PanguEngine && cmake --preset macos-tests && cmake --build --preset macos-full'
```

- [x] 更新文档和任务状态，记录基线与关键提交、平台、配置、根组和内层数量、失败及复验、成本数字、静态检查、未验证项与下一阶段交接。核对移动链接证据，有缺口明确列待验。保留正式测试。
- [x] 提交 `test: 验证内建 Cook 三桌面回归与增量成本`。

- [x] 关闭整分支复审遗留的 Windows 几何校验异常退出问题，确认无运行任务依赖后清理本计划临时目录。

## 阶段验收记录

阶段二在 `feat/asset-stage-two` 分支执行。以下为各任务通过评审时的定向结果。组名见上方执行入口，数量为内层用例数。三桌面完整回归与成本基线在任务 11 汇总。

| 任务 | 关键提交 | 结果 |
| --- | --- | --- |
| 1 域与键 | `7b84b678` | Windows D 5/5。覆盖工作区隔离、规范键与标准摘要向量。 |
| 2 整项事务 | `ab234817` 至 `c8d0f0aa` | Windows D 14/14，Ubuntu、macOS 各 16/16。修复叶链接重建、低预算误隔离与冲突标记回退。若共享介质完全不可写，冲突仅能在当前进程封禁并报告。 |
| 3 并发与租约 | `cef49be8`、`177183ef` | Windows D 22/22，Ubuntu、macOS 各 24/24。修复 macOS 并发创建锁文件失败后，共享内容用例连续通过 100 轮。索引锁故障时仍拒绝冲突键。 |
| 4 预算与回收 | `bd5f2d03` 至 `85cf50a2` | Windows D 32/32，Ubuntu、macOS 各 34/34。覆盖 T02、T03、稀疏文件分配量、低空间重试与保留待复用对象。未测大缓存离线回收耗时。 |
| 5 生效闭包与原件 | `ab78e483`、`f06e7b8b` | Windows C 5/5、H 42/42、E 1/1，Ubuntu、macOS C 各 5/5。过滤非运行时和禁用挂载原件。显式初始映射须与同轮扫描的顺序和优先级一致。 |
| 6 任务键与绑定 | `2ded5709` 至 `c27d433e` | Windows 在 `b1cd0b87` 通过 C 12/12、D 32/32、H 42/42、E 1/1，Ubuntu 通过 C 12/12、H 45/45，macOS 通过 C 12/12、H 42/42。补齐挂载提供者身份回退后，Windows C 13/13、H 42/42。 |
| 7 内建编码 | `90506b3e`、`6522a275` | 真实场景、材质、InputMapping 和派生索引。补齐 CBOR 解码边界。Windows 最终 C 16/16，Ubuntu 与 macOS 中间树 C 各 15/15。 |
| 8 Forge 编码校验 | `f570a853`、`5ceb989e` | 三桌面 F 各 2/2。验证真实 GeometryTF、桌面 DDS 和宿主侧 KTX，补齐 DDS 头部校验。 |
| 9 固定输入与候选 | `b845fa72`、`a790176f`、`b0867ed0` | Windows 最终 C 19/19、H 42/42，Ubuntu、macOS 中间树 C 各 19/19。覆盖 Windows 长路径清理、归属校验、损坏清单修复和交接互斥。 |
| 10 内建命令与恢复 | `1e638330`、`46792590`、`21950bdf`、`63895600`、`610060c4` | 真实 v1 请求、禁用 DDC 对照、故障恢复和写根消歧。macOS 最终 C 24/24。其他平台最终结果见下表。 |
| 11 成本与三桌面回归 | `95158cdf` | 真实 Forge 转换与 1,000 对纹理定向增量测试，三桌面六组汇总如下。 |

### 三桌面正式回归

计划基线为 `main@5662ec48`。正式验收源码为 `95158cdf5cfd4da97cf3a55d216bf9c27a873165`，Git tree 为 `c3067a0904e6780b939eed8e6b10da473473af54`。Windows 从本地 checkout 配置，Ubuntu 和 macOS 分别通过 SMB 挂载读取同一 checkout，分别从各宿主原生 BuildRoot 构建和运行。Windows、Ubuntu、macOS 使用 `windows-tests`、`linux-tests`、`macos-tests` 配置，使用 `windows-full`、`linux-full`、`macos-full` 构建并通过计划开头的六组筛选逐组运行无窗口 CTest。Ubuntu 与 macOS 保留严格 Git 锁检查，沿用同一 checkout 的 `core.autocrlf=true`，设置 `GIT_OPTIONAL_LOCKS=0` 避免争用可选索引写锁。

| 宿主 / 编译器 | D | C | F | H | E | R |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows / Clang 23.1.5 | 33/33 | 22/22 | 6/6 | 42/42 | 1/1 | 4/4 |
| Ubuntu / Clang 23.1.0 | 34/34 | 22/22 | 6/6 | 45/45 | 1/1 | 4/4 |
| macOS / Clang 23.1.2 | 34/34 | 24/24 | 6/6 | 42/42 | 1/1 | 4/4 |

D、C、F、H 各自有一项根 CTest，表中统计其内层。E 是直接注册的 Scene Editor 对照，R 是四项根注册（SceneCook、AssetBatch、Input.Deployment、Renderer.ConvertAssets）。D 复验独立进程锁、替换、中断和清理保护，C 与 F 复验跨轮快照、全字节确定性、修改与损坏恢复。工具指纹可随宿主变化。各宿主分别验证本机干净 Cook 和增量 Cook 的成员与摘要一致。

- 任务 3 在 macOS 修复锁文件并发创建后，同一共享内容用例连续通过 100 轮。任务 7 的 Windows `Input.Deployment` 曾因工作区改动触发严格 Git 版本校验，提交准备文档后从干净 checkout 重跑通过。
- 任务 9 的 Windows 长路径清理红灯复现了缓存实体文件未删，修复后通过超长路径定向回归和正式 D 组。损坏清单恢复的 C 红灯补齐后通过，H 曾在 Foundation 测试发现阶段超时，同一命令重跑通过。
- 任务 10 初次在 macOS 的 libc++ 处遇到 const `split_view` 编译失败，移除该依赖后通过。随后针对 APFS 和网络卷的路径别名补齐回归。最后一轮首次 SSH 组合命令丢失 CTest 筛选引号，单独重跑通过。
- 任务 11 在 Windows 先接入正式用例，构建缺失的 `CookReport` 字段时报错。实现后正式全量构建和定向组通过，最终源码再次通过同组。最终 Windows F 内层成本用例耗时 207.74 秒。本次 Ubuntu 和 macOS 的 Input.Deployment 分别用时 1,127.57 秒和 2,035.29 秒。两项均在正式超时限制内一次通过。
- 改动执行了仓库格式、差异检查和实际目标编译数据库的 `clang-tidy`。保留 Windows STL `file_size` 位标志枚举静态诊断、既有 SDK／初始化器和测试提示，以及生产构建的 XInput `importeddllmain` 链接告警。

### 链接与部署边界

| 实际证据 | 结果 |
| --- | --- |
| 本轮 Windows 独立工具 | 正式测试图构建 PanguBuildTool 和 Forge 测试目标。查询 PanguBuildTool.exe 实际链接命令可见 `PanguAssetTools`、`PanguBuiltinCook`、`PanguDerivedDataCache`。 |
| 本轮 Windows 生产 Modular Editor | `cmake --preset windows`，再用 `cmake --build --preset windows --target PanguEditor` 构建。实际 PanguEditor.exe 链接 `PanguAssetTools`，DDC 仍由工具持有。 |
| 本轮 Windows 有效 Game 交付图 | 对 OriginGame 以 `Scripts/build.ps1 build -Project .\Projects\OriginGame -Kind Game -LinkMode Modular -Target OriginGameDeployGame` 执行一次，再以 Monolithic 执行一次。实际链接命令和部署目录分别复核，Modular 48 文件，Monolithic 37 文件，均无 AssetTools、DerivedDataCache、BuiltinCook 或分析索引。 |
| Android 已有包的复核 | 两份 ARM64 Debug Gradle 图的 `libPanguPackagedGame.so` 链接命令无三份开发库。Modular / Monolithic APK 分别 56 / 45 项，无开发库或缓存文件名。阶段 1 的正式历史证据见[阶段 1 验收](2026-12-26-asset-stage-one.md#阶段-1-实施与验收记录)。 |
| iOS 已有中间产物的复核 | Monolithic Release Native 内的 `OriginGame.app` 为 arm64，只见 OriginGame 和 Info.plist，`otool -L` 未见开发库动态依赖。iOS 本轮缺少排除静态链接的最终链接命令和完整包成员证据。 |

移动本轮使用已存在的产物进行复核。移动包重建、双模式最终链接与完整包的补充验证、移动设备运行均待验。阶段 2 的 Forge 移动 KTX 仅属宿主转换覆盖。

### 成本基线

`BuiltinCookCosts.OriginAndTexture1000` 使用 OriginGame 同构场景、真实网格和纹理，另外显式选中 1,000 对 PNG 与伴随文件。999 张扩充纹理使用相同 PNG，另 1 张使用不同 PNG，所有伴随文件的身份各自独立。Origin 闭包本身选择 1 张纹理。每个基线各运行冷建、热建、改写一个 PNG、禁用 DDC 的修改对照，表格同样按此顺序列值。无 DDC 对照使用独立空分析数据库并保留正式会话与校验。修改使用此前从未入库的合法像素。三桌面热轮实际 Forge 启动均为 0，编辑轮均为 1，编辑后的成员与干净对照逐字节相同。独立生成回调核对重编码任务集合，接收方实读核对候选成员长度总和。

摘要字节取 Registry 枚举产生的摘要输入量，解析命中来自实际复用的分析记录。DDC 唯一对象数按当轮使用过的域各自去重求和，域占用按宿主报告的分配量，CAS 安装复用与任务读取命中各自计数。峰值取宿主进程累计驻留高水位，包含先前轮次，Forge 子进程独立。编码时长覆盖生成器调用与其中的 Forge 校验，Cook 总时长包含校验与同步接收方回调。所有时间仅作基线。候选成员字节单列，发布字节由阶段 3 实测。

每次运行的完整集合和原始纳秒值存入宿主 `<BuildRoot>/Tests/PanguForgeCookTests.BuiltinCookCosts.OriginAndTexture1000/Costs-<运行时间戳>/{Origin,Texture1000}/costs.json`。


#### Windows

| 指标 | Origin 同构 | Origin 同构 + 1,000 对纹理 |
| --- | ---: | ---: |
| 枚举文件 | 11 / 11 / 11 / 11 | 2011 / 2011 / 2011 / 2011 |
| 枚举摘要字节 | 6084 / 6084 / 5096 / 5096 | 1214084 / 1214084 / 1213096 / 1213096 |
| 枚举 ms | 1.324 / 1.191 / 1.242 / 1.393 | 151.637 / 63.354 / 94.475 / 73.207 |
| 解析命中 | 0 / 8 / 7 / 0 | 0 / 1008 / 1007 / 0 |
| 分析 ms | 2.201 / 1.970 / 1.852 / 2.275 | 450.559 / 277.942 / 263.604 / 210.199 |
| Registry 建图 ms | 0.290 / 0.165 / 0.113 / 0.158 | 10.383 / 9.316 / 7.232 / 6.806 |
| 数据库读 ms | 0.009 / 0.529 / 0.348 / 0.012 | 0.020 / 19.759 / 27.425 / 0.024 |
| 数据库写 ms | 3.754 / 1.768 / 2.779 / 5.876 | 96.296 / 6.624 / 32.788 / 24.739 |
| 分析数据库字节 | 2766 / 2766 / 2765 / 2765 | 304770 / 304770 / 304769 / 304769 |
| 进程驻留峰值字节 | 10108928 / 10264576 / 10309632 / 10309632 | 35610624 / 40095744 / 42602496 / 45649920 |
| DDC 任务命中 | 0 / 6 / 5 / 0 | 999 / 1006 / 1005 / 0 |
| DDC 唯一内容对象 | 6 / 6 / 7 / 0 | 7 / 7 / 8 / 0 |
| CAS 新写字节 | 3609 / 0 / 212 / 0 | 4781 / 0 / 212 / 0 |
| CAS 安装复用字节 | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| Engine 域占用字节 | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| Project 域占用字节 | 13784 / 13784 / 14144 / 0 | 18024 / 18024 / 18384 / 0 |
| 重编码任务 | 6 / 0 / 1 / 6 | 7 / 0 / 1 / 1006 |
| Forge 转换启动 | 2 / 0 / 1 / 2 | 3 / 0 / 1 / 1002 |
| 编码 ms | 244.069 / 0.000 / 56.218 / 190.533 | 186.781 / 0.000 / 58.575 / 109820.639 |
| 候选成员字节 | 3609 / 3609 / 2649 / 2649 | 1175609 / 1175609 / 1174649 / 1174649 |
| Cook 总耗时 ms | 412.435 / 111.658 / 184.943 / 291.613 | 21731.354 / 19907.755 / 20557.113 / 128154.041 |

#### Ubuntu

| 指标 | Origin 同构 | Origin 同构 + 1,000 对纹理 |
| --- | ---: | ---: |
| 枚举文件 | 11 / 11 / 11 / 11 | 2011 / 2011 / 2011 / 2011 |
| 枚举摘要字节 | 6084 / 6084 / 5096 / 5096 | 1214084 / 1214084 / 1213096 / 1213096 |
| 枚举 ms | 0.555 / 0.404 / 0.383 / 0.398 | 41.951 / 29.219 / 29.466 / 30.656 |
| 解析命中 | 0 / 8 / 7 / 0 | 0 / 1008 / 1007 / 0 |
| 分析 ms | 1.037 / 0.575 / 0.603 / 0.775 | 105.030 / 93.488 / 95.096 / 99.668 |
| Registry 建图 ms | 0.178 / 0.154 / 0.114 / 0.120 | 9.636 / 7.288 / 8.176 / 8.832 |
| 数据库读 ms | 0.009 / 0.285 / 0.279 / 0.005 | 0.012 / 21.271 / 21.995 / 0.015 |
| 数据库写 ms | 1.007 / 0.300 / 0.833 / 0.795 | 30.881 / 4.631 / 25.845 / 26.683 |
| 分析数据库字节 | 2766 / 2766 / 2765 / 2765 | 304770 / 304770 / 304769 / 304769 |
| 进程驻留峰值字节 | 7684096 / 7684096 / 7815168 / 7815168 | 28131328 / 31801344 / 35340288 / 38744064 |
| DDC 任务命中 | 0 / 6 / 5 / 0 | 999 / 1006 / 1005 / 0 |
| DDC 唯一内容对象 | 6 / 6 / 7 / 0 | 7 / 7 / 8 / 0 |
| CAS 新写字节 | 3609 / 0 / 212 / 0 | 4781 / 0 / 212 / 0 |
| CAS 安装复用字节 | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| Engine 域占用字节 | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| Project 域占用字节 | 49152 / 49152 / 57344 / 0 | 57344 / 57344 / 65536 / 0 |
| 重编码任务 | 6 / 0 / 1 / 6 | 7 / 0 / 1 / 1006 |
| Forge 转换启动 | 2 / 0 / 1 / 2 | 3 / 0 / 1 / 1002 |
| 编码 ms | 189.239 / 0.000 / 80.594 / 188.973 | 318.428 / 0.000 / 112.593 / 100798.951 |
| 候选成员字节 | 3609 / 3609 / 2649 / 2649 | 1175609 / 1175609 / 1174649 / 1174649 |
| Cook 总耗时 ms | 279.704 / 78.315 / 160.225 / 267.249 | 10594.689 / 9869.272 / 10023.335 / 118828.685 |

#### macOS

| 指标 | Origin 同构 | Origin 同构 + 1,000 对纹理 |
| --- | ---: | ---: |
| 枚举文件 | 11 / 11 / 11 / 11 | 2011 / 2011 / 2011 / 2011 |
| 枚举摘要字节 | 6084 / 6084 / 5096 / 5096 | 1214084 / 1214084 / 1213096 / 1213096 |
| 枚举 ms | 0.824 / 0.904 / 1.265 / 0.875 | 124.124 / 95.182 / 134.754 / 83.536 |
| 解析命中 | 0 / 8 / 7 / 0 | 0 / 1008 / 1007 / 0 |
| 分析 ms | 1.834 / 1.455 / 9.469 / 1.579 | 416.954 / 342.036 / 281.120 / 290.000 |
| Registry 建图 ms | 0.369 / 0.129 / 0.144 / 0.075 | 7.728 / 5.112 / 5.524 / 6.663 |
| 数据库读 ms | 0.012 / 0.226 / 0.321 / 0.008 | 0.024 / 40.314 / 21.257 / 0.024 |
| 数据库写 ms | 2.135 / 0.392 / 3.230 / 1.905 | 28.563 / 3.713 / 29.968 / 21.280 |
| 分析数据库字节 | 2766 / 2766 / 2765 / 2765 | 304770 / 304770 / 304769 / 304769 |
| 进程驻留峰值字节 | 5238784 / 5365760 / 5394432 / 5410816 | 34586624 / 40132608 / 43180032 / 46653440 |
| DDC 任务命中 | 0 / 6 / 5 / 0 | 999 / 1006 / 1005 / 0 |
| DDC 唯一内容对象 | 6 / 6 / 7 / 0 | 7 / 7 / 8 / 0 |
| CAS 新写字节 | 3609 / 0 / 212 / 0 | 4781 / 0 / 212 / 0 |
| CAS 安装复用字节 | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| Engine 域占用字节 | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| Project 域占用字节 | 49152 / 49152 / 57344 / 0 | 57344 / 57344 / 65536 / 0 |
| 重编码任务 | 6 / 0 / 1 / 6 | 7 / 0 / 1 / 1006 |
| Forge 转换启动 | 2 / 0 / 1 / 2 | 3 / 0 / 1 / 1002 |
| 编码 ms | 405.611 / 0.000 / 105.380 / 254.228 | 391.904 / 0.000 / 72.549 / 77355.862 |
| 候选成员字节 | 3609 / 3609 / 2649 / 2649 | 1175609 / 1175609 / 1174649 / 1174649 |
| Cook 总耗时 ms | 898.535 / 394.495 / 392.865 / 490.668 | 21012.356 / 16394.350 / 11869.231 / 87102.550 |

### 整分支评审与修复复验

任务 1 至 11 已通过逐项评审。整分支初审覆盖 `5662ec48..60adb979`。修复提交 `38644b6d` 将校验未完成与数据损坏分开处理，预取消、在途取消和超时后再请求仍能命中。统计盘点失败时保留内存计数、降级原因和已经验证的候选，缺失的计量值用 `null` 表示。补测同进程同键竞争、低水位暂存保护失败、未知平台拼写。原有 `validate-mesh` 调用仍使用原退出码和诊断。

下表为修复提交的定向复验。上方六组结果和成本基线仍对应 `95158cdf`。Windows 重新执行 `windows-full` 构建，Ubuntu 与 macOS 通过各自的 full preset 增量构建 `PanguBuildToolTestsPrecommit` 和 `PanguBuiltinForgeTestsFull`。三端均按原筛选执行 D、C、F，并复验 R 中的渲染转换。

| 宿主 | D | C | F | Renderer.ConvertAssets |
| --- | ---: | ---: | ---: | ---: |
| Windows | 35/35 | 22/22 | 7/7 | 1/1 |
| Ubuntu | 36/36 | 22/22 | 7/7 | 1/1 |
| macOS | 36/36 | 24/24 | 7/7 | 1/1 |

**几何校验异常退出风险已关闭**　Windows UCRT 在未启用故障报告时可能通过 `_exit(3)` 结束进程，与 `validate-mesh --classify` 表示内容无效的退出码相同。修复 `bee51cd1` 让校验器在本轮私有工作目录中独占创建版本化结果目录，调用方同时核对退出状态和对应目录。缺少匹配凭据时返回 `kValidationUnavailable`，保留有效记录。原有 `validate-mesh <candidate>` 入口的退出码和诊断保持兼容。

追加回归使用真实子进程返回 `3` 且不创建凭据，模拟上层可观察到的异常退出。修复前 Windows 的 `InterruptedCachedValidation` 失败。修复后确认取消、超时及无凭据退出均保留预热记录，重试命中且无额外生成，真实截断网格仍判为无效。Windows 通过 `windows-full` 构建、Forge 定向用例 `FullBytes`、`InterruptedCachedValidation` 和 `RecoveryMatrix`（3/3）以及 `Renderer.ConvertAssets`（1/1）。Ubuntu 与 macOS 分别增量构建 `PanguBuiltinForgeTestsFull`，F 组各 7/7。格式及 Git 差异检查通过，实际 Forge 编译数据库的 clang-tidy 未报告改动行问题。追加复审通过，未发现新增问题。

**其他边界**　Windows DDC 长路径清理已有正式回归。极深候选目录或超长成员路径仍可能受宿主路径限制，析构时清理失败的诊断仍待完善。macOS 对 SMB、NFS 上尚未创建且 Unicode 规范等价的写根保守拒绝，可预建独立目录后按文件身份消歧。该行为只验证了比较规则，原生卷集成使用 APFS。

### 下一阶段交接

已形成可复核候选、按域产品与成员表、有效依赖、原件排除和工具侧输入清单，禁用 DDC 后仍可重建相同候选。阶段 3 固定真实 Catalog 和输入清单摘要，核验布局及包成员，在原子部署事务中提交并更新最近发布状态，验证中断恢复、真实发布字节和平台暂存。后续阶段验收部署后运行时加载、设备恢复、编辑器迁移和扩展工具。完整移动最终链接与设备结果保留待验。

## 交付判据

| 边界 | 必须提供的证据 |
| --- | --- |
| 通用缓存可独立使用（任务 1–4） | 无资产身份的生成器可用，T02、T03、损坏、只读、空间和进程中断可复验 |
| 内建 Cook 可独立运行（任务 5–10） | 显式入口可交付闭包，禁用缓存两次、冷建、热建和增量对照一致，未变时所有编码器调用为零 |
| 阶段 3 输入（任务 9–11） | 按域产品、有效依赖、块与物理成员、原件排除、工具侧输入清单和事务接收点齐全，删除 DDC 后候选仍完整 |
| 后续专项 | Catalog 与部署入口原子提交、发布后数据库中断恢复、包内加载和清理后设备恢复分别由阶段 3 至 5 验收。模拟接收方及宿主 KTX 转换不能替代这些证据 |
