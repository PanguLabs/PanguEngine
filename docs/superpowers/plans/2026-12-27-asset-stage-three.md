# 资产系统阶段 3　Catalog、部署批次与平台暂存 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让显式启用新模式的 Game 从一次已验证的内建 Cook 生成可独立启动的桌面部署、Android APK 和 iOS App 资源，构建失败仍保留上一份可用交付。

**Architecture:** PanguBuildTool 在同一个 CookSession 内接收阶段 2 候选，按 Owner 写 Catalog，提交不可变的工具侧批次描述。平台消费者凭本次成功回执复核物理清单，桌面最后切换 current.json，只读包固化同一组目录绑定。ProjectHost 共用有界的目录读取与输入适配逻辑，后续 Asset Manager 可接收已经验证的块定位表。

**Tech Stack:** C++23、Clang、CMake 4.0+、Ninja、NlohmannJson、TomlPlusPlus、GoogleTest、CTest、Gradle Kotlin DSL、Apple Bundle。

**Spec:** [资产设计与分期](../specs/2026-12-25-asset-system-design.md#专项依赖与验收范围) · [Catalog v1](../specs/2026-12-25-asset-system-design.md#catalog-v1) · [发布顺序](../specs/2026-12-25-asset-system-design.md#本地数据库和发布顺序) · [Shipping 的 Stage 部分](../specs/2026-12-26-shipping-design.md#构建交接与可写部署) · [块定位](../specs/2026-12-26-io-system-design.md#io-dispatcher-与块定位) · [阶段 2 交接](2026-12-27-asset-stage-two.md#下一阶段交接)

## Global Constraints

- 基线为本地 `main@7ff0d5f8`，各平台的实施与验收状态见文末。[资产](../../../wiki/runtime/assets.md)、[发行](../../../wiki/foundation/shipping.md) 和 [IO](../../../wiki/runtime/io-system.md) 规范优先。以下新接口、文件字段、限制值和开关为实施选择，专项保持 Partially Frozen。
- 本阶段只接入 Stage。普通开发构建不要求 ShippingId。Release、LinkMode 和原件准入策略各自独立。正式发行归档、签名与符号、DLC 挂卸 T04/T05、差量和容器各按专项推进。T08 在这里验证清单与包内容。
- 默认保留 OriginGame、Modular Editor、旧 Cook 和旧清单。新 Game 显式启用，缺少或损坏新入口直接报错。阶段 4 接共享加载和调度，阶段 5 验收 OriginGame 副本、Renderer 与设备恢复，阶段 6 迁移并退役旧入口，阶段 7 验收扩展工具和 DLC。
- 保留 RTTI、禁用异常。遵循 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[工具链](../../../wiki/foundation/toolchain.md)、[构建规范](../../../wiki/foundation/build-system.md) 和 [CMake 命名](../../../wiki/foundation/cmake-naming.md)。修改的 CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)` 并校验目标 Clang。CMake 负责接线，C++ 负责交付判定。无新 `Pangu::` 别名，产物名不含平台名。
- 宿主构建工具独立。Game、Server、移动目标不链接 AssetTools、DDC 或 PanguBuiltinCook。平台包不含数据库、输入证据、工具侧描述、作者源或机器路径。保持 Forge 独立文件与 Shader、GPUCfg、PathStatement 的原生部署。
- 按 [Tests 规范](../../../Tests/README.md) 保留正式回归，写入各用例专属目录。Windows、Android 分别用 `Build/Windows`、`Build/Android`，Linux、macOS、iOS 分别用 `$HOME/PanguEngineBuild/Linux`、`$HOME/PanguEngineBuild/macOS`、`$HOME/PanguEngineBuild/iOS`。临时日志归 `.superpowers/sdd/2026-12-27-asset-stage-three/`，正式测试不依赖该目录。

## Review Focus

1. 生产失败后旧描述、同名旧 APK 或 Gradle 增量缓存仍在，本轮消费必须失败且不得冒认旧成果。任务 6、10。
2. 内容字节相同但输入变了，提交入口后进程退出，读者仍能辨别两版及各自物理来源。任务 5、7。
3. 入口合法但中间目录被换成链接、同卷别名或规范等价拼写，读写都必须停在根内。任务 2、4、7。
4. 输入跨域且有未激活项，错配、缺项或损坏必须在启动时暴露，保留初始顺序和负优先级。任务 3、8。
5. 大小写改名、空集合和无斜杠的根级成员经过真实打包，路径只拼一次，旧文件消失，用户文件保留。任务 6、9–11。

---

## 文件边界与执行约定

| 下文前缀 | 仓库相对目录 | 责任 |
| --- | --- | --- |
| A | `Source/Developer/AssetTools` | 规划、写锁、可重建发布状态 |
| B | `BuildTools/PanguBuildTool/Private` | Cook 交接、Catalog 写出、暂存、提交和 CLI |
| H | `Source/Runtime/ProjectHost` | 部署格式、固定来源、启动适配。纯格式源码也编入独立工具图 |
| I | `Source/Runtime/Input` | 输入索引与 Recipe 全体验证 |
| T | `Tests/BuildTools/PanguBuildTool` | 宿主协议、故障、命令与批次测试 |
| P | `Tests/BuildSystem/ProjectIntegration` | 桌面、APK、App 生产图验收 |

`{h,cpp}` 表示两个同名文件。新增源均在本任务接入所属目标。B 的构建文件为 `BuildTools/PanguBuildTool/CMakeLists.txt`，T 为 `T/CMakeLists.txt`。B 用 `pg::build`，A 用 `pg::asset_tools`，H 的纯格式用 `pg::deployment`，启动适配用 `pg::project`。签名省略命名空间与 `[[nodiscard]]`，`Path` 为 `std::filesystem::path`，`Bytes` 为 `std::vector<std::byte>`。B 使用 `ddc::Result<T>`，A 使用 `asset_tools::Result<T>`，H 的 `Checked<T>` 为 `std::expected<T, DeploymentError>`，错误含枚举原因、字段位置和成员，跨模块时转现有 Result。测试块以注释标明 GoogleTest 名，变量由该步的夹具和实测结果提供。

**验证命令**　从仓库根执行。接线变化先配置。每次红、绿都先构建，再按下列代号运行指定命令。S 是任务 1 新增组，C、B0、F、R 是既有回归。新符号缺失导致的编译失败可作为红。筛选为空、系统依赖缺失或旧二进制都不算红。绿要求退出 0 并核对内层同名用例实际执行。

```powershell
cmake --preset windows-tests
cmake --build --preset windows-full
# S
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]AssetStage$' --no-tests=error --output-on-failure
# C
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.](BuiltinCook|AssetTools|DerivedDataCache)$' --no-tests=error --output-on-failure
# B0
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]AssetBatch$' --no-tests=error --output-on-failure
# F
ctest --preset windows-full -R '^BuildTools[.]PanguBuiltinForge[.]Cook$' --no-tests=error --output-on-failure
# R
ctest --preset windows-full -R '^(BuildTools[.]PanguBuildTool[.]SceneCook|Input[.]Deployment|Renderer[.]ConvertAssets|Input[.]IndependentProject)$|InputParity[.]|MobileInput[.]' --no-tests=error --output-on-failure
```

每项绿后对本次自有源码执行 `clang-format --dry-run --Werror` 和 `clang-tidy -p` 加所属实际编译数据库目录与文件，Objective-C++ 按规范单独检查。按本项 Files 逐路径 `git add --`，执行 `git diff --cached --check`，确认无其他改动混入，再执行本项提交。同步勾选完成步骤。下文执行顺序保证每个接口先有生产者。

### Task 1　把同轮产品契约交给 Stage

**Files**　新增 `T/StageFixture.h`、`T/StageCookTests.cpp`。修改 `B/BuiltinCook.{h,cpp}`、`B/BuiltinBuilder.{h,cpp}`、`B/CookCandidate.cpp`、`T/CMakeLists.txt`、`Tests/CMakeLists.txt`。

**Interfaces**　消费 `CookBuiltin(const BuiltinCookRequest&, const CandidateSink&) -> ddc::Result<CookReport>`、`CookSession::Revalidate(const CookPlan&, std::span<const FileRecord>) const -> Result<void>`。新增 `CookForStage(const BuiltinCookRequest&, const StageSink&) -> ddc::Result<CookReport>`。StageSink 为 `std::function<ddc::Result<void>(const StageView&)>`。StageView 同步借用可写的 CookSession 引用 Session、只读的 Plan、Candidate、Products（`std::span<const BoundProduct>`）和 PolicyInputs，返回即失效。

- [x] **1.1** 复用 `T/BuiltinCookFixture.h` 的 CookWorkspace 生成空场景和映射。登记 `PanguAssetStageTests`，沿用 PanguBuiltinCookTests 链接及工具路径配置，内层 integration / build / precommit / subprocess，根组 AssetStage 筛选 `^PanguAssetStageTests[.]`。用接收方记录快照、编码和拒收后的候选路径。

```cpp
// StageCook.SameSnapshot
EXPECT_EQ(product.Snapshot, view.Plan.Snapshot);
EXPECT_EQ(product.Format, "scene-recipe");
EXPECT_EQ(product.Version, 1U);
EXPECT_TRUE(view.Candidate.Verify());
// StageCook.RejectAndRetry
EXPECT_FALSE(rejected);
EXPECT_FALSE(fs::exists(rejectedDirectory));
EXPECT_EQ(retryAccepts, 1U);
```

- [x] **1.2** 运行 S，确认缺少 CookForStage 或编码字段。
- [x] **1.3** 在 BindProducts 中从 BuildOutput 传递 Format 和 Version，沿用已绑定的 Id、Owner、Kind、References、Member、Purpose、Length、Hash。BuiltinCook.cpp 共用现有编排，将旧回调适配到新视图。在候选复核后进入回调，确保 DDC 租约和键锁已释放，数据库与解析别名后的实际部署根锁仍由原会话持有。
- [x] **1.4** 将 Stage 的候选和 InputManifests 放到隔离的宿主 BuildRoot 工作目录。给 BuiltinCookRequest 增加可选 `Path ScratchRoot`，为空时沿用旧行为。分开传递锁定的 Destination 和实际写临时文件的根，包含 Forge 验证路径。纳入原有写根冲突检查，禁止暂存到安装树、作者根、DDC 或数据库。Stage 强制 RetainCandidate 为假。
- [x] **1.5** 运行 S、C，确认原命令仍能保留候选，Stage 拒收可重试且部署根没有工具文件。
- [x] **1.6** 提交 `git commit -m "feat: 为资产暂存交接同轮规划与编码契约"`。

### Task 2　按域写出并严格读取 Catalog v1

**Files**　新增 `H/Deployment/Catalog.{h,cpp}`、`H/Deployment/MemberPath.{h,cpp}`、`B/CatalogWriter.{h,cpp}`、`T/CatalogCodecTests.cpp`。修改 B、T 构建文件。

**Interfaces**　消费 StageView。H 定义 `Identity{std::string ProjectId, Target}`、`ProductKey`（std::string Asset、std::uint32_t SubId）、`Catalog`（Identity、Owner、Products、Members）和 `DeploymentError`。B 提供 `MakeCatalogs(const StageView&, const Identity&, std::span<const std::string> exportedTags) -> ddc::Result<std::vector<Catalog>>`、`EncodeCatalog(const Catalog&) -> ddc::Result<Bytes>`。H 提供 `DecodeCatalog(std::span<const std::byte>, const Identity&) -> Checked<Catalog>`、`MemberKey(std::string_view) -> Checked<std::string>`。

- [x] **2.1** 以规格中 `a7820e5409314f2b92de6f077a2e18c3`、`windows-x64-release`、Project、末尾 7000 的产品和六字节调色板构造独立格式金样。手写紧凑 JSON 期望，不调用生产编码器生成期望。另用真实 Cook 反转挂载顺序，交换 SubId 10、2，过滤未导出标签。

```cpp
// CatalogCodec.GoldenAndOrder
EXPECT_EQ(encoded, golden);
EXPECT_EQ(member.Size, 6U);
EXPECT_EQ(member.Sha256, "0757241fa846855871c4ec6994954cbe0e0e7a8fd7bb3f7487462f6ce4215780");
EXPECT_EQ(firstBytes, reversedBytes);
EXPECT_EQ(sorted.front().Id.SubId, 2U);
// CatalogCodec.RejectBeforeAllocation
EXPECT_FALSE(decodedDuplicateField);
EXPECT_FALSE(decodedSubId4294967296);
EXPECT_EQ(largeMember.Size, 9007199254740993ULL);
EXPECT_FALSE(decodedOversize);
// CatalogCodec.PortableNames
EXPECT_EQ(composedKey, decomposedKey);
EXPECT_FALSE(reservedCatalogAlias);
```

- [x] **2.2** 运行 S，确认缺少写出与解码接口。
- [x] **2.3** 将 H/Deployment 下的纯格式和读取实现直接编入 PanguBuiltinCook，B 中的写出、策略和部署代码也加入该库，命令分派保留在 PanguBuildTool。每项新增宿主测试源加入 PanguAssetStageTests，任务 12 的 Forge 专项除外。在 CatalogWriter.cpp 按 Owner 分组，用 Plan 的来源键和标签、BoundProduct 的有效边与编码、Candidate 的真实成员交叉核对。仅主产品写 key。按 AssetId、数值 SubId 排序，依赖按稳定来源位置排序，保留同目标不同字段，显式导出标签取交集去重排序。成员按规范名 UTF-8 字节排序。原样文件只进物理清单，input-index 归 Project 包级描述。空集合保留 Project 空目录。
- [x] **2.4** 按规格示例逐层固定字段顺序，产品的可选 tags 紧接 dependencies。使用 ordered_json，UTF-8 无 BOM、无额外空白、十进制整数、小写十六进制。Owner 取 Engine、Project、EnginePlugin/<id>、ProjectPlugin/<id>。依赖字段固定为 asset、subId、kind、load、location、scope 和可选 provider，省略空 tags。目录排除自身、时间、发布标识、输入路径和作者字段。沿用实际 scene-recipe、material-recipe、input-recipe、geometry-tf、dds、ktx。
- [x] **2.5** 在 Catalog.cpp 先限字节再用无异常 SAX 验证重复字段、UTF-8、嵌套、整型范围与集合，禁止根据未验证数量分配。计划上限为单目录 64 MiB、各表 262144 条、总依赖 1048576 条、单字符串 4096 字节、深度 16。各测上限及上限加一。拒绝错误项目、目标、版本、无效 ID、浮点长度及 uint64 溢出。将上限校验复用于入口和部署描述，读写双方共用限值。
- [x] **2.6** 在 MemberPath.cpp 逐段复用 PortableAssetPath 的拼写限制，禁止绝对路径、反斜杠、空段、点段、越根、设备名、保留文件及前缀文件冲突。碰撞键按 Unicode 规范等价和不区分大小写生成，原名保留。用组合与分解的 é、大小写、中文和无斜杠文件测冲突与合法往返。目标卷另做真实路径检查。
- [x] **2.7** 运行 S，确认金样逐字节一致，非法数据在读取载荷前拒绝。
- [x] **2.8** 提交 `git commit -m "feat: 生成并有界校验分域资产目录"`。

### Task 3　整组校验产品、Provider 和跨域输入

**Files**　新增 `H/Deployment/CatalogSet.{h,cpp}`、`B/CatalogPolicy.{h,cpp}`、`T/CatalogSetTests.cpp`。修改 B、T 构建文件。

**Interfaces**　消费任务 2 的 Catalog。H 提供 `IndexCatalogs(std::span<const Catalog>, const InstallMap&) -> Checked<CatalogIndex>`。InstallMap 持有 Owner 与 Provider 绑定、显式直接依赖和外部产品声明。CatalogIndex 拥有产品、虚拟键和块到目录序号及成员记录的映射。B 提供 `BuildInstallMap(const StageView&, const asset_tools::AssetDomainInputs&) -> ddc::Result<InstallMap>` 和 `CheckStageInputs(const StageView&, const CatalogIndex&) -> ddc::Result<StartupInputs>`，StartupInputs 持有已选 MappingId 和有序 MappingActivation。

- [x] **3.1** 用 Engine、Project、两个 Plugin 的独立目录测试跨域边。构造本域合法但合并后冲突的产品、重复键、无主成员、错 Kind、缺 Local、Hard 环、Soft 自环和混合环。为同一纹理保留不同字段的 Hard、Soft 两条边。用两个域的映射和 Project 输入索引验证定位。

```cpp
// CatalogSet.MergedGraph
EXPECT_FALSE(duplicateProvider);
EXPECT_FALSE(hardCycle);
EXPECT_TRUE(softCycle);
EXPECT_TRUE(mixedCycle);
EXPECT_EQ(textureReferenceCount, 2U);
EXPECT_EQ(textureMainCount, 1U);
// CatalogSet.External
EXPECT_TRUE(declaredSoftExternal);
EXPECT_FALSE(undeclaredExternal);
EXPECT_FALSE(optionalHardExternal);
EXPECT_FALSE(enginePluginToProject);
// CatalogSet.CrossRootInputs
EXPECT_EQ(initialIds, expectedOrder);
EXPECT_EQ(priorities, (std::vector<std::int32_t>{4, -2}));
EXPECT_FALSE(damagedInactive);
EXPECT_TRUE(empty.Mappings.empty());
```

- [x] **3.2** 运行 S，确认单目录解码不能识别跨目录冲突。
- [x] **3.3** 在 CatalogPolicy.cpp 从同轮 Owner 规则、PlannedReference 和可信外部声明生成安装映射。按[资产域矩阵](../../../wiki/runtime/assets.md#资产域与引用权限)与原 Owner 交集验证，不传递直接权限。保留可选外部目标的 ProductId、Kind、Owner、Plugin 和是否必需，声明来源摘要留工具侧。声明不创建产品。Hard + External 要求声明必需前提，独立启动前还须有实际合法提供方。
- [x] **3.4** 在 CatalogSet.cpp 建整组唯一索引，拒绝混版、未授权补充、不同 Provider 覆盖、跨域错型及重复归属。首版基础包每产品一个有效来源，不实现 DLC 接管。重查 Runtime Local 的 Hard 和 Soft 闭包，分别检查 Hard、等待、强持有环，保留报错链。构建图由原规划器检查。只为每产品生成 `(ProductId, Main, 0)`，在映射集合非空时为 Project 的 `Input/index.json` 单独生成 `(Package, InputIndex, 0)`。
- [x] **3.5** 在 CheckStageInputs 固定跨根规则。保留阶段 2 索引里的 `Input/<id>.input.recipe`，由 ID 和 Kind 解析到唯一所属目录，核对 RecipeMember、索引摘要、成员摘要、解码 ID 与 Plan.InitialMappings。索引不携带父路径。按选中集合逐个检查，包括未激活映射。零映射时要求无索引、无初始项，拒绝孤立索引。
- [x] **3.6** 运行 S、C，确认错配均有来源或冲突链，空集合可交付。
- [x] **3.7** 提交 `git commit -m "feat: 校验跨域资产目录与输入索引归属"`。

### Task 4　固定部署入口和实际读取来源

**Files**　新增 `H/Deployment/Entry.{h,cpp}`、`H/Deployment/FileSource.{h,cpp}`、`Source/Runtime/Foundation/Public/ContentSha256.h`、`T/DeploymentReadTests.cpp`。修改 `Source/Developer/DerivedDataCache/Private/Sha256.cpp`、`Source/Developer/DerivedDataCache/CMakeLists.txt`、B、T 构建文件。

**Interfaces**　消费 `DecodeCatalog`、`IndexCatalogs`。H 提供 `OpenFiles(const Path&) -> Checked<Source>`、`OpenDeployment(Source, const Identity&, Layout) -> Checked<DeploymentView>`、`ReadBlock(const DeploymentView&, const BlockKey&) -> Checked<Bytes>`。Layout 为 kDesktop 或 kBundle。Source 持有根或包读取能力，`Read(std::string_view name, std::uint64_t limit) const -> Checked<Bytes>`。DeploymentView 拥有 Source、Entry 和 CatalogIndex。BlockKey 为任务 3 两类块的判别联合。

- [x] **4.1** 用可计数包读取器和临时真实目录构造两版相同 Catalog、不同根。篡改目标、项目、版本路径、大小、原始目录字节与一个等长成员。分别替换中间目录、目录文件和成员为根外链接，断言未读取外部载荷。

```cpp
// DeploymentRead.CheckOrder
EXPECT_EQ(catalogReadsForBadEntry, 0U);
EXPECT_EQ(decodedCatalogsForBadHash, 0U);
EXPECT_EQ(productReadsAtOpen, 0U);
EXPECT_FALSE(readChangedMember);
// DeploymentRead.PinnedSource
EXPECT_NE(firstRoot, secondRoot);
EXPECT_EQ(oldReadSource, firstRoot);
EXPECT_EQ(outsidePayloadReads, 0U);
EXPECT_FALSE(escapedVersion);
```

- [x] **4.2** 运行 S，确认缺少 OpenDeployment。
- [x] **4.3** 将现有 Sha256.cpp 的纯摘要实现抽入 Foundation 的独立头，提供 `pg::asset::ContentSha256(std::span<const std::byte>) -> std::array<std::byte, 32>`。DDC 保留现有 ContentHash 封装和测试，宿主与游戏共用相同实现。摘要仅用于字节一致性。
- [x] **4.4** 在 Entry.cpp 实现 `EncodeEntry(const Entry&) -> Checked<Bytes>` 和读取顺序。根级 `current.json` 上限 4 MiB，version 为 1，字段含 projectId、target、root、catalogs、install、startup。每个有序绑定含 owner、provider、version、path、size、sha256。startup 保存窗口配置、已选映射 ID 和有序初始项。桌面另含非零 uint64 revision 和 inputManifestHash。包内 root 固定为 `CompiledAssets`，不依赖工具证据。单目录路径为 `catalog.json`，多目录为 `Domains/<序号>/catalog.json`，序号按 Owner、Provider 字节序从 0 分配，成员只相对所在目录。
- [x] **4.5** 桌面只接受 `Versions/<单个规范发布段>/CompiledAssets`。在 FileSource.cpp 针对 Windows 和 POSIX 分别以打开的根和逐级句柄约束访问，拒绝重解析点、链接越界、非普通文件、拼写别名和物理重复，避免检查后按未经约束的字符串重开。入口先核身份与布局，目录先限长再核实际字节摘要，全部通过后才建索引。按需读取检查长度可表示、短读、尾随数据与 SHA-256，绝不重读 current.json 切源。
- [x] **4.6** 运行 S、C，确保旧视图继续读旧根，包读取器只需整文件读取。实际链接测试禁止把权限不足当作拒绝越界的证据。
- [x] **4.7** 提交 `git commit -m "feat: 固定部署入口与受限的资产读取来源"`。

### Task 5　物化不可变部署批次与正向清单

**Files**　新增 `B/DeploymentManifest.{h,cpp}`、`B/StageBatch.{h,cpp}`、`T/StageManifestTests.cpp`。修改 `A/Public/AssetCookPlan.h`、`A/Private/AssetCookPlan.cpp`、B、T 构建文件。

**Interfaces**　消费任务 1–4。B 定义 `StageRequest`（在 StageBatch.h 声明，任务 6 的 StageRequest.h 负责解析，持有 Cook 请求、Identity、Batch、Layout、Strategy、工作根、导出标签、窗口设置、SupportFiles），`StageReceipt`（Identity、Batch、ManifestPath、ManifestHash），`PreparedBatch`（已验证描述、Entry、固定暂存根）。提供 `PrepareBatch(const StageView&, const StageRequest&) -> ddc::Result<StageReceipt>` 和 `OpenBatch(const StageReceipt&, const Identity&, std::string_view expectedBatch) -> ddc::Result<PreparedBatch>`。

- [x] **5.1** 清空分析缓存，按 T08 放入未选模型、辅助 .bin、陌生文件、开发目录、明确准入的普通文件和同名受管原件。另测 day.palette、day.palette.meta、day.swatches 的受管排除，用直接构造的规则夹具，不引入插件进程。对候选注入额外文件、缺项、同名大小写碰撞与坏摘要。

```cpp
// StageManifest.PositiveList
EXPECT_EQ(rawNames, (std::set<std::string>{"readme.txt"}));
EXPECT_FALSE(managedAsRaw);
EXPECT_EQ(conflictLocations.size(), 2U);
EXPECT_FALSE(extraMember);
EXPECT_FALSE(missingMember);
// StageManifest.SameOutputDifferentInputs
EXPECT_EQ(first.CatalogHashes, edited.CatalogHashes);
EXPECT_NE(first.InputManifestHash, edited.InputManifestHash);
EXPECT_NE(first.Batch, edited.Batch);
EXPECT_TRUE(canReadAfterCacheRemoval);
```

- [x] **5.2** 运行 S，确认候选摘要无法直接充当真实目录摘要或完整物理准入表。
- [x] **5.3** 在 AssetCookPlan 保留 RawMembers 的规则来源及排除原因，与原规划共用同一次分类。Development 保留允许的普通文件，Shipping 只准显式原件与闭包，冲突报告双方。部署器显式合并二进制、模块、支持库、Shader、GPUCfg、PathStatement 和必要配置。逐项记录来源、Owner、类别、目标相对名、长度、摘要，区分原生打包器负责的文件。禁止以安装根扫描补项。
- [x] **5.4** 在 StageBatch.cpp 以排他新建方式分配 `<工作根>/Batches/<batch>/Payload`。从 Candidate 按域复制产品、索引，原件映射到 Assets，写入实际 Catalog，再读取目标文件逐一检查。按清单双向比较项目载荷，验证启动输入与外部前提。核对写、关闭和落盘结果。禁止引用候选、DDC 或源树作为已交付文件。
- [x] **5.5** 在 DeploymentManifest.cpp 将版本、身份、批次、固定根、布局、策略、目录绑定、安装映射、物理成员和原件准入及排除放入同一工具侧 `deployment.json`。复用 Candidate.InputManifest() 的不可变证据，按实读摘要存于 BuildRoot，按 ProductId 复核键、输入和产物。用有序目录绑定的确定性字节计算 Catalog 集合摘要，单域直接用该目录字节摘要。两类摘要均不得由 Candidate.ContentHash() 代替。
- [x] **5.6** 复核 Session.Revalidate、工具和全部增补输入后，同目录临时写、关闭、复读、原子提交描述，成功后才返回回执。OpenBatch 先比调用者给的批次与身份，再校验描述摘要和根归属，打开后固定视图。失败不得提供本轮回执。输入同字节测试只改场景 JSON 空白，确保输入证据变而产品不变。
- [x] **5.7** 运行 S、C，确认删去分析库及 DDC 后仍可从完整批次复核，项目载荷没有工具证据。
- [x] **5.8** 提交 `git commit -m "feat: 按资产准入清单生成不可变部署批次"`。

### Task 6　接通真实命令和构建期批次交接

**Files**　新增 `B/StageCommand.{h,cpp}`、`B/StageRequest.{h,cpp}`、`cmake/RunAssetStage.cmake`、`T/StageCommandTests.cpp`。修改 `B/Main.cpp`、`B/BuiltinCookCommand.{h,cpp}`、`T/AssetBatchTests.cmake`、B、T 构建文件。

**Interfaces**　消费 `CookForStage`、`PrepareBatch`、`OpenBatch`。B 提供 `RunAssetStage(std::span<const std::string_view>) -> int` 和 `RunStageRequest(const Path&, std::string_view batch) -> ddc::Result<StageReceipt>`。生产命令 `PanguBuildTool stage-assets --request <json> --batch <id>` 成功仅向 stdout 写一个 UTF-8 JSON 回执。消费命令 `PanguBuildTool verify-stage --receipt <json> --batch <id> --request <json>` 成功返回 0，失败非零，诊断写 stderr。

- [x] **6.1** 复用阶段 0 一次配置的 Ninja 夹具，保留原负例，新增真实 PanguBuildTool 调用。依次增加、移动、删除、清空、生产失败、重试。测试未传批次、重复批次、仅替换回执、同名异项目及不同目标。

```cpp
// StageCommand.ProducerOwnsBatch
EXPECT_NE(firstBatch, nextBatch);
EXPECT_NE(failedExit, 0);
EXPECT_TRUE(failedStdout.empty());
EXPECT_NE(verifyOldWithNewId, 0);
EXPECT_EQ(consumerRunsAfterFailure, consumerRunsBeforeFailure);
// StageCommand.Identity
EXPECT_NE(zeroProjectExit, 0);
EXPECT_NE(wrongTargetExit, 0);
EXPECT_EQ(configureCount, 1U);
```

- [x] **6.2** 运行 S、B0，确认旧夹具仍通过，真实子命令缺失导致新增断言失败。
- [x] **6.3** 复用 cook-builtin v1 的解析与借用存储，保留旧参数和返回语义。Stage 请求 v1 在其基础上增加 `projectId`、`targetId`、`layout`、`strategy`、`workRoot`、`exportedTags`、`raw`、`supportFiles`、`window`。Project.toml 的 `[project].id` 必须为持久非零 32 位十六进制串并与请求一致。targetId 由宿主规范化平台、架构、配置和影响兼容性的变体，独立保留原 Settings.Target 的 Windows、Linux、macOS、Android、iOS。配置与项目隔离数据库，工作区身份沿用原规则。解析对象存活至回调结束。
- [x] **6.4** 以 `desktop|bundle`、`development|shipping` 选择布局和 CookMode。raw 逐条记录虚拟键与规则位置，supportFiles 每项含 source、path、role。按挂载构造真实 RawCookCandidate，原件、策略文件、外部声明和工具均纳入读取复核。不要把绝对工作根、批次或入口修订混入产品转换键。
- [x] **6.5** 在 RunAssetStage.cmake 通过必需变量 tool、request、receiptRoot 接入。每次构建由脚本生成新的 32 位小写十六进制批次，排他创建本次目录，仅 bundle 分支需要跨进程接收方，保存实际成功 stdout 到 `<receiptRoot>/<batch>/receipt.json`。生产或复核失败立即中止。桌面在任务 7 接入后于同一进程内消费，禁止在第二进程重取发布锁。回执路径与预期批次由本次调用显式传递，禁止搜索最近文件。用例同时校验实际成员和原件排除集合。
- [x] **6.6** 运行 S、B0、C，确认失败轮没有消费、旧描述仍可由旧回执复核、重试使用新 ID。
- [x] **6.7** 提交 `git commit -m "feat: 串联真实资产暂存命令与构建批次校验"`。

### Task 7　原子切换桌面版本并恢复最近发布状态

**Files**　新增 `B/DesktopPublish.{h,cpp}`、`A/Private/PublishedState.{h,cpp}`、`T/DesktopPublishTests.cpp`、`T/StageWorker.cpp`。修改 `A/Public/AssetCookSession.h`、`A/Private/AssetCookSession.cpp`、`A/CMakeLists.txt`、`B/StageCommand.cpp`、B、T 构建文件。

**Interfaces**　消费 `OpenBatch`、`OpenDeployment`、`EncodeEntry`。B 新增 `PublishDesktop(const StageView&, const PreparedBatch&) -> ddc::Result<PublishResult>`，返回 Revision、VersionRoot、StateWarning。A 新增 `PublishedPair{std::string CatalogHash, InputManifestHash}`、`CookSession::RecordPublication(const PublishedPair&) -> Result<void>`、`CookSession::ReadPublication(const PublishedPair&) const -> Result<std::optional<PublishedPair>>`。CLI 的 desktop 分支在 StageSink 内按 PrepareBatch → OpenBatch → PublishDesktop 完成准备、消费与提交。用请求里的独立 Batch、Identity 和 Session.Destination() 校验回执及实际根，提交后 stdout 仅供报告。

- [x] **7.1** 以独立 worker 和命名同步点控制并发、终止与故障，禁止靠 sleep 猜时序。用同配置两进程、异配置同物理根别名、并发读者和输入改空白的两版复现发布。将 T/StageWorker.cpp 编成 PanguStageWorker，加入 S 构建依赖并以目标文件路径传给测试。分别阻断拷贝、落盘、入口替换、数据库替换和成功回执输出。

```cpp
// DesktopPublish.LockOrder
EXPECT_EQ(successfulWriters, 1U);
EXPECT_TRUE(secondBusy);
EXPECT_TRUE(retryAfterWorkerExit);
// DesktopPublish.BeforeCommit
EXPECT_EQ(currentAfterFailure, originalBytes);
EXPECT_EQ(userFileAfterFailure, userFileBefore);
EXPECT_TRUE(oldViewReadable);
// DesktopPublish.AfterCommit
EXPECT_EQ(reopened.Revision, original.Revision + 1U);
EXPECT_FALSE(stalePairAccepted);
EXPECT_TRUE(newEvidenceReadable);
EXPECT_EQ(revisionAfterLostReceipt, reopened.Revision);
EXPECT_EQ(downstreamRunsAfterLostReceipt, 0U);
EXPECT_NE(reopened.Root, original.Root);
EXPECT_GT(rollback.Revision, reopened.Revision);
```

- [x] **7.2** 运行 S，确认仅有已提交 deployment.json 时没有桌面入口。
- [x] **7.3** 复用 BeginCook 的数据库锁 → 实际部署根锁，覆盖规划到发布记录完成。所有写者遵守同序，失败报告忙、释放已得锁。对首次部署预检所有权和拼写，拒绝未归属的 current.json、已有同名版本与用户文件。独占新建 Versions 下的发布段，复制并持久化 CompiledAssets 和同版 Assets。阶段 3 的原件根从所选版本的同级 Assets 取得。
- [x] **7.4** 在 DesktopPublish.cpp 逐项核对实际字节、精确成员与输入证据。对支持文件使用隔离部署输出，首次发布先完成支持文件交付，更新时完整验证原部署的宿主、模块、Shader 等与请求一致。支持文件有变化则先在独立新部署目录完成整包构建，禁止原地混装或改写用户文件。资产更新仍在原根提交。再次复核候选、挂载枚举和读取集，修改或新增输入时拒绝本轮。
- [x] **7.5** 在同目录持久化临时入口后做单次替换，Windows 使用支持替换的原生文件操作，POSIX 使用 rename 和相应目录同步。禁止先删旧入口。首版 revision 为 1，此后每次成功切换加一，溢出拒绝。测试中重新选择旧版也走同一切换函数并分配新 revision。保留全部已提交版本和对应证据，构建、退出和失败清理均不清退旧版。
- [x] **7.6** PublishedState.cpp 在数据库目录独立保存 `published.cbor`，封套绑定项目、目标、实际部署根、版本、长度、摘要和 PublishedPair。未变跳写，损坏、缺失、摘要对不符只丢弃发布记录，解析索引与 DDC 仍可复核。入口提交后记录失败返回成功加警告。若提交后丢失成功回执，调用者不得继续本次下游打包，重开时仍认已提交入口，报告提交结果待核对，不能将该次发布伪报为已回滚。入口替换前、替换后数据库写入前分别杀进程，重开按真实入口识别旧版或新版，禁止缓存回滚。
- [x] **7.7** 运行 S、C、B0，确认故障后用户文件不变、读者只见完整旧版或新版、双锁可重新取得，进程中断和普通返回错误各有证据。
- [x] **7.8** 提交 `git commit -m "feat: 原子发布桌面资产版本并恢复发布记录"`。

### Task 8　让现有 Game 启动路径消费固定目录

**Files**　新增 `H/StageStartup.{h,cpp}`、`Tests/Input/StageStartupTests.cpp`。修改 `I/Public/InputAssets.h`、`I/Private/InputAssets.cpp`、`H/ProjectSelection.h`、`H/ProjectLaunch.cpp`、`H/GameInputAssets.{h,cpp}`、`H/LinkedGame.cpp.in`、`H/CMakeLists.txt`、`cmake/PanguApplication.cmake`、`Tests/Input/CMakeLists.txt`。

**Interfaces**　消费 `OpenDeployment`、`ReadBlock` 和现有 `ReadGameSceneRecipe`。I 提供 `LoadCookedMappings(std::span<const MappingId>, std::span<const MappingActivation>, const ReadAsset&, std::string&) -> Result<MappingBundle>`。H 提供 `ReadStageStartup(DeploymentView, std::string_view scene, std::string& diagnostic) -> Result<StageStartup>`，结果拥有固定视图、可选 SceneRecipe、MappingBundle、窗口设置、AssetRoot 和逻辑键映射。

- [x] **8.1** 在 PanguInputIntegrationTests 中用真实输入 Recipe、Project 与 Plugin 两个目录及内存包读取器测试。篡改未激活映射时同步重算目录和入口成员摘要，以单独验证索引、ID 与解码约束。另测配置相同但初始顺序相反、重复 ID、空映射、未命中场景、旧入口回归。

```cpp
// StageStartup.AllMappings
EXPECT_EQ(loadedIds, selectedIds);
EXPECT_EQ(initialIds, originalOrder);
EXPECT_EQ(initialPriority, -2);
EXPECT_FALSE(inactiveRecipeMismatch);
EXPECT_FALSE(reorderedActivation);
EXPECT_EQ(emptyInputReads, 0U);
// StageStartup.SceneSelection
EXPECT_TRUE(found.Recipe.has_value());
EXPECT_FALSE(unknown.Recipe.has_value());
EXPECT_EQ(legacyReadsOnCorruption, 0U);
```

- [x] **8.2** 配置构建后运行 V，确认缺新适配。V 为 `ctest --preset windows-full -R 'StageStartup[.]|InputParity[.]|MobileInput[.]' --no-tests=error --output-on-failure`，检查新增套件被发现。
- [x] **8.3** 在 InputAssets.cpp 提取 LoadRecipes 的已选集合检查和全量解码，供 LoadCookedMappings 共用。原入口先做原有 `.input.json` 作者路径校验。新入口直接验证 ID、索引、顺序、优先级和每个 Recipe，按任务 3 的逻辑成员查块，禁止伪造旧作者路径或按激活状态跳过。
- [x] **8.4** 在 StageStartup.cpp 从目录主产品 key 生成虚拟键及现有桌面发现所需逻辑键。场景空值或未命中交给 Game，已命中但读取失败直接返回错误。读取场景和输入走同一视图。向现有消费者传递实际根与域内成员拼出的相对路径，保留 Forge 文件路径。将固定视图保持至本次 Game 会话结束。
- [x] **8.5** ProjectSelection 增加可选部署请求（Identity、入口相对名）。ProjectLaunch 的 Modular 清单和 LinkedGame 的 Monolithic 选择均以显式请求分流。窗口配置取本版 startup 并保留命令行覆盖。新路径不比较旧输入数组，不回退旧目录。CMake 为实际宿主与 PanguGameHostSupport 接入纯读取源，避免在同一链接单元重复编译，Editor 仍用旧选择。
- [x] **8.6** 运行 V、S、R，核对新旧输入失败诊断和旧项目行为。
- [x] **8.7** 提交 `git commit -m "feat: 从同批目录加载游戏启动场景和输入映射"`。

### Task 9　用桌面生产图证明无需正式发行即可运行

**Files**　新增 `cmake/PanguAssetStage.cmake`、`P/StageProjectFixture.cmake`、`P/Desktop/AssetStageTests.cmake`。修改 `cmake/PanguProject/CMakeLists.txt`、`cmake/PanguProjectRun.cmake`、`cmake/PanguRuntimeDeployment.cmake`、`cmake/DeployProjectGame.cmake.in`、`cmake/RunAssetStage.cmake`、`B/StageRequest.cpp`、`B/ProjectManifest.cpp`、`P/Desktop/README.md`。

**Interfaces**　消费任务 6–8。新增 Project 消费图文件选项 `PANGU_ASSET_STAGE_REQUEST:FILEPATH`，默认空。提供 `pangu_add_asset_stage(projectTarget requestFile)`，在新模式提供原有 `${projectTarget}_StageAssets` 目标及部署脚本，复用 `pangu_prepare_build_tool(outputVariable)`。D 为 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake`。

