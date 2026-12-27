# 资产系统阶段 1 资产扫描与依赖索引 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**目标**　让宿主构建工具和桌面编辑器对同一份磁盘输入给出一致的文件、身份、产品声明、依赖和诊断。清空缓存仍能重建，越权与非法环可追到具体引用位置。

**架构**　在 [AssetTools](../../../Source/Developer/AssetTools/README.md) 内先实现完整的只读扫描，以它作为增量分析的对照。Registry 持有不可变快照并封装可丢弃的 Asset Database。两个宿主分别编译同一套规则，保留现有项目入口。

**技术栈**　C++23、Clang、CMake 4.0+、Ninja、NlohmannJson、GoogleTest、CTest。

**规格**　[分期与验收](../specs/2026-12-25-asset-system-design.md#专项依赖与验收范围) · [资产系统规范](../../../wiki/runtime/assets.md) · [阶段 0 记录](2026-12-26-asset-stage-zero.md) · [开发库边界](../../../wiki/decisions/0046-developer-libraries.md)

## 全局约束

- 基线为本地 `main` 的 `39b503e8`。阶段 0 已有定向证据，未跑全量。以下任务已完成，验收范围见文末。先读 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[构建规范](../../../wiki/foundation/build-system.md#developer-共享开发库)、[命名规范](../../../wiki/foundation/cmake-naming.md) 和 [测试维护规范](../../../Tests/README.md)。
- 保留 RTTI，禁用异常。新增和修改的 CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)`，按宿主校验 Clang。普通静态库不设 `Pangu::` 别名。独立工具图不导入 Runtime 构建策略，游戏、Server 和移动目标不链接 Developer。
- 扫描、校验和缓存命中均不写作者源，不猜 ID、不修复编号、不触发转换。正式 OriginGame、旧清单及现有 Cook 保持原行为。测试在用例工作目录生成新版夹具，禁止改共享源码。临时日志放 `.superpowers/sdd/2026-12-26-asset-stage-one/`。
- [资产域](../../../wiki/decisions/0041-asset-domains-and-cook.md)和[身份](../../../wiki/decisions/0030-asset-product-identity.md)遵循既定决策。下文接口是开发库内部实施建议。挂载策略用类型化参数，插件根键、数据库编码和测试输入均不冻结为项目协议。
- 本阶段交付磁盘分析和静态校验。DDC、产品构建与发布事务留给阶段 2 起的专项。Taskflow 可独立验证。运行时等待与保活、设备替换、编辑器未保存视图及正式迁移分别在阶段 4 至 6 验收。

## 评审重点

1. 两个根中同名文件可并存，两个逻辑键指向同一物理文件须报告别名。见任务 2。
2. 多产品源只有 1 和 3 时，显式 0、已删除的 2 都不能取到 1。见任务 3。
3. 根目录枚举中断后，旧快照仍能读，但不能据此宣布资产可安全删除。见任务 4。
4. 同一目标同时出现在 Soft 和 Hard 字段中，先逐位置判权，再合并等待。见任务 5、6。
5. 文件等长改写并恢复时间戳、移动 glTF 后 URI 未变，热扫描均须与新建索引一致。见任务 7。

## 实施约定与验收入口

下文 `A/` 表示 `Source/Developer/AssetTools/`，`T/` 表示 `Tests/BuildTools/PanguBuildTool/`，`E/` 表示 `Source/Editor/SceneEditor/Core/`。每项列出的文件为修改范围，新增测试源同步登记到所属 CMakeLists.txt。按顺序执行任务 1 至 8。每次先加断言并确认失败原因，再实现并复验，提交前只暂存本任务文件。

下列命令从仓库根执行。H 是宿主组，E 是编辑器一致性用例，R 是已有回归。首次及接线变化后运行配置。每次修改源码或测试后先执行构建命令，再运行指定筛选。根构建会准备独立工具图，H 只负责调用内层 CTest。编译失败时先核对是否为预期缺失的接口，禁止用旧二进制验收。每个筛选单独执行，禁止用其他组通过掩盖空集合。

```powershell
cmake --preset windows-tests
cmake --build --preset windows-full
# H
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]AssetTools$' --no-tests=error --output-on-failure
# E
ctest --preset windows-full -R '^PanguSceneEditorCoreTests[.]AssetRegistryParity[.]' --no-tests=error --output-on-failure
# R
ctest --preset windows-full -R '^(BuildTools[.]PanguBuildTool[.](SceneCook|AssetBatch)|Input[.]Deployment|PanguSceneEditorCoreTests[.]AssetIndex[.].+)$' --no-tests=error --output-on-failure
```

H 每轮核对新增 GoogleTest 名称和断言结果。根组计数与内层用例数分开记录。R 核对四类回归均出现。所有自有 C++ 改动按仓库配置检查 clang-format 和 clang-tidy，分别使用独立工具图和引擎测试图的实际编译数据库。

### 任务 1　用产品身份测试接入宿主开发库

**文件**　新增 `A/CMakeLists.txt`、`A/Public/AssetIdentity.h`、`A/Private/AssetIdentity.cpp`、`T/AssetIdentityTests.cpp`。修改 `BuildTools/PanguBuildTool/CMakeLists.txt`、`T/CMakeLists.txt` 和 `Tests/CMakeLists.txt`。

**接口**　`pg::asset_tools` 内的 `ParseAssetId(string_view text) → expected<AssetId, AssetIssue>`、`FormatAssetId(AssetId id) → string`、`ProductId(AssetId assetId, uint32_t subId)`。AssetId 按 128 位值比较，与现有 `pg::scene::AssetId` 无损往返。Kind 独立校验。AssetIssue 拥有错误类别、逻辑键、位置、相关身份和原因。

- [x] 注册 `PanguAssetToolsTests`，沿用 `PanguPluginDiscoveryTests` 的 GoogleTest、RTTI、工作目录和独立编译选项。根用 `pangu_add_build_tools_tests` 注册 `GROUP AssetTools`、`BOUNDARY integration`、`TIER precommit`、`BUILD_TARGETS PanguAssetToolsTests`、`TEST_REGEX "^PanguAssetToolsTests[.]"`。
- [x] 写 `AssetIdentity.CanonicalValue`，断言 32 位大写十六进制输入输出为小写，前导零保留，全零、31 位、33 位和非十六进制失败。写 `AssetIdentity.ProductKey`，断言同源 0、1、4294967295 可区分，同号换 Kind 不产生新键。
- [x] 运行 H，确认错误来自缺少身份实现或断言失败，先排除未注册和工具链错误。
- [x] 实现上述值与转换，建立普通静态库 `PanguAssetTools`，由宿主图在已有第三方依赖之后引入，测试私有链接该库。仅复用纯值头，禁止引入完整 ECS。
- [x] 运行 H，核对两个用例通过。提交 `feat: 建立资产开发库与产品身份契约`。

### 任务 2　多根扫描、规范键与配对

**文件**　新增 `A/Public/AssetScan.h`、`A/Private/AssetScan.cpp`、`A/Private/AssetPath.cpp`、`T/AssetScanTests.cpp`、`T/AssetWorkspace.h`。核对 [PortableAssetPath](../../../Source/Runtime/Foundation/Public/PortableAssetPath.h) 与 `BuildTools/PanguBuildTool/Private/CookFiles.cpp` 的可移植路径规则。

**接口**　`ScanAssets(span<const AssetMount>) → ScanResult`。AssetMount 带虚拟前缀、物理根、Owner、可用范围及只读属性。ScanResult 分开返回完整性、排序文件表和诊断。文件记录保留原拼写、规范键、角色、配对、长度及完整内容摘要。

- [x] 写 `AssetScan.MountAndPair`，在 /Engine、/Game 和 /Plugins/weather 下放同名 PNG 和伴随文件。断言有三个候选，单独的 .meta 不成项。逐轮增删、移动、漏带伴随文件、添加孤立伴随文件，核对位置及扫描前后源树逐字节相同。
- [x] 写 `AssetScan.AliasAndEscape`，覆盖大小写及 Unicode 等价冲突、硬链接别名、越根链接、悬空链接、目录环和词法越界。用可创建链接的宿主验证真实文件系统，缺少权限单列未验项。
- [x] 运行 H，确认配对或物理边界用例失败。
- [x] 实现每次完整枚举与重新配对，按挂载前缀和规范相对键排序。复用既有规范化表，需共享的纯函数从工具侧抽到开发库并保留原调用回归。解析链接前后都检查边界，按物理文件身份识别别名。未知格式不自动成项，Schema 和实际使用的缓冲只记辅助输入。
- [x] 运行 H 和 R。提交 `feat: 实现只读多根资产发现与路径校验`。

### 任务 3　解析内建作者数据与产品声明

**文件**　新增 `A/Private/AssetAnalysis.h`、`A/Private/NativeAssets.cpp`、`A/Private/ExternalAssets.cpp`、`T/AssetAnalysisTests.cpp`、`T/AssetFixture.h`。领域复用点为 `Source/Runtime/ECS/Private/Content/SceneDocumentCodec.cpp` 和 `Source/Runtime/Input/Private/Content/MappingCodec.cpp`。

**接口**　`AnalyzeSource(const FileRecord&, const AnalysisContext&) → SourceAnalysis`。上下文提供经校验的输入、Schema、导入器和目标设置。结果含源身份、Kind、版本、标签、有效设置及来源、产品声明、逐位置引用、辅助输入和诊断。按[作者数据与导入](../specs/2026-12-25-asset-system-design.md#作者数据与导入)构造以下夹具。

- [x] 写 `AssetAnalysis.NativeVersions`。场景、Prefab、InputMapping 用 v2，Material 用 v1，另含 Import Preset。断言场景、输入、材质各声明主产品，Prefab 和预设无运行时产品。输入 ID 尾号 3000、优先级 0、原绑定保留。旧路径混入 v2、未知版本、错误字段类型均定位原字段，普通字符串不生成引用。
- [x] 写 `AssetAnalysis.ExternalInputs`。StaticMesh 和 BaseColorTexture 各声明主产品。验证 glTF 的相对缓冲、网络 URI、越界、错误导入器、损坏 .meta。用规格预设 4096、Android 覆盖 2048、单资产 8192 断言最终值 8192 且可查来源。拒绝预设继承及导入器不匹配。
- [x] 写 `AssetAnalysis.SparseProducts`。只读 FixtureMesh 映射为 1、3，nextSubId 为 4。重排后保号，0、2 不存在。拒绝重复、负数、小数、4294967296 和错误 Kind。计数器可为 4294967296 表示耗尽，不能回绕或小于等于现存最大号。
- [x] 运行 H，确认缺失产品或辅助输入断言失败。
- [x] 实现按后缀、版本和 Schema 的解码。复用已有领域校验，针对新版字段补纯解析适配，避免同图重复编译同名实现。保留放置、覆盖、字段及 URI 位置。省略 SubId 等价于 0，主产品不存在即失败。只读核对映射，不做导入分配和历史合并修复。
- [x] 运行 H 和 R。提交 `feat: 分析内建资产来源与产品声明`。

### 任务 4　不可变索引与反查

**文件**　新增 `A/Public/AssetRegistry.h`、`A/Private/AssetRegistry.cpp`、`T/AssetRegistryTests.cpp`。遵守 [ADR-0031](../../../wiki/decisions/0031-asset-registry-and-database.md) 的封装边界。

**接口**　`AssetRegistry::Refresh(const ScanRequest&) → RefreshResult`。请求含挂载、项目策略、目标和分析上下文。结果含可为空的 `shared_ptr<const RegistrySnapshot>`、过期标记、本轮诊断与统计。快照按规范键、AssetId、完整 ProductId 分别提供 `FindFile`、`FindSource`、`FindProduct`，返回同一快照内的只读匹配集合。查询者持有快照期间借用有效。

- [x] 写 `AssetRegistry.Conflicts`，在不同根和不同种类间复用一个 ID，反转枚举顺序后仍报告所有位置，无隐式胜者。坏文档按路径可见。验证 Kind、名称、状态过滤，标签 Environment.Building 匹配 Environment，不匹配 Env。
- [x] 写 `AssetRegistry.RefreshLifetime`，保留旧快照后移动 PNG 和 .meta，断言新旧路径各自可查且 ID 相同。注入枚举中断，首次无视图，后续保留上次视图并标记过期，禁止据此确认可删除。恢复后刷新成功。
- [x] 运行 H，确认冲突或快照生命周期用例失败。
- [x] 用任务 2、3 组装全量快照。每轮重建查找表和反向边，保留未解析目标及所有引用位置。完整枚举中有坏文件时仍发布带诊断的新视图。重建失败不覆盖现有快照。
- [x] 运行 H。提交 `feat: 提供可追溯的只读资产索引快照`。

### 任务 5　逐位置校验资产域与类型

**文件**　新增 `A/Private/AssetDomains.h`、`A/Private/AssetDomains.cpp`、`T/AssetDomainTests.cpp`，修改 `A/Private/AssetRegistry.cpp`。

**接口**　`ValidateReference(const ReferenceSite&, const DomainContext&) → ReferenceCheck`。ReferenceSite 带源位置、目标、期望 Kind 及生效的加载、交付和作用域策略。上下文包含 Owner、已挂载产品、直接依赖、启用状态及可信外部声明。返回解析结果和定位到引用点的诊断。

- [x] 按[资产域矩阵](../../../wiki/runtime/assets.md#资产域与引用权限)逐格写 `AssetDomains.DirectAccess`，分别验证 Hard、Soft、同域、显式直接依赖和仅传递可达。Engine Plugin 兼作 DLC 仍禁止引用 Project。可复用插件间接引入项目内容时显示完整链。
- [x] 写 `AssetDomains.ExternalAndScope`，覆盖同名 Plugin ID、缺失必需项、可选项未启用、缺席产品的声明缺失或歧义、Owner 或 Kind 不符、Hard + Local 指向可选项和 Runtime 越界访问 Editor 或 Tool。合法 Soft + External 有声明时不伪造本地产品。
- [x] 写 `AssetDomains.PerSite`，同一目标有合法与非法两个位置，交换顺序后非法位置仍单独报错。运行 H，确认现有身份查找无法识别越权。
- [x] 实现逐位置解析。先检查原 Owner 与显式授权，再叠加 DLC 限制。可选依赖不自动激活，Hard + External 要求声明必需前提。把声明来源与摘要纳入分析输入，禁止以 CMake 链接代替授权。
- [x] 运行 H。提交 `feat: 校验资产域权限与外部产品声明`。

### 任务 6　四种图、循环诊断和影响范围

**文件**　新增 `A/Private/AssetGraphs.h`、`A/Private/AssetGraphs.cpp`、`T/AssetGraphTests.cpp`，扩展 `A/Public/AssetRegistry.h`、`A/Private/AssetRegistry.cpp`。

**接口**　`BuildGraphs(const AnalyzedProject&) → GraphSet` 消费任务 3 至 5 的源记录、合成结果、声明与已校验位置。快照提供 `Dependencies(node, relation)`、`Referencers(node, relation)`、`Impact(node, relation)`，分别返回直接边、直接反向边和带路径的传递影响。节点区分文件、源、项目策略、产品与构建任务。图内保留位置和边的种类。

- [x] 写 `AssetGraphs.CycleMatrix`，按[四种图](../../../wiki/runtime/assets.md#四种图)分别注入纯 Hard 环、Hard 自引用、构建环、加载等待环及强持有环。断言指出图名、闭合路径和位置。Soft 自引用、含 Soft 的引用环和弱观察允许，Prefab 递归单独拒绝。同源 1 → 3 有效，补 3 → 1 的 Hard 边须报两个 ProductId。
- [x] 写 `AssetGraphs.EffectiveEdges`，同一目标同时有 Hard 与 Soft 时保留两处引用和一条实际等待，移除 Hard 后等待和强持有消失。EditorOnly 仅在作者索引可见。跨域合并才出现的环也必须检出。
- [x] 写 `AssetGraphs.OriginReferences`，从 tile 反查放置 1020 的覆盖，从 brick 反查 panel 的默认值。核对覆盖后的有效边，wall-data.bin 仅影响实际读取它的网格。初始映射可反查项目策略。删除再恢复引用目标，引用者字节不变，缺失链先出现再消失。
- [x] 运行 H，确认只按源身份或目标去重会丢位置。
- [x] 分别构图并稳定排序。Reference 保留作者意图，Build 只跟踪实际输入和任务前置，Load 与 Ownership 使用合成后生效的等待和保活关系。按图检查环，传递查询用访问集合终止。分开报告全局冲突及未选资产的局部错误，供后续 Cook 按闭包决策。
- [x] 运行 H。提交 `feat: 构建资产四种依赖图并定位非法环`。

### 任务 7　可重建的本地分析缓存

**文件**　新增 `A/Private/AssetDatabase.h`、`A/Private/AssetDatabase.cpp`、`T/AssetDatabaseTests.cpp`，修改 Registry 实现与请求类型。按[增量分析](../specs/2026-12-25-asset-system-design.md#从扫描到增量更新)和[索引验收](../specs/2026-12-25-asset-system-design.md#索引与数据库验收)执行。

**接口**　ScanRequest 接受可选的宿主缓存目录与禁用、只读、构建工具写入三种访问模式。Registry 内部的 `ReadAnalysis(context) → CacheRead` 返回候选记录和未命中原因，`StoreAnalysis(snapshot, context) → CacheWrite` 返回写入、跳过或失败诊断。调用者只通过 Refresh 观察结果。首版试用 BuildRoot 下隔离的 `AssetDatabase/index.cbor`，仅存可重建的源分析值。

- [x] 写 `AssetDatabase.ColdWarmParity`，比较禁用缓存、首次写入、新进程热读、删除缓存重扫的规范结果。排除进程修订号、耗时和命中统计。单独断言热读命中数等于全部可复用源数且大于零，未变化不重写，只读模式不能创建目录。新增 `T/AssetDatabaseWorker.cpp` 构建测试辅助程序 `PanguAssetDatabaseWorker`，让测试目标依赖它。父用例传入本用例专属目录和读写模式，子进程只经 Registry 刷新并返回规范结果及统计。
- [x] 写 `AssetDatabase.Invalidation`，分别等长改写 PNG 并恢复时间戳、单改 .meta、移动 glTF 且 URI 不变、修改 Schema、变更外部声明或解析器版本、改变目标 Kind、移除再恢复目标。每轮以无缓存结果为对照，检查命中集合与新位置。
- [x] 写 `AssetDatabase.Recovery`，注入截断、超限长度、摘要错误、重复键、越根路径、项目或配置错配。断言回退重扫并记录原因。并发写者之一收到忙且可重试，替换中断保留旧文件，读者得到完整版本或重扫。
- [x] 运行 H，确认热读无命中或错误复用会触发断言。
- [x] 先完整枚举、核对物理边界与内容摘要。按源、伴随文件、解析器、位置相关输入和配置复用直接记录。重新解析相对 URI、复核辅助输入及引用目标，按旧图和新图的引用者并集复查。记录不完整时扩大重扫，删除项不能从缓存复活。
- [x] 使用现有 NlohmannJson，解码前限制封套长度和集合规模，校验版本、上下文、摘要及记录关系。写者持有进程退出即释放的目录锁，同目录临时文件校验后原子替换。阶段 1 只在隔离测试中写分析快照，生产发布状态须等后续成功发布才更新。编辑器只读，缓存失败不改变有效身份。
- [x] 运行 H 和 R。提交 `feat: 缓存可重建的资产分析并验证增量一致性`。

### 任务 8　双宿主一致性、性能基线与归档

**文件**　修改 `BuildTools/PanguBuildTool/CMakeLists.txt`、`E/CMakeLists.txt`、`Tests/SceneGraph/CMakeLists.txt` 和 `Tests/CMakeLists.txt`。新增 `BuildTools/PanguBuildTool/Private/AssetInspection.h`、同目录 `AssetInspection.cpp`、`E/AssetRegistryView.h`、`E/AssetRegistryView.cpp`、`T/AssetInspectionTests.cpp`、`Tests/SceneGraph/AssetRegistryParityTests.cpp` 和 `Tests/Support/AssetRegistryFixture.h`。

**接口**　构建侧 `InspectAssets(const ScanRequest&) → RefreshResult` 与编辑器侧 `AssetRegistryView::Refresh(const ScanRequest&) → RefreshResult` 使用同一 Registry。构建侧由宿主传入目录，编辑器强制只读。新入口供工具内部与正式测试调用。旧 ProjectManifest、EditorAssetIndex 和 Cook 默认入口保持原行为。

- [x] 把任务 3 的共享夹具提取到 Tests/Support。以 OriginGame 的场景、panel、wall、brick、tile 和输入映射为依据，在用例目录生成同构新版数据。共享固定预期表，独立列出文件、身份、产品、边与错误位置，禁止从待测实现生成期望。
- [x] 写 `AssetInspection.DiskView` 和 `AssetRegistryParity.DiskView`，两个宿主分别对照同一预期表，验证全量、移动、删除、错误覆盖及恢复。宿主用例在自己的目录内按任务 7 的方法验证跨进程热读。编辑器用例从无缓存开始，检查运行前后目录和源文件不变。两组用例可独立运行，不共享上一次执行的产物。
- [x] 注册 H、E 中的新增用例，运行 H 和 E，确认缺少宿主适配或给出不同诊断时失败。
- [x] 在两个构建图分别引入开发库并私有链接。工具适配源码供 PanguBuildTool 和测试复用，桌面适配编入 PanguSceneEditorCore。公开头不泄漏第三方依赖。实际调用适配器验证链接，保留旧格式回归。
- [x] 在 H 增加 `AssetInspection.ScanCosts`，对 OriginGame 同构夹具及扩充到 1000 对纹理和伴随文件的夹具，分别记录冷扫描、无变化和单文件修改的枚举数、摘要字节、解析命中、解析与建图耗时、数据库读写耗时、大小和峰值内存。性能只作基线，重编码留待阶段 2 实测。
- [x] Windows 运行 H、E、R。Ubuntu、macOS 通过仓库规定的 SSH 和共享源码路径，分别换用 `linux-tests`、`macos-tests` 配置及 `linux-full`、`macos-full` 构建和对应 CTest 筛选。记录宿主、配置、测试数量与未验项。工具和编辑器的结果按规范键比较，排除宿主路径。
- [x] 检查 Windows Modular 与 Monolithic 游戏、Modular Editor、无窗口目标及移动目标的实际链接命令和部署清单。开发库只出现在宿主工具或桌面编辑器侧。区分实际构建、包检查与真机证据，缺少的证据列为待验。
- [x] 对照 [Tests 维护规范](../../../Tests/README.md)更新测试说明、`Source/Developer/README.md`、`A/README.md`、`wiki/runtime/assets.md` 和本计划。记录实现边界、关键提交、回归、性能数字和遗留问题。提交 `feat: 验证构建工具与编辑器资产索引一致性`。
- [x] 完成分支评审，并按下表核对交付。验收通过、结论已归档且无任务依赖后清理本计划临时目录，保留正式测试。未通过时保留现场。

## 阶段交付判据

| 检查项 | 必须提交的证据 |
| --- | --- |
| 索引可重建 | 两个宿主的规范结果一致，热读复用解析，损坏缓存能回退，作者源未变 |
| 依赖可解释 | 四种图各自的正反例、跨域越权路径、覆盖位置及缺失目标恢复记录 |
| 构建边界 | 宿主与编辑器独立接线，旧路径回归、平台链接检查与未覆盖范围 |
| 阶段 2 输入 | 经验证的产品声明、有效依赖、实际源输入和诊断。DDC 命中、零重转和交付集合另行验收 |

## 阶段 1 实施与验收记录

阶段任务交付提交为 4cf22164（身份和独立测试图）、739769c1（文件与挂载）、b2b04a67（源与声明）、55eeaad6（快照）、506bd02a（资产域）、d10ec015（依赖图）、fd69356b（分析缓存）和 e0632fea（双宿主适配与一致性）。3008d129 修复 macOS 测试子进程的环境传递，7a9610aa 为非 Windows 桌面触点流测试补齐测试源码，296e73e1 修复 APFS 独占暂存文件兼容性。4ebecc81 统一资产库 C++23 方言，e88187be 让资产库继承外层编辑器的构建所有权和上下文。

工具内部 InspectAssets 和桌面 AssetRegistryView 以同一 ScanRequest 调用 AssetRegistry。两侧核对资产域，编辑器强制只读。两个构建图分别编译开发库。工具跟踪正式配置输入及 ToolMirror，桌面 Modular 复用纯领域编解码源码，Monolithic 测试图直接重用 Runtime 静态库实现。现有 ProjectManifest、EditorAssetIndex 和默认 Cook 保留兼容路径。正式 OriginGame 源数据继续使用既有资产格式。

双宿主测试分别在自身用例目录生成 OriginGame 同构的新版输入。固定预期覆盖规范键、身份、产品声明、文件关系、放置及材料覆盖、glTF 辅助输入、初始映射、删除与恢复。构建侧子进程比较禁用缓存、冷写和热读，编辑器核对每轮源文件和目录树。两宿主入口缺失均触发编译失败，诊断文本偏离固定预期触发运行失败。

### 性能基线

使用 296e73e1 的 Release 宿主工具图按每次刷新采样。Origin 是同构场景小夹具，Texture1000 将纹理及伴随文件扩充到 1,000 对。摘要字节统计形成文件记录的枚举输入，分析耗时包含按需输入和重读验证。数据库读写分别计 ReadAnalysis 与 StoreAnalysis，峰值为记录输出前的进程常驻内存。采样用于后续对照，重编码留到阶段 2。

| 宿主 | 夹具 | 刷新 | 枚举文件 | 摘要字节 | 命中 | 枚举 ms | 分析 ms | 建图 ms | DB 读 ms | DB 写 ms | DB 字节 | 峰值 MiB |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | Origin | 冷扫描 | 11 | 2032 | 0 | 1.196 | 2.478 | 0.264 | 0.013 | 2.464 | 2760 | 5.90 |
| Windows | Origin | 无变化 | 11 | 2032 | 8 | 1.169 | 2.375 | 0.225 | 0.691 | 1.144 | 2760 | 5.69 |
| Windows | Origin | 单文件修改 | 11 | 2032 | 7 | 1.163 | 2.321 | 0.172 | 0.415 | 2.769 | 2760 | 5.91 |
| Windows | Texture1000 | 冷扫描 | 2007 | 105824 | 0 | 122.239 | 633.026 | 9.372 | 0.025 | 28.070 | 249270 | 23.23 |
| Windows | Texture1000 | 无变化 | 2007 | 105824 | 1006 | 95.985 | 209.846 | 8.373 | 17.666 | 4.597 | 249270 | 20.57 |
| Windows | Texture1000 | 单文件修改 | 2007 | 105824 | 1005 | 57.088 | 234.297 | 10.803 | 17.894 | 35.355 | 249270 | 24.96 |
| Ubuntu | Origin | 冷扫描 | 11 | 2032 | 0 | 0.438 | 1.157 | 0.146 | 0.008 | 0.690 | 2760 | 4.75 |
| Ubuntu | Origin | 无变化 | 11 | 2032 | 8 | 0.399 | 0.892 | 0.163 | 0.322 | 0.231 | 2760 | 4.87 |
| Ubuntu | Origin | 单文件修改 | 11 | 2032 | 7 | 0.407 | 2.903 | 0.245 | 0.319 | 1.458 | 2760 | 4.87 |
| Ubuntu | Texture1000 | 冷扫描 | 2007 | 105824 | 0 | 30.590 | 98.653 | 9.894 | 0.017 | 28.948 | 249270 | 18.54 |
| Ubuntu | Texture1000 | 无变化 | 2007 | 105824 | 1006 | 28.430 | 92.397 | 9.517 | 22.485 | 5.083 | 249270 | 16.92 |
| Ubuntu | Texture1000 | 单文件修改 | 2007 | 105824 | 1005 | 28.465 | 92.484 | 10.224 | 23.161 | 29.092 | 249270 | 20.77 |
| macOS | Origin | 冷扫描 | 11 | 2032 | 0 | 1.090 | 2.581 | 0.253 | 0.016 | 6.265 | 2760 | 1.61 |
| macOS | Origin | 无变化 | 11 | 2032 | 8 | 2.277 | 2.100 | 0.342 | 0.699 | 0.404 | 2760 | 1.52 |
| macOS | Origin | 单文件修改 | 11 | 2032 | 7 | 1.124 | 2.369 | 0.291 | 0.515 | 2.704 | 2760 | 1.71 |
| macOS | Texture1000 | 冷扫描 | 2007 | 105824 | 0 | 78.238 | 569.058 | 22.408 | 0.036 | 87.190 | 249270 | 18.60 |
| macOS | Texture1000 | 无变化 | 2007 | 105824 | 1006 | 116.142 | 570.380 | 14.593 | 29.059 | 5.050 | 249270 | 16.11 |
| macOS | Texture1000 | 单文件修改 | 2007 | 105824 | 1005 | 93.352 | 414.323 | 12.445 | 25.435 | 33.932 | 249270 | 20.04 |

### 三桌面验收

Windows、Ubuntu 和 macOS 均使用仓库规定的 Release 测试图、源码路径及宿主构建目录。H 根组的数量与内层 GoogleTest 数量分列。E 是桌面编辑器固定预期用例。R 覆盖 SceneCook、AssetBatch、Input.Deployment 和各平台旧 AssetIndex 用例。

| 宿主 | 正式构建 | H 根组 / 内层 | E | R |
| --- | --- | --- | --- | --- |
| Windows Clang 23.1.5 | windows-tests / windows-full | 1/1、42/42 | 1/1 | 8/8 |
| Ubuntu Clang 23.1.0 | linux-tests / linux-full，触点流测试目标修复后通过 | 1/1、45/45 | 1/1 | 9/9 |
| macOS Clang 23.1.2 | macos-tests / macos-full，独占缓存创建修复后通过 | 1/1、42/42 | 1/1 | 正式 CTest 9/9 |

三宿主 H、E 均通过 e88187be。Windows、Ubuntu 严格 R 基于 7a9610aa，其中 Windows Input.Deployment 也通过了 296e73e1 的 Full 复验。macOS 首次 R 的 Input.Deployment 将 Windows checkout 的 TheForge CRLF 判定为工作区改动，因版本锁被拒绝。重跑进程采用 Windows checkout 的 Git 换行规则，保留严格版本锁与所有子模块检查。正式 CTest 在原 1800 秒时限下通过 8/9，在 e88187be 使用同一注册命令、环境和工作目录执行 Input.Deployment 等价复验，严格锁下实际用时 1854.26 秒。

复评提交 93634e58 在两宿主共用的夹具里逐轮比较 Reference、Build、Load、Ownership 四图的精确正反向边集合及有效引用。预期手写，包含端点、策略、解析结果、规范位置和字段键，并核对搬移及删除后的旧节点。实际编辑器的缺边和多边负对照均触发失败。三宿主 H、E 重建通过。macOS 暂存写入表达 C 文件流所有权，显式传递并检查关闭返回值，两条新增的 clang-tidy 所有权告警已消除。

依据 SMB 上实测用时，macOS Input.Deployment 的 CTest 时限为 2700 秒。Windows 和 Ubuntu 保留 1800 秒。93634e58 的 macOS 正式 R 通过 9/9，其中 Input.Deployment 实测 1831.33 秒，整组用时 1843.81 秒。测试脚本与严格锁校验保持原契约。

296e73e1 的 Windows Full 通过 704/707。OriginGameDoor 发现消费图的 C++ 方言不一致，随后发现开发库所有权与 Core 外层错位。修复后 e88187be 的 OriginGameDoor 根组 1/1、内层 8/8。Renderer.SceneAssetDeployment 的标准输出未捕获及 LogInitializationFailures 的子进程超时，在 4ebecc81 分别单独复验 1/1。保留各次原始结果。

Windows ProjectContracts Incremental 和 Renderer.Headless 各通过一次。三桌面 H 的缓存失效及恢复用例覆盖中断和竞争。厂商标准库在 clang-tidy 中仍有既有 Windows 文件属性位掩码及 Apple SDK 已包含声明的诊断。Windows 源码格式与 Git 空白检查通过。

### 链接、部署与后续工作

| 目标 | 本轮证据 |
| --- | --- |
| Windows 宿主工具及 Modular Editor | 正式 Release 构建完成。两条最终链接命令包含静态 PanguAssetTools。OriginGame Editor 项目生成运行清单及 Development 资源 staging。 |
| Windows Modular 与 Monolithic Game | 两个正式 Release 生产图与 OriginGameDeployGame 均通过。分别检查 48 项和 37 项部署成员。游戏宿主及业务目标的链接闭包均未引入 Developer，部署没有开发库或分析索引。 |
| Windows 无窗口目标 | Renderer.Headless 通过。实际 CheckContext 链接闭包无 Developer，部署有 5 项，含应用、EngineHost、Foundation、Log 和 Module。 |
| Android ARM64 | OriginGame Modular 和 Monolithic Debug APK 均重建。实际 PanguPackagedGame 最终链接无 Developer，目标 ELF 为 AArch64。分别核对 56 项和 45 项 APK 成员，无开发库或分析索引。未安装到设备。 |
| iOS ARM64 | 正式 Monolithic Producer 构建及 OriginGame 最终链接成功。Mach-O 为设备 arm64，platform 2，最低 iOS 18.0，SDK 18.2。检查最终命令和 9 项应用包成员，均无 Developer。 |

当前 iOS SDK 可编译和链接，宿主缺少 Metal 字节码编译器。iOS Modular 包、签名、移动真机运行和 OriginGame 手工桌面交互待对应专项验收。阶段 2 接收已验证的产品声明、依赖、源输入与诊断，继续验收通用缓存、资产构建、闭包选择和发布事务。阶段 4 至 6 分别处理运行时管理、渲染设备替换及编辑器未保存视图与项目迁移。

### 分支评审

八项任务均经独立评审。整分支复评覆盖 `39b503e8..330651f3`，核对跨任务接口、资产域授权、合成与反查、缓存失效、双宿主一致性和部署边界，未发现遗留阻断项。三桌面在 `330651f3` 复验 H 和 E，Windows、Ubuntu、macOS 内层 H 分别通过 42、45、42 项，E 各通过 1 项。Windows Full 以首轮结果和三项分别复验为准，未在最终提交重跑整套。MSVC STL 的两条位掩码诊断保留记录，未全局关闭检查。