- [x] **9.1** 复用 DesktopTestSetup.cmake 与 IntegrationProjectFixture.cmake，生成独立 Game 项目、固定 ProjectId、阶段 2 空场景、两份映射、一个明确准入的普通文件及打包所需配置。测试脚本直接生成请求和夹具，不改变 OriginGame。夹具额外产生无斜杠根级文件、一个未选模型及外部 .bin、陌生文件和开发目录，以 shipping 策略验证 T08。让夹具 Game 输出本次场景键和激活映射 ID，脚本断言启动、输入处理与正常退出。覆盖 Modular、Monolithic 和默认关闭的旧图。

```cmake
if(NOT configureCount EQUAL 1 OR NOT selectedScene STREQUAL "/Game/Scenes/origin.scene")
    message(FATAL_ERROR "构建期资产变化未到达本次 Game")
endif()
if(NOT launchExit EQUAL 0 OR NOT inputObserved OR NOT userFilePreserved)
    message(FATAL_ERROR "独立启动、映射或用户文件保护失败")
endif()
```

- [x] **9.2** 运行 D，确认旧图忽略请求或无 current.json，不能用缺 SDK 作为失败依据。
- [x] **9.3** 在 Project 消费图显式选择新模式。以项目清单固定 ProjectId、实际目标及入口，跨图传递开关。避免旧资产发现、配置期 GLOB、assetInitializers、旧输入表和原件列表约束新模式。请求中相对路径按请求文件目录解析，工具路径、目标配置、部署根、支持文件由可信构建图注入并校验。工具在构建时重读策略和初始项。模板不固化产品列表。
- [x] **9.4** Development 和 DeployGame 各有独立目的根，按既有图确定宿主、模块、运行库、Shader 和配置输出。每次显式构建执行生产步骤，按任务 7 在进程内核对回执，清单和引用文件作为依赖。先完成二进制与 Shader，再执行唯一资产提交，避免宿主反向依赖自身。新模式跳过旧 StageRenderAssets 与资源遍历，沿用归属、大小写迁移及未知用户文件保护。
- [x] **9.5** 运行 D。每种模式只配置一次，增删、改名和修改初始项后重建，移动完整部署根、断开夹具作者源及缓存再启动。核对有选场景与未命中行为、真实输入、失败后旧版可用、用户文件和两种模式的链接命令。预期打印 `Desktop asset stage verified`。
- [x] **9.6** 运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectDeploymentTests.cmake` 和 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/GameEntryTests.cmake`，预期旧入口两项均退出 0。构建 Modular Editor，确认其不读取 Stage 请求。
- [x] **9.7** 提交 `git commit -m "feat: 在桌面游戏构建与部署中接入资产批次"`。

### Task 10　按 Android 变体生成和核对 APK

**Files**　新增 `B/BundleStage.{h,cpp}`、`P/Android/AssetStageTests.cmake`。修改 B 构建文件、`B/StageCommand.cpp`、`cmake/PanguAssetStage.cmake`、`cmake/PanguProject/CMakeLists.txt`、`cmake/PanguProject/MobileGameConfig.h.in`、`Templates/Android/app/build.gradle.kts`、`H/AndroidGame.cpp`、`H/MobileInput.h`、`Tests/Window/MobileInputTests.cpp`、`P/Android/README.md`。

**Interfaces**　消费 `OpenBatch`、`ReadStageStartup`。B 提供 `MaterializeBundle(const PreparedBatch&, const Path& resourceRoot) -> ddc::Result<void>`、`VerifyBundle(const PreparedBatch&, const Path& extractedRoot) -> ddc::Result<void>`。命令沿用 verify-stage 的三个必需参数，新增互斥 `--materialize-bundle <root>`、`--check-bundle <root>`。K 为 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake`。

- [x] **10.1** 沿用 AndroidPackageTests 的 SDK、缓存隔离及真实 ARM64 APK 夹具，启用任务 9 项目。覆盖单目录、跨域、文件名只改大小写、增删、空选择、生产失败与重试。用 APK 条目原列表检查重复，解包后再逐字节对照，另给移动读取器注入短读与截断。

```cmake
if(NOT rootCatalogCount EQUAL 1 OR doubledPrefix OR NOT exactPayload)
    message(FATAL_ERROR "APK 根级目录、成员拼接或实际字节不匹配")
endif()
if(failedProducerPackaged OR oldBatchAccepted OR otherVariantChanged)
    message(FATAL_ERROR "变体消费了错误批次")
endif()
```

- [x] **10.2** 运行 K，确认旧 AssetFiles.txt 或无斜杠拼接不能产生预期 APK 载荷。
- [x] **10.3** 在 BundleStage.cpp 将包入口放资源根 `current.json`，产品放 `CompiledAssets/`，按物理路径一次拼接，包括无目录名的 catalog.json。用空的隔离输出物化，完整复核后交给打包器。拒绝多余、缺失、同名条目和错摘要。将 APK 的 assets/ 映射到资源根，将 App 的 Bundle 资源直接视作资源根。项目载荷的实际路径集合与清单严格相等，每项解压后重算长度和摘要。原生库、系统清单、签名、框架等按平台生成规则逐项核对，不得整体忽略未知目录。APK 先核原始条目名、重复和越根再解包。给验包夹具单独插入未声明文件、同名条目及等长错误成员，三者各须失败且留存旧包。
- [x] **10.4** 新增 Gradle 属性 `-PpanguAssetStageRequest=<绝对路径>` 传给对应变体的 CMake。沿用 onVariants、MERGED_NATIVE_LIBS 与 generated assets 依赖。新分支在原生支持文件就绪后由变体生产任务分配本轮批次并调用 stage-assets，成功回执与独立预期 ID 传给 StageForgeAssets。本轮生产不复用旧任务输出。消费端声明描述、所引文件、大小写敏感逻辑名和配置输入，隔离变体及 LinkMode，merge、compress、package 跟踪变化。禁用新分支对 AssetFiles.txt、InputSources.txt 和项目原树的复制。
- [x] **10.5** MobileGameConfig 新分支只携带部署身份和入口等固定宿主信息。AndroidGame 以 AAssetManager 实现 Source，先限长再循环读取，支持压缩条目，零进展或短读失败，不依赖 seek 或可写路径。复用任务 8。将验包任务接到对应变体的 assemble，输入为本次 APK 和回执，验包通过才更新已验证包副本。失败保留上次验证通过的包。K 脚本增加 verifyDevice 分支，从成功回执定位唯一 APK，在指定 ANDROID_SERIAL 上用 adb 安装运行，检查本次进程的场景键、映射 ID 和正常启动标记，禁止沿用旧日志。
- [x] **10.6** 运行 K、V 及 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake`。新专项执行两种 LinkMode 的 `:app:assembleAgdkDebug`，核对 ARM64 最终链接、根级 `assets/current.json`、`assets/CompiledAssets/catalog.json`、多域、Shader、GPUCfg 和 PathStatement。预期 `Android asset stage verified`，旧专项退出 0。设备证据另记。
- [x] **10.7** 提交 `git commit -m "feat: 按安卓构建变体交付并核验资产清单"`。

### Task 11　让 iOS Bundle 使用同批只读资源

**Files**　新增 `P/iOS/AssetStageTests.cmake`。修改 `cmake/PanguAssetStage.cmake`、`cmake/RunAssetStage.cmake`、`cmake/PanguProject/CMakeLists.txt`、`H/CMakeLists.txt`、`H/IOSApplication.mm`、`Tests/Window/CheckIOSBundle.cmake`、`Tests/Window/README.md`。

**Interfaces**　消费任务 10 的 verify-stage 两个操作及任务 8 的 ReadStageStartup。扩展 CheckIOSBundle 的可选变量 `stageReceipt`、`expectedBatch`、`stageRequest`、`tool`，四项必须同时出现，保留原 `appRoot` 分支。J 为以下命令。

```powershell
ssh -o BatchMode=yes moozen-macos 'cd /Users/moozen/WindowsGit/PanguEngine && cmake -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake'
```

- [x] **11.1** 在 Mac 上从同一共享源码使用任务 9 项目夹具。真实 App 先测单目录和跨域，再在隔离验包夹具移除成员、添加未准入文件、交换批次、改变大小写，核对未重新链接也会更新资源。

```cmake
if(NOT arm64Linked OR NOT exactBundleMembers OR NOT catalogBytesMatch)
    message(FATAL_ERROR "设备链接、资源清单或目录字节未通过")
endif()
if(acceptedOldBatch OR acceptedExtra OR acceptedMissing OR acceptedWrongCase)
    message(FATAL_ERROR "只读包混入错误资源")
endif()
```

- [x] **11.2** 运行 J，确认旧资源复制或旧检查器无法通过新断言。
- [x] **11.3** 按 [iOS 设备构建](2026-12-24-ios-window-input.md) 为两种 LinkMode 配置 `ios-arm64`、Release 和各自的 `$HOME/PanguEngineBuild/iOS/Game/<模式>/Release`，构建 PanguGame。以 `cmake/ProjectConsumer`、`cmake/Platform/iOS/Toolchain.cmake`、同模式 Engine 根和夹具清单生成独立消费图，输出到 `$HOME/PanguEngineBuild/iOS/Tests/ProjectIntegration/AssetStage/<模式>`。宿主工具使用 Mac 原生目标，禁止执行交叉二进制。
- [x] **11.4** 将资源暂存接入每次项目 Game 构建，避免只挂 POST_BUILD。使用本次生产回执和独立批次将资源写进候选 App，复核最终项目载荷后才交付。保留原生 Info.plist、Mach-O、Frameworks 与 Shader。IOSApplication.mm 从 NSBundle.resourcePath 打开包根，按只读布局取得固定视图，场景与输入共用它。
- [x] **11.5** 运行 J，预期两种模式均打印 `iOS asset stage verified`。检查最终 arm64 Mach-O、UIKit 入口、框架、目录路径、实际成员字节及失败隔离，旧 CheckIOSBundle 仍能独立验收原夹具。签名、真机安装及呈现分别记证据。
- [x] **11.6** 提交 `git commit -m "feat: 在苹果移动应用中暂存并校验同批资产"`。

### Task 12　用真实 Forge 载荷验收发布结果并归档

**Files**　新增 `T/StageForgeTests.cpp`。修改 `T/CMakeLists.txt`、`B/StageCommand{.h,.cpp}`、`B/StageRequest{.h,.cpp}`、`Tests/README.md`、`Source/Developer/AssetTools/README.md`、`wiki/runtime/assets.md`、`wiki/foundation/shipping.md` 和本计划。

**Interfaces**　消费 `RunStageRequest`、`OpenDeployment`、`ReadBlock`、`OpenBatch`、`VerifyBundle`。复用 `T/BuiltinCookCostsTests.cpp` 的真实转换方法，在 PanguForgeCookTests 增加 `StageForge.PublishedBytes`。产出交由阶段 4 使用的入口与块定位契约、复跑命令及验收记录。

- [x] **12.1** 先在 T/CMakeLists.txt 将 StageForgeTests.cpp 接到 PanguForgeCookTests，链接 PanguBuiltinCook 并依赖 PanguBuildTool。生成同构场景、材质、wall.gltf、外部缓冲、PNG、输入与一份声明原件。经正式入口分别冷建、热建、修改一张 PNG、禁用 DDC 干净重建。从最终部署根逐一读回，独立计算摘要。负例在消费前替换清单内文件，确认可检出实际字节差异。

```cpp
// StageForge.PublishedBytes
EXPECT_EQ(hotConverterStarts, 0U);
EXPECT_EQ(editedTextureConversions, 1U);
EXPECT_EQ(deployedCatalogs, cleanCatalogs);
EXPECT_EQ(deployedMemberBytes, cleanMemberBytes);
EXPECT_FALSE(acceptedSwappedFile);
EXPECT_TRUE(readableWithoutSourceAndCache);
```

- [x] **12.2** 运行 F，先用被替换文件验证正向逐字节断言确实失败并定位目录、成员和首个差异。恢复正确夹具，将负例固定为拒收断言。
- [x] **12.3** 在 StageForgeTests.cpp 复用同组 Forge 工具路径，按同一输出契约对照开发、正向准入两种策略。比较时排除批次、修订号和物理根，保留每份 Catalog 原始字节、全部产品、包级描述和准入原件。各宿主分别记录输入证据、转换次数、产品字节、目录大小与暂存耗时。
- [x] **12.4** Windows 执行 S、C、B0、F、R、V、D、K。执行 `cmake --preset windows` 和 `cmake --build --preset windows --target PanguEditor`，检查 Modular Editor 构建与 Game 双模式真实链接。使用 [Android 真机指南](../../misc/unlock-android-screen.md) 和 `adb devices -l` 核对设备，授权设备可用时执行 `cmake -DverifyDevice=ON -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake`，按夹具包名安装启动，验证本轮目录与输入读取、场景选择及无作者源访问。设备不可用时该层保留待验。
- [x] **12.5** 执行下列命令，在相应 SSH 目录把开头和 V 的 windows-full 换为 linux-full、macos-full，逐组运行 S、C、B0、F、R、V 及桌面 D，Mac 另跑 J。Ubuntu 实窗前按[桌面指南](../../misc/unlock-ubuntu-screen.md)确认 seat0、唤醒解锁并在测试后恢复状态。无可用会话时按[虚拟显示指南](../../misc/ubuntu-wayland-virtual-display.md)记录降级原因。不得把虚拟显示当作原生桌面证据。

```powershell
ssh -o BatchMode=yes moozen-ubuntu 'cd /home/moozen/WindowsGit/PanguEngine && cmake --preset linux-tests && cmake --build --preset linux-full'
ssh -o BatchMode=yes moozen-macos 'cd /Users/moozen/WindowsGit/PanguEngine && cmake --preset macos-tests && cmake --build --preset macos-full'
```

- [x] **12.6** 核对最终链接命令、包成员及首个失败诊断。按下表记录源码版本、目标配置、命令、内层用例、结果、跳过或补验原因、关键提交和遗留问题。更新 README 与 wiki 的阶段状态、格式限制、启动开关和复跑入口。若实现改变既有架构决策，同步对应 ADR。不得将本轮与历史结果相加。
- [x] **12.7** 通过整体验收与评审后，确认没有运行任务依赖临时目录，归档必要结论，仅清理本计划的临时工作区。失败或暂停则保留。提交 `git commit -m "test: 验收资产发布字节与五平台暂存契约"`。

## 验收记录与交接

| 边界 | 通过所需证据 | 当前状态 |
| --- | --- | --- |
| Catalog v1 与输入 | 金样、真实产品、有界失败、整组图、跨根及未激活映射、空集合 | 三宿主 S、F、V 通过，B0、K、J 检查实际交付的目录和空选择。 |
| 构建与事务 | 一次配置多轮、双锁、坏批次、同内容异输入、两处中断、历史可读、T08 | S、B0、D、K、J 检查生产、提交、失败后保留旧交付、回执拒收和物理成员。 |
| Windows、Linux、macOS | 分宿主的双模式独立部署与启动、实际发布字节、用户文件保护、旧入口回归 | 三宿主均完成同一提交内的双模式 D。Windows 和 Ubuntu 正常呈现、退出。macOS 在无 Metal 设备分支验证启动、Framework 和受控输入，呈现待验。 |
| Android | 分模式 ARM64 最终链接、APK 清单与字节、设备读取分别记录 | K 通过两种链接模式的真实 APK 与负例。ADB 设备列表为空，真机待验。 |
| iOS | 分模式 arm64 链接、App 资源结构及字节，设备结果单列 | J 通过两种链接模式的 ARM64 App 与宿主包检查。签名、安装和设备呈现待验。 |
| 后续接入 | 固定版本来源、Product 主块与包级输入索引、错误边界和未验项交给阶段 4 | 已记录入口与块定位契约、复跑命令及未验项。[阶段 4 交接](#阶段-4-交接) |

阶段 3 通过要求新模式无需正式发行即可启动，交付证据可离开源树和 DDC 独立复核。平台包检查与设备运行分开判定。尚未完成的项保留原状态，不能用宿主夹具替代真实包或真机结果。

### 源码、配置与复跑

正式宿主代码为 `533c834bb0a717f57ac0b09c998b1067fe9f34a7`，tree `8b4bc4d2d7484d823057aa8f823736aeb6127ea6`。该提交新增两个真实 Forge 用例和内部可选 `CookReport` 输出，转换次数来自本轮实际启动计数。阶段代码的关键节点包括 Catalog 与固定来源 `b9928517`、`5e459af3`、`e9b779b7`，同轮生产和桌面提交 `4b82e874`、`809d9dd0`、`da7ead91`，启动与平台接线 `c232aeab`、`862ca257`、`97746738`、`2faf67cc`。

用各宿主的 `<宿主>-tests` preset 配置，构建 `<宿主>-full`，再运行前文 S、C、B0、F、R 的筛选。Windows、Ubuntu、macOS 的宿主工具与 D 均使用 Release。V、D、K、J 和 Windows Editor 的复跑入口如下，V 的 preset 替换为实际宿主。

```powershell
ctest --preset windows-full -R 'StageStartup[.]|InputParity[.]|MobileInput[.]' --no-tests=error --output-on-failure
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake
cmake --preset windows
cmake --build --preset windows --target PanguEditor
```

| 宿主 | S | C（BuiltinCook / AssetTools / DDC） | B0 | F | R | V |
| --- | ---: | ---: | ---: | ---: | --- | ---: |
| Windows x64 | 52/52 | 22/22、42/42、35/35 | 1/1 | 11/11 | 24/24 | 26/26 |
| Ubuntu x64 | 56/56 | 22/22、45/45、36/36 | 1/1 | 11/11 | 24/24 | 26/26 |
| macOS x64 | 56/56 | 24/24、42/42、36/36 | 1/1 | 隔离重跑 11/11 | 首轮 23/24，同树定向补验 1/1 | 26/26 |

S、C、B0、F 记录各组实际执行的内层用例，R、V 记录实际 CTest 注册项。R 与 V 共用 20 项 `InputParity` 和 `MobileInput`，V 的另外 6 项为 `StageStartup`。Windows S 单独执行，使用默认四个内层任务和 15 秒同步限时。macOS 首轮 F 的 `BuiltinCookCosts.OriginAndTexture1000` 超时 300.82 秒，其余生产图完成后隔离复跑整个 F，140.08 秒通过。macOS R 首轮 `Input.IndependentProject` 超时 1,800 秒，随后在同一源码版本按 `ctest --preset macos-full -R '^Input[.]IndependentProject$' --no-tests=error --output-on-failure` 定向复验，1,445.76 秒通过。

Windows 的五个改动 C++ 文件通过 `clang-format --dry-run --Werror`，使用 PanguBuildTool 和 PanguBuiltinForge 的实际编译数据库执行 `clang-tidy -p`，改动文件无诊断。Stage 测试和归档分开提交。

### 桌面及移动交付

- Windows D 严格使用 `533c834b`，连同旧入口和独立 Modular Editor 回归通过。Modular 的 `PanguGame.exe` 与业务 DLL、Monolithic 的 `FixtureStage.exe` 与项目归档均核对实际最终链接，Game 链接输入未出现宿主 Cook 工具。两种模式的 Development、Shipping 和未选场景从搬移后的根共启动六次，创建 Direct3D12 swapchain，Gameplay、Overlay 和退出符合预期。坏原件规则首先在 `/raw` 被拒绝，保留上一份交付。缺 `current.json` 的两次启动均在 `source: current.json` 处失败。独立 `windows` preset 构建 Modular Release `PanguEditor.exe`。
- Ubuntu D 严格使用 `533c834b`，在原生 GNOME / Wayland `seat0` 会话完成双模式链接和六次搬移启动。核对受控 Gameplay、Overlay 与未选场景，六次均正常退出。开测时唤醒并解锁原会话，完毕恢复 `LockedHint=yes`。用户文件和旧入口随专项通过。
- macOS D 首轮跨提交，另在 `e454ccdd` 冻结源码，从共享根完整复跑。开始和结束的 HEAD 相同，脚本退出 0。两种模式均核对实际链接、搬移、原生 Framework 版本链接与资源。六次启动均调用框架并输出 `stage framework 31`、场景选择和 `EngineHost closed`。四次命中场景时通过真实 Input 会话重放 Gameplay、Overlay，另外两次未选场景。机器没有可用的 Metal 设备，六次进程都在渲染器初始化时退出 1。脚本按无设备分支验收包与启动行为，未取得画面或原生键盘事件证据。
- Windows K 严格使用 `533c834b`、NDK `30.0.16248370` 和 `agdkDebug`。Monolithic 与 Modular 的 `libPanguPackagedGame.so` 均为 `EM_AARCH64`，包含 `ANativeActivity_onCreate`。Modular APK 物理包含业务 `.so`，三条 Ninja 最终链接命令均检查了 ARM64 目标与宿主工具排除。APK 按原始 ZIP 条目核对 `assets/current.json`、单域与多域 Catalog、输入索引、Shader、GPUCfg、PathStatement 及逐成员 SHA-256，并覆盖增删、大小写改名与空选择。首个负例在 `manifestPath` 拒绝错批回执，实际包负例依次检查未知、重复、越根条目及等长错内容。两次 `adb devices -l` 的设备列表均为空。
- macOS 上的 J 使用 `533c834b`、`local override=OFF`、Clang 23.1.2 和 iOS Release ARM64，Monolithic 与 Modular 均输出 `iOS asset stage verified`。专项复核最终 App、原生入口和 Framework、`current.json`、Catalog 与成员字节、旧入口及交换失败隔离。设备安装、呈现及正式签名分开验收。

### 整分支评审与补验

2026-12-28 在 `e454ccdd`（tree `df464648c67a459994bc0f8f725227a6ff5c76a6`）完成补验。与 `533c834b` 比较仅五份 Markdown 发生变化。整分支评审覆盖 `main@7ff0d5f8..e454ccdd` 的 39 个提交，分层抽查跨任务接线和实际故障回归，未发现阻塞项。后续收尾提交只更新本计划。

- Windows 运行 `ctest --preset windows-full --no-tests=error --output-on-failure`，首轮 714/720，耗时 7,226.88 秒。六项均有超时记录，其中两项由 CTest 终止，其余在内部进程或窗口关闭等待时超时。
- 保持原树和时限，使用 `-j 1` 和 `-R` 直接筛选这六项。`PanguMetaProjectSwitch`、`Renderer.ProjectShaders`、`Renderer.DesktopTriangle` 和 `DiagnosticsConfig.ConsumerMatrix` 通过。`LogInitializationFailures` 和 `LogRuntimeNoAllocation` 仍超时，待其他构建结束后以 `-R '^Log(InitializationFailures|RuntimeNoAllocation)$'` 再次独立复跑，2/2 通过。按根测试编号去重，720 项均有通过证据，首轮超时保留记录。
- Windows 并发构建期间曾有不同 Stage worker 的同步点等待超时，单独运行正式 S 时默认并发度下通过。macOS 的 Git 状态校验沿用共享工作树的 `core.autocrlf=true`，禁用可选索引写锁，保留版本和子模块校验。Ubuntu 实窗结束已确认重新锁屏。
- `IOSApplication.mm` 的 LLVM 23 `clang-tidy` 在旧 Objective-C 弱引用字段触发 `cppcoreguidelines-avoid-const-or-ref-data-members` 检查器崩溃。仅在该文件的命令中排除这一项，两种模式使用真实 ARM64 编译数据库检查通过。未修改仓库检查配置。
- iOS App 为未签名的 ARM64 Mach-O，最低系统 18.0，SDK 18.2。宿主未发现签名身份、连接设备或 `metal`、`metallib`。Android 的 ADB 未列出授权设备。包内容和宿主模拟的日志归属检查不作为真机证据。

### 非阻塞评审记录

- 可补直接在回调中重取 DDC 键锁、整表恰好 262144 项的端到端正例，以及 Forge 用例在归一化前直接比对桌面入口输入摘要。现有代码及其他用例分别检查租约生命周期、共享限额与发布摘要对。
- 部署错误的内部字符串持有成本可补充说明。首版三类环的边相同，各自遍历有重复开销。部分平台仍有既有夹具尾逗号、缺省字段初始化及 JDK native-access 提示。
- 仅允许按名读取且禁止枚举的 Windows 支持文件父目录可能被拒绝。POSIX 调用方关闭 stderr 时，Forge 重定向可能失败。Bundle 的支持文件也受桌面临时前缀保留规则限制。
- iOS 中间开发版通过工具符号链接写出的旧交付记录，可能与当前规范路径不符而拒绝恢复。新记录统一采用规范路径。

### 真实 Forge 记录

Windows 的红测执行完整 F，同长替换使唯一的 `StageForge.PolicyParity` 正向比较失败，诊断定位到 `shipping/CompiledAssets/Textures/Textures/tile.tex` 的偏移 0，原件与替换件均为 1,172 字节。绿测要求 `VerifyBundle` 指出该成员，`ReadBlock` 返回 `kConflict` 与 `block.sha256`。恢复原件后包校验通过。

`StageForge.PublishedBytes` 对照实际部署的 Catalog 字节、产品、包级输入索引和准入原件。移动部署并移开作者树、数据库、DDC、工具侧批次和请求后，从最终根重新打开并逐块读回。`StageForge.PolicyParity` 以禁用 DDC 的独立转换比较两种策略，保留各 Catalog 原始字节、产品、包级启动描述和声明原件。以下每轮来自本宿主通过的 GTest 属性。暂存耗时从 `RunStageRequest` 开始计至打开批次，包布局还包括资源物化和验证。

| 宿主 | 轮次 | 转换次数 | 产品字节 | Catalog 字节 | 输入证据字节 | 暂存毫秒 | 输入证据 SHA-256 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| windows-x64-release | cold | 2 | 3298 | 2534 | 3014 | 12117.8 | `8b32bded89a8e371b22d13039d54a097629cf54066ca4ff9adb2e7d299b5fc1e` |
| windows-x64-release | hot | 0 | 3298 | 2534 | 3014 | 2348.8 | `8b32bded89a8e371b22d13039d54a097629cf54066ca4ff9adb2e7d299b5fc1e` |
| windows-x64-release | edited | 1 | 2338 | 2533 | 3013 | 2692.5 | `b794c4a95ef4b5943100f7064a9935e2d6368b0f7e8d3bdbe6c84b4a1da4cdf7` |
| windows-x64-release | clean | 2 | 2338 | 2533 | 3013 | 3612.3 | `5029068849866dccf7a19248af52cae039b2dd6e69ff9252d707f1c5a9515cb4` |
| windows-x64-release | development | 2 | 3298 | 2534 | 3014 | 6371.1 | `a72c9441236b193342c54861231b627e01e26aae65cb2692d542d6d291d65fa1` |
| windows-x64-release | shipping | 2 | 3298 | 2534 | 3014 | 11863.0 | `a8ca25cb5362b3ff12594a1ad6f0aa7055d7b471da8c88f490155bd0cb2d4029` |
| linux-x64-release | cold | 2 | 3298 | 2532 | 3014 | 586.5 | `eb6b30cc5d030cf3546fba13cdc0b99b926c58518204e8c574b2d2ef159f41ff` |
| linux-x64-release | hot | 0 | 3298 | 2532 | 3014 | 317.0 | `eb6b30cc5d030cf3546fba13cdc0b99b926c58518204e8c574b2d2ef159f41ff` |
| linux-x64-release | edited | 1 | 2338 | 2531 | 3013 | 377.6 | `e9f71f57d07a4db0629ded08e087ca836113c199c79bae5b110557e715db843c` |
| linux-x64-release | clean | 2 | 2338 | 2531 | 3013 | 414.0 | `2ad1723e8c0b0eda5970b9bf22e27173d8bf0e9e3119133735d471d358bf7a7f` |
| linux-x64-release | development | 2 | 3298 | 2532 | 3014 | 530.2 | `f28a3337480d5fe6a81708c14c5bc2d58fe82ce6a58819bb0a805617e7985c2f` |
| linux-x64-release | shipping | 2 | 3298 | 2532 | 3014 | 481.1 | `2357482308b2e0e6f1446236cf31057e128ea4e1c3853e51ee900eace22552d7` |
| macos-x64-release | cold | 2 | 3298 | 2532 | 3014 | 1236.3 | `98f033ef0a194d9a553e688d28da8981088a82ef3038467a4050646a4a40bb45` |
| macos-x64-release | hot | 0 | 3298 | 2532 | 3014 | 860.3 | `98f033ef0a194d9a553e688d28da8981088a82ef3038467a4050646a4a40bb45` |
| macos-x64-release | edited | 1 | 2338 | 2531 | 3013 | 1010.0 | `164240103a1cf67111cd658e4f958b0f2bb60c57729e68d8cebee6dbb89235ed` |
| macos-x64-release | clean | 2 | 2338 | 2531 | 3013 | 910.4 | `fc96df5afce5392d8d68b3c5e37538775006dd57878b1b381ff7a0a91b61bbe6` |
| macos-x64-release | development | 2 | 3298 | 2532 | 3014 | 838.2 | `9eb470255d99d730003ea7091a969cb566f5a106e3bcd1c70fca1351075837e2` |
| macos-x64-release | shipping | 2 | 3298 | 2532 | 3014 | 793.3 | `e53c606b447c0af538fa10a310f7003b66c2dbdb84092bc1df21df17d88c600c` |

### 阶段 4 交接

桌面 Game 从实际部署根的 `current.json` 读取 `Versions/<batch>/CompiledAssets`，Android 和 iOS 从各自资源根读取 `CompiledAssets`。调用方带入预期 ProjectId 与目标身份。`OpenDeployment` 返回拥有固定 `Source` 的 `DeploymentView`，同一启动中的场景与输入共用视图。入口修改后，既有视图仍绑定原版本来源。

- `CatalogIndex` 通过 Catalog 序号记录 Owner 绑定和成员元数据。以指定 AssetId 与 SubId 的 `ProductKey`、`BlockKind::kMain` 和序号 `0` 构造 `BlockKey`，定位产品主块。`BlockKey{Package{}, BlockKind::kInputIndex, 0}` 定位包级输入索引。
- `ReadBlock` 从视图已固定的来源有界读取，复核大小和 SHA-256，再交给领域解码。路径、身份、版本、超限、冲突和错误字节按 `DeploymentError` 返回，保留字段或成员位置。必需 Provider 缺失在启动检查中暴露。
- 工具侧使用 `OpenBatch` 绑定本轮成功回执、预期身份及批次，`VerifyBundle` 校验精确资源投影。阶段 4 可直接对已验证的块定位接入共享请求和调度。Metal 呈现、iOS 签名和移动真机验证仍需在具备条件的环境中补验。[资产规范](../../../wiki/runtime/assets.md#发布目录与产品包) · [Stage 开关与交付](../../../wiki/foundation/shipping.md#game-资产暂存)
