# 资产系统阶段 5　Renderer、默认资源与 OriginGame 副本迁移 Implementation Plan

**状态**　2026-12-30 已完成。验收范围为 Windows、Ubuntu 和 Android。macOS、iOS 不计入本次收尾，已有结果和缺口见[阶段 6 交接](#平台验收与阶段-6-交接)。

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 OriginGame 的迁移副本仅凭部署包显示两块面板并响应输入，跨场景热更新失败后仍能用最近成功提交的内容恢复设备。

**Architecture:** 沿用 Stage v1 和同一 EngineHost 的 Asset Manager。Application 把 World 中的产品身份解析为带租约的渲染输入，Renderer 负责稳定逻辑槽、Forge 上传和按完成证据回收。Asset Manager 在宿主安全点按依赖组一次提交 CPU 版本、恢复来源和所有可见设备绑定。

**Tech Stack:** C++23、Clang、CMake 4.0+、Ninja、GoogleTest、CTest、flecs、The Forge v1.63、FSL、D3D12 / Vulkan / Metal。

**Spec:** [资产系统设计与分期](../specs/2026-12-25-asset-system-design.md#专项依赖与验收范围) · [消费者集成](../specs/2026-12-25-asset-system-design.md#与现有消费者集成) · [默认资源](../specs/2026-12-25-asset-system-design.md#缺失资产与默认资源) · [迁移与回退](../specs/2026-12-25-asset-system-design.md#迁移与回退) · [运行时验收](../specs/2026-12-25-asset-system-design.md#运行时资产管理验收) · [阶段 4 交接](2026-12-28-asset-stage-four.md#跨层验收与阶段-5-交接)

## Global Constraints

- 基线 `main@d2be8a85`，2026-12-29。正在实施，进度见文末。以[资产规范](../../../wiki/runtime/assets.md)、[渲染规范](../../../wiki/runtime/rendering.md)、[资产加载与驻留决策](../../../wiki/decisions/0042-asset-loading-and-residency.md)为准。下文新增 API、配置键和夹具名均为本计划的实施选择。发布兼容性同时遵守[发行规范](../../../wiki/foundation/shipping.md)。
- 仅迁移隔离副本。保留 `Projects/OriginGame`、旧 Game、手写绘制入口、Modular Editor 和旧回归。桌面和 iOS 新 Game 显式指定 `PANGU_ASSET_STAGE_REQUEST:FILEPATH`，Android Gradle 用 `-PpanguAssetStageRequest=<request>`，拒绝混合登记、旧路径字段及损坏入口回落。阶段 6 才改正式项目、编辑器预览与 PIE、拖放撤销及旧路径退役。阶段 7、8 的 DLC、容器与流送不进入本计划。
- 保持 Catalog v1、`(ProductId, Main, 0)` 和 `(Package, InputIndex, 0)`。记录键为管理器域和完整 ProductId，Kind 独立校验。glTF 整体 Mesh、PNG 主产品 SubId 均为 0，桌面 DDS、移动 KTX。Prefab 构建期展开。输入集合全验通过再发布，允许空集合。
- SceneRenderable 的 Mesh、Material 默认 Soft + Local + Runtime，Material 必需基色默认 Hard + Local + Runtime。CPU Ready 与 GPU Ready 独立。无窗口显式 Hard 只装配 CPU。保留 Generation，首次成功 Revision 为 1，内容或有效绑定变化只加 1。
- Asset 不依赖 Renderer、ECS、Application、Forge。Renderer 不解析 Catalog、业务材质或 World。宿主线程拥有提交、通知、最终回收和设备生命周期。禁用全局换根、固定帧数回收及锁内驱动调用。真实 Device Lost 沿用致命路径。
- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[构建规则](../../../wiki/foundation/build-system.md)和[测试维护规范](../../../Tests/README.md)。RTTI 开启、无异常，公共可失败接口使用 `[[nodiscard]]` 和 `pg::Result<T>` / `pg::Status`。修改 CMakeLists.txt 保留 `cmake_minimum_required(VERSION 4.0)` 和 Clang 校验。Game 不链接工具库。平台名不进产物名。
- 正式构建目录依次用 `Build/Windows`、`Build/Android`、`$HOME/PanguEngineBuild/Linux`、`$HOME/PanguEngineBuild/macOS`、`$HOME/PanguEngineBuild/iOS`。正式测试输入纳入 Git，运行副本在各平台 BuildRoot 的独立用例目录。临时日志和评审材料只进 `.superpowers/sdd/2026-12-29-asset-stage-five/`。

## Review Focus

1. 同字节换批次后删除旧部署，另一依赖组又拒绝了新批次。重开分别命中已接纳的新、旧来源，Revision 均不变。任务 4、9。
2. 第二个场景上传失败或准备后发生设备换代。所有相关场景保留旧画面、ID 和恢复来源，不能先提交第一处。任务 8、9。
3. 两条队列乱序完成，旧设备与新设备使用相同上传序号。旧通知仅释放旧输入一次，最后一条队列完成前不销毁分配。任务 5、6。
4. 第二块面板缺 tile，等待期间切到另一材质或退出 World。wall 的其他持有不受影响，旧失败不反复读盘或覆盖新绑定。任务 7、8。
5. 启动错误材质自身损坏或可选纹理稍后恢复。前者只报告一次，后者保持原引用及失败状态，恢复成功后解除替代。任务 10、11。

---

## 基线、文件与执行顺序

[阶段 0](2026-12-26-asset-stage-zero.md) 的共享纹理替换覆盖测试后端。`FrameBackend::PrepareTextureReplacement` 的默认实现仍拒绝，Forge 按成员路径打开文件。阶段 4 已交付只读 CPU 数据、真实 DDS/KTX 无窗口样本和三桌面共享加载。`LoadStageStartup` 仍调用 `BindForgeKeys` 提前加载 Material，`StageSession::View` 只代表启动批次。现有 `UpdateGroup::Prepare` 仅对 `Order` 中的重新装配项调用逐产品参与方，同字节迁移没有这类回调。上述结果均不能计为阶段 5 设备验收。

| 前缀 | 目录与归属 | 文件职责 |
| --- | --- | --- |
| B / U | `BuildTools/PanguBuildTool` / `Tests/BuildTools/PanguBuildTool` | 迁移方案、写入恢复、真实 Cook、Stage 默认策略 |
| E / H | `Source/Runtime/ECS` / `Source/Runtime/ProjectHost` | Recipe 身份、启动与平台来源 |
| A / V | `Source/Runtime/Asset` / `Tests/Asset` | 组准备、已接纳来源、受控提供方与跨层验证 |
| P | `Source/Runtime/Application` | 宿主槽、World 资源租约、错误与恢复、默认资产 |
| R / F | `Source/Runtime/Renderer` / `Source/Runtime/Renderer/Private/Backends` | 会话、场景存储、设备资源和 Forge 实现 |
| T / J | `Tests/Renderer` / `Tests/BuildSystem/ProjectIntegration` | 假后端、真实设备、三桌面与两移动包 |

下文 `X/Foo.{h,cpp}` 展开为同目录两个文件，前缀按表展开。签名省略导出宏及所属命名空间。构建工具用 `pg::build`，`Path = std::filesystem::path`，`ToolResult<T> = std::expected<T, std::string>`。运行时依次沿用 `pg::scene`、`pg::project`、`pg::asset`、`pg::app`、`pg::renderer`。测试片段为具名用例内的关键断言，步骤指定的观测量须取自实际调用、后端事件或磁盘快照。不得以夹具重算业务结果代替被测入口。

按 1–3 形成可重建副本，4–6 建好组更新和设备边界，7–9 打通首次可见、更新和恢复，10–11 接入默认资源，12–13 验收实际部署。任务 7 之前保留现有 Game 启动转换，避免留下既无文件映射又无新消费者的中间提交。

### 共用红绿命令与提交

每次新增文件在本任务接入所属 `CMakeLists.txt`。U 的迁移和策略测试加进 `PanguAssetStageTests`，真实转换进 `PanguForgeCookTests`。V 的无窗口集成用 `PanguAssetDomainTests`，实包用 `PanguAssetHostTests`。T 用 `PanguRendererTests`，真实设备仅进平台专项。已有 GTest 目标沿用注册、运行库和分类，新专项遵照[测试分类](../../../wiki/foundation/testing.md)登记。不得把需要设备的测试放进无窗口筛选。

在仓库根 PowerShell 执行下列定义。任务中的 `Invoke-StageFiveTest '表达式'` 每次都先构建。首次及接线变化先 `cmake --preset windows-tests`。红灯必须是指定新断言失败或明确缺少新接口。绿灯要求退出 0、列出新增用例，嵌套工具组同时核对内层 XML。旧二进制、空筛选、超时或环境失败不算红绿证据。

```powershell
function Invoke-StageFiveTest([string]$Pattern) {
    cmake --build --preset windows-full
    if ($LASTEXITCODE -ne 0) { throw "构建失败" }
    ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R $Pattern
    if ($LASTEXITCODE -ne 0) { throw "验证失败" }
}
$stage = '^BuildTools[.]PanguBuildTool[.]AssetStage$'
$cook = '^BuildTools[.](PanguBuildTool[.]BuiltinCook|PanguBuiltinForge[.]Cook)$'
```

每项提交步骤先更新本计划勾选和关键证据，仅暂存该项列出的文件、对应构建接线和本计划。用 `clang-format --dry-run --Werror` 检查改动的自有 C++ 文件，按所属图实际 `compile_commands.json` 执行 `clang-tidy -p <数据库所在目录> <翻译单元>`。检查 `git diff --cached --check` 和 `git diff --cached --stat` 后执行所列提交。正式版本锁验收用已提交干净树，关闭本地覆盖。

### Task 1　只读预演与可复用的副本迁移方案

**Files:**
- 新建 `B/Private/AssetMigration.{h,cpp}`、`U/AssetMigrationTests.cpp`。
- 修改 `B/Private/Main.cpp`、`B/CMakeLists.txt`、`U/CMakeLists.txt`。参考 `B/Private/ProjectManifest.cpp`、`Tests/SceneGraph/OriginGameDoor.cmake` 和[身份规则](../specs/2026-12-25-asset-system-design.md#扫描与编辑操作)。

**Interfaces:**
- 消费 `Projects/OriginGame/{Project.toml,Assets,Source,Shaders,Tests,CMakeLists.txt}`，只读复制到各用例根，排除 Build。比较源文件相对路径和逐文件摘要。
- 产出 `ToolResult<MigrationPlan> InspectMigration(const Path& project)`、`ToolResult<void> ExportMigration(const MigrationPlan& plan, const Path& buildRoot)`、`int RunAssetMigration(std::span<const std::string_view> args)`。

- [x] **1.1** 写 `AssetMigration.Inventory`、`StableExport`、`Conflicts`。预演前后比较源树，解析方案而非搜索字符串。

```cpp
EXPECT_EQ(after, before);
EXPECT_EQ(plan.Meshes.size(), 2U);
EXPECT_EQ(plan.Textures.size(), 2U);
EXPECT_EQ(plan.Materials.size(), 2U);
EXPECT_TRUE(plan.UnusedRegistered.contains("Meshes/right-panel.gltf"));
EXPECT_EQ(firstExportIds, retryIds);
EXPECT_FALSE(conflictedExport);
```

- [x] **1.2** 运行 `Invoke-StageFiveTest $stage`，确认缺少迁移命令或上述盘点失败。
- [x] **1.3** 在 `AssetMigration.cpp` 实现 `InspectMigration`。`PanguBuildTool migrate-assets inspect --project <Project.toml>` 仅输出登记、未登记、路径调用点、旧 ID、候选和冲突。涵盖 `RetainedScene.cpp`、`OriginGameModule.cpp`、测试、Shader、Schema、glTF 实读缓冲。未知资源字段、重复 ID、别名、越界链接、目标同名冲突与非法伴随文件逐项定位，普通字符串保持原义。
- [x] **1.4** 在同文件实现 `ExportMigration` 和 Main 分发。`migrate-assets export --project <Project.toml> --build-root <目录>` 仅写指定构建根下 `Migration/plan.json`，`version=1`。记录项目、完整输入及指纹、合法旧 ID、生成映射、目标路径、字段位置、额外纳入原因。生成输出摘要由任务 2 在暂存时计算并写入任务 3 的恢复记录。新项目、网格、纹理及每张被引用纹理的共享材质使用全域唯一随机非零 128 位 ID，32 位小写十六进制。保留合法 .meta。重复使用同一方案不重抽 ID，源变更拒绝应用，显式重新导出方可换方案。
- [x] **1.5** 运行 `Invoke-StageFiveTest $stage`，要求三例通过，预演零写入，冲突不留可应用方案。
- [x] **1.6** 提交 `git commit -m "feat: 增加资产迁移预演与版本化方案"`。

### Task 2　转换真实文档并验证副本 Cook

**Files:**
- 新建 `B/Private/MigrationDocuments.{h,cpp}`、`U/OriginMigrationCookTests.cpp`。
- 修改 `B/Private/{AssetMigration.cpp,BuiltinCookCommand.cpp,ProjectManifest.cpp}`、`U/AssetMigrationTests.cpp`。对照 `Source/Developer/AssetTools/Private/NativeAssets.cpp`、`B/Private/SceneCook.cpp`、`U/StageForgeTests.cpp`。

**Interfaces:**
- 消费任务 1 的 `MigrationPlan` 和 `pg::build::cook_request::WithCookRequest`。
- 产出 `ToolResult<void> StageMigration(const MigrationPlan& plan, const Path& stagingRoot)`、`ToolResult<void> ValidateMigration(const Path& stagingRoot, const Path& request)`，输出完整待验证副本与相对根策略 `AssetStage.json`。只写暂存根。

- [x] **2.1** 写 `AssetMigration.EffectiveFields` 和 `OriginMigrationCook.RealDoor`，从真实 Recipe、实际转换计数和副本回读断言。下列短 ID 均取十六进制末四位，另核对其余 28 位全零。

```cpp
EXPECT_EQ(sceneId, "1000");
EXPECT_EQ(prefabId, "2000");
EXPECT_EQ(mappingId, "3000");
EXPECT_EQ(priority, 0);
EXPECT_EQ(left.Mesh, door.Mesh);
EXPECT_NE(left.Material, door.Material);
EXPECT_EQ(overrideSite, "1020/2001/2");
EXPECT_EQ(wallDraws, 3U);
EXPECT_EQ(convertedMeshes, 2U);
EXPECT_EQ(convertedTextures, 2U);
```

- [x] **2.2** 运行 `Invoke-StageFiveTest "$stage|$cook"`，确认缺转换器或实际门组件无法进入 Cook。
- [x] **2.3** 在 `MigrationDocuments.cpp` 实现 `StageMigration` 的文档转换。转成 v2 `Scenes/origin.scene`、`Prefabs/panel.prefab`、`Input/Gameplay.input`，已有 .material.json 同步换后缀。生成 `Materials/{brick,tile}.material` 和两对 glTF、两对 PNG 的 .meta，保留 `wall-data.bin`。按 Schema 改 `value.json` 和 `original.json` 内的 JSON 引用对象，`reference=null`，字段 1 指 wall，字段 2 默认 brick、覆盖 tile。保持放置 1010/1020、节点 2001、门参数 0.42/0.36 和所有 Transform。映射保留 `OriginGame.Interact` 的 `Keyboard.E`、`Gamepad.FaceSouth`、`Touch.Primary` 以及消费语义。
- [x] **2.4** 写副本清单和策略。按 [Stage 夹具](../../../Tests/BuildSystem/ProjectIntegration/StageProjectFixture.cmake)使用 `version=1`、`strategy=shipping`、`/Game`、`initialMappings` 优先级 0。显式选择场景、初始映射和手写绘制所需的 right-panel，验证旧逻辑键可查，未登记新发现项不自动发布。保留注释、模块、Schema 和初始映射，移除逐项数组。Stage 解析拒绝混合登记，旧模式不变。把副本中 `Source/OriginGame/OriginGameModule.cpp` 的 `Scenes/origin.scene.json` 选择项改为 `/Game/Scenes/origin.scene`，按方案逐项更新同一副本 Tests 的入口。仅对指纹和旧字面量都匹配的已确认位置应用，保留 retained-scene。
- [x] **2.5** 在 `BuiltinCookCommand.cpp` 的 `WithCookRequest` 接入可选 `sceneSchema` 虚拟键 `/Game/Scenes/origin.schema.json`。复用 `scene::detail::DecodeSceneSchema`，把合并 Schema 和实读文件记录贯穿 `Analysis.SceneSchema`、`SceneSchemaInput` 至同步接收结束，参与指纹及发布复核。在 `MigrationDocuments.cpp` 的 `ValidateMigration` 按 `V/StageOriginInput.cmake` 的完整独立请求格式绑定暂存项目、目标和真实转换工具，用 `stage-assets` 验证解析、合成、四图和目标转换。此处不要求副本已存在可配置的 Game 消费图。破坏门字段类型应定位组件并失败。
- [x] **2.6** 运行 `Invoke-StageFiveTest "$stage|$cook"`，核对 wall 两个 Mesh、三个 Primitive 仍为主产品 0，Prefab 无独立运行时块，清空缓存重建 ID、依赖和集合一致。
- [x] **2.7** 提交 `git commit -m "feat: 转换场景覆盖和输入并验证原始游戏副本构建"`。

### Task 3　副本应用、断点恢复与整体回退

**Files:**
- 新建 `B/Private/MigrationJournal.{h,cpp}`、`U/MigrationRecoveryTests.cpp`。
- 修改 `B/Private/{AssetMigration.cpp,ProjectManifest.cpp}`、`U/OriginMigrationCookTests.cpp`。参考 `B/Private/{StageDirectory.cpp,DesktopPublish.cpp}`。

**Interfaces:**
- 消费任务 2 的 `StageMigration`，`ToolResult<void> ApplyMigration(const Path& planFile, const Path& copyRoot, const Path& request)` 与 `ToolResult<void> RecoverMigration(const Path& planFile, const Path& copyRoot)` 供任务 12、13 调用。

- [x] **3.1** 写 `MigrationRecovery.InterruptedAtEachWrite`、`StaleInput` 和 `OriginMigrationCook.Incremental`。在备份后、每个改写点、清单切换前后和发布失败处中断子进程，重开执行恢复。

```cpp
EXPECT_EQ(restoredTree, originalCopy);
EXPECT_EQ(restoredPackage, previousPackage);
EXPECT_EQ(userFileAfter, userFileBefore);
EXPECT_EQ(retryIds, plannedIds);
EXPECT_EQ(tileConversions, 1U);
EXPECT_EQ(otherEncodes, 0U);
EXPECT_EQ(bufferRebuilds, std::set{wallId, rightPanelId});
```

- [x] **3.2** 运行 `Invoke-StageFiveTest "$stage|$cook"`，要求因未实现应用、恢复或增量断言失败。
- [x] **3.3** 接 `migrate-assets apply --plan <plan.json> --copy-root <副本> --request <目标请求>`。副本须位于该方案构建根内，解析后不得指向原项目或通过链接逃逸。拒绝活跃写会话和变更指纹。先在独立暂存树按任务 2 验证，目标请求使用 Stage 生产者提供的真实工具、目标和构建目录。旧包保持可用至新包验证成功。
- [x] **3.4** 在 `MigrationJournal.cpp` 的 `ApplyMigration` 保存原件、单次新增清单、前后摘要、旧包入口和切换进度，持久化后逐项写入，最后切清单。失败逆序恢复。副本内留未完成标记，项目打开遇标记拒绝正常启动，须先用 `migrate-assets recover --plan <plan.json> --copy-root <副本>` 恢复。重复恢复幂等，只撤销本次写入，用户后改文件冲突停止并报告。保留备份供成功后显式整体回退。
- [x] **3.5** 运行 `Invoke-StageFiveTest "$stage|$cook"`。再验移动 brick 文件对后引用文档字节不变，漏带、破损、重复 .meta 冷扫失败且源树不变，新增未选文件不扩大包，删 tile.material 定位 1020/2001，单改 tile 只转纹理，单改 wall-data.bin 只转实际引用该缓冲的 wall 和 right-panel，目标切换和发布中断无 DDS/KTX 混用。
- [x] **3.6** 提交 `git commit -m "feat: 为迁移副本提供失败恢复和成套回退"`。

### Task 4　让宿主参与整个接纳组并重读当前来源

**Files:**
- 修改 `A/Public/{AssetManager.h,AssetUpdate.h}`、`A/Private/{AssetManager.cpp,RequestTable.h,UpdateGroup.h,UpdateGroup.cpp,AssetShutdown.cpp}`。
- 扩展 `V/{AssetUpdateTests.cpp,ControlledSource.h}`。复用 `A/Private/{RecordTable.h,IoDispatcher.h,BlockRead.cpp}`。

**Interfaces:**
- 沿用 `AssetManager::PrepareUpdate(AssetSource, UpdateReason) -> Result<UpdateTicket>`、`CommitUpdate(UpdateTicket) -> Status`、`AbortUpdate(UpdateTicket) -> Status` 和原逐产品 `UpdateParticipant`。
- 新增 `AssetManager::SetGroupParticipant(std::weak_ptr<GroupParticipant>) -> Status`、`AssetManager::ReopenBlock(ProductId id) -> Result<BlockLease>`。`GroupParticipant::PrepareGroup(UpdateReason, const AssetSource&, std::span<const GroupItem>) noexcept -> Result<std::unique_ptr<GroupChange>>`。每组独立结果，`GroupChange` 有虚析构、`Validate() const noexcept -> Status`、`Commit() noexcept -> void`、`Abort() noexcept -> void`。
- `GroupItem` 含 `ProductId Id`、`const PreparedPayload* Candidate`、`bool ContentChanged`。组视图列出全部成员，仅 Prepare 调用期间有效，空候选可能代表未重装、未驻留或删除，用提案 `FindProduct` 区分。禁止保存裸借用。

- [x] **4.1** 写 `AssetUpdate.SourceOnlyGroup`、`IndependentReopen`、`StalePreparedGroup`。构造 A→B 同字节迁移和独立组拒绝，用按批次记录的真实读回调核对。验证持有输入的后端到最后一次读取后才析构。

```cpp
EXPECT_EQ(sourceOnly.Prepares, 1U);
EXPECT_EQ(sourceOnly.Decodes, 0U);
EXPECT_EQ(reopenedB, bytesB);
EXPECT_EQ(rejectedGroupBatch, batchA);
EXPECT_EQ(revisionAfterRepack, 1U);
EXPECT_EQ(stale.Commits, 0U);
EXPECT_EQ(stale.Aborts, 1U);
EXPECT_EQ(checksAfterRead - checksBeforeRead, 1U);
```

- [x] **4.2** 运行 `Invoke-StageFiveTest 'AssetUpdate[.]'`，确认同字节组无法交接或新入口缺失。
- [x] **4.3** 在 `UpdateGroup.cpp` 装配完 `Order` 并准备原参与方后，对每个被分区选中的组调用一次 `PrepareGroup`，包括仅迁移来源的组。允许单宿主聚合所有场景，空弱引用撤销登记。准备失败者清理自身，成功结果由组独占。覆盖提案替换、显式撤销、关停、校验拒绝与析构，逆序 Abort 恰一次。
- [x] **4.4** `PublishLocked` 前在锁外执行 `Validate`，随即在宿主串行安全点复查原代次、Revision、预算和新增借用。保持 `Publishing` 屏障至无失败的组切换完成。Commit 只交换已准备对象，不访问管理器，旧保护延至屏障外释放。Notify 失败独立报告。不同组各自提交，整个票据仍报告首错。
- [x] **4.5** 在 `AssetManager.cpp` 实现 `ReopenBlock`，在 `A/Private/RequestTable.h` 声明同签名方法并在 `A/Private/UpdateGroup.cpp` 定义，委托 `RequestTable` 从 `Records.Sources.at(id)` 固定当前已接纳快照，只允许宿主、已驻留记录、非提交中。通过原 IO Dispatcher 的 `Request` 和 `Wait` 读取 Main 0，沿用预算、取消、摘要及提供方保护。未知、关闭和限额失败不得改写 CPU 状态或缓存，不回退到 `Config.Source`。
- [x] **4.6** 运行 `Invoke-StageFiveTest 'Asset(Update|Budget|Io|Close)[.]'`，要求源切换、旧借用阻塞重算、重复提案和卸载全绿。
- [x] **4.7** 提交 `git commit -m "feat: 为依赖组提供提交参与和已接纳来源重读"`。

### Task 5　分离上传输入、在途命令和设备分配的寿命

**Files:**
- 新建 `R/Private/SceneTransfers.{h,cpp}`、`T/SceneTransferTests.cpp`。
- 修改 `R/Private/{FrameBackend.h,RendererSession.cpp}`、`R/Public/RendererSession.h`、`T/FakeFrameBackend.h`、`R/CMakeLists.txt`、`T/CMakeLists.txt`。

**Interfaces:**
- 消费现有 `FrameBackend::Submit(LinearColor, FrameDraw)`、`CheckDevice(RendererStage)`、`Close()` 和会话线程约束。
- `UploadKey{uint64_t DeviceGeneration, uint64_t Serial}`，`QueueUse{uint64_t DeviceGeneration, uint32_t Queue, uint64_t Value}`，`InputPin = std::shared_ptr<const void>` 只作所有权凭证。`SceneTransfers::Open(uint64_t deviceGeneration) -> Status`、`Begin(InputPin) -> Result<UploadKey>`、`ReadEnded(UploadKey) noexcept -> void`、`Retire(InputPin, std::span<const QueueUse>) -> Status`、`Complete(QueueUse) noexcept -> void`、`Collect() noexcept -> void`、`Drain() -> Status`。

- [x] **5.1** 写 `SceneTransfers.OldEpochAndDuplicate`、`TwoQueues`、`RecordedBeforeRemoval`、`CancelDuringClose`。假后端用屏障控制读取完成、已录未提交、撤销、两队列完成和重开，记录释放线程。

```cpp
EXPECT_EQ(releasesAfterCancel, 0U);
EXPECT_EQ(releasesBeforeHostCollect, 0U);
EXPECT_EQ(oldInputReleases, 1U);
EXPECT_EQ(newInputReleases, 0U);
EXPECT_EQ(destroyedAfterFirstQueue, 0U);
EXPECT_EQ(destroyedAfterBothQueues, 1U);
EXPECT_EQ(releaseThread, hostThread);
```

- [x] **5.2** 运行 `Invoke-StageFiveTest 'SceneTransfers[.]'`，确认尚无上传凭证或双队列保护。
- [x] **5.3** 在 `SceneTransfers.cpp` 实现先登记后提交。在 `OpenDevice` 成功后共用现有 Overlay 设备代次，独立于资产代次，受控重开单调换代，不回绕。读取结束或确认撤销后仅投递完整键，宿主 Collect 去重并释放。未交付即失败由提交方确认未开始。关闭继续收取通知，迟到通知不能访问已析构会话。
- [x] **5.4** 在会话提交与撤销处跟踪本次命令引用的具体分配。逻辑退役立刻拒绝新使用，已录制命令必须撤销或转入提交记录。每份分配按实际队列保存最大最后使用值，全满足才回收。关闭未排空返回可重试状态，真实设备丢失按既有后端失效销毁路径清理，禁止伪造成功 Fence。
- [x] **5.5** 运行 `Invoke-StageFiveTest 'SceneTransfers[.]|Session[.]'`，确认推进任意空帧不能代替完成，重复、乱序、跨代与关停用例通过。
- [x] **5.6** 提交 `git commit -m "feat: 按设备代次与队列完成证据保护渲染资源"`。

### Task 6　用已校验内存创建 Forge 资源和稳定逻辑槽

**Files:**
- 新建 `R/Public/SceneResourceSource.h`、`R/Private/SceneResourceSource.cpp`、`T/SceneSourceTests.cpp`。
- 修改 `R/Public/RendererSession.h`、`R/Private/{RendererSession.cpp,RenderSceneStore.h,RenderSceneStore.cpp,FrameBackend.h}`、`F/{ForgeBackend.cpp,ForgeSceneResources.h,ForgeSceneResources.cpp}`、`T/{FakeFrameBackend.h,HostTests.cpp}`。

**Interfaces:**
- 消费任务 5 的 `InputPin` 和 `SceneTransfers`。`MeshInput` 提供 `Draws/Indices/Positions/Texcoords` 四个 `std::span<const std::byte>` 及 `uint32_t DrawCount/IndexCount/IndexStride/VertexCount`，`TextureInput` 提供 `uint32_t Width/Height` 与 `Pixels`，两者都含 `InputPin Pin`。
- `template<class T> struct SceneSource` 持有 `std::function<Result<T>()> Reopen`，值复制保活来源。`RendererSession::LoadMesh(SceneId, MeshInput, SceneSource<MeshInput>) noexcept -> Result<MeshId>` 与 `LoadTexture(SceneId, TextureInput, SceneSource<TextureInput>) noexcept -> Result<TextureId>`。保留原字符串重载。
- `FrameBackend::PrepareMesh(MeshId, MeshInput) noexcept`、`PrepareTexture(TextureId, TextureInput) noexcept` 均返回 `Result<std::unique_ptr<PreparedResource>>`。候选提供 `Layout() const noexcept -> const SceneMeshLayout*` 和 `Commit() noexcept -> void`，纹理布局为空，未提交析构撤销。

- [x] **6.1** 写 `SceneSource.UnalignedThreeDraws`、`SingleRowSrgb`、`NoFileFallback`、`Host.MemoryUploadAndReopen`。用奇数个 16 位索引、32 位索引、8×1 纹理和截断输入对照文件加载结果。

```cpp
EXPECT_EQ(layout.Ranges.size(), 3U);
EXPECT_EQ(textureHeight, 1U);
EXPECT_EQ(fileOpens, 0U);
EXPECT_EQ(commitsAfterTruncation, 0U);
EXPECT_EQ(restoredMesh, originalMesh);
EXPECT_EQ(sharedMeshUploadsAfterReopen, 1U);
```

- [x] **6.2** 运行 `Invoke-StageFiveTest 'SceneSource[.]'`，要求内存重载缺失或读取错误路径。
- [x] **6.3** 在 `SceneResourceSource.cpp` 校验保护、尺寸、乘加溢出、绘制范围及索引。按 `P/Private/RenderAssetLoaders.cpp` 的 20 字节小端绘制记录、2/4 字节索引、每顶点 12 字节位置与 4 字节 UV 读取，允许非对齐；纹理为单层 RGBA8 sRGB，检查 `Width × Height × 4`，强制 2D。
- [x] **6.4** 在 `ForgeSceneResources.cpp` 分离文件解析与共同分配上传，复用现有 UMA、staging、行距、Vulkan 首次转换及屏障。`ForgeBackend` 给出真实提交完成证据，沿用已确认的同步上传完成或 Forge Fence，Graphics 提交与传输队列分别跟踪，单队列只登记实际队列。同步读完也通过宿主领取输入完成。保留旧绘制可用至候选上传成功，未提交候选同样受任务 5 保护。
- [x] **6.5** 在 `RenderSceneStore` 的资源记录用明确的文件或内存来源分支，`RestoreResources(FrameBackend&)` 每槽调用一次已提交 Reopen。只在上传成功后公开新槽和布局，状态区分 Uninitialized、Uploading、Ready、Failed、Retiring。失败撤销局部设备对象，保留逻辑引用与 `kRecoveryPaused`，不借用启动时的路径表。
- [x] **6.6** 运行 `Invoke-StageFiveTest 'SceneSource[.]|SceneTransfers[.]|Session[.]|Host[.]MemoryUploadAndReopen'`，单列 Windows D3D12 的 Host 真设备结果，确认旧文件和阶段 0 替换用例仍通过。
- [x] **6.7** 提交 `git commit -m "feat: 从受保护的网格和纹理输入创建与恢复设备资源"`。

### Task 7　保留 World 产品身份并按首次可见装配

**Files:**
- 新建 `P/Private/RenderAssetBinding.{h,cpp}`、`V/RenderBindingTests.cpp`。
- 修改 `E/Public/SceneContentTypes.h`、`E/Private/{SceneLoad.cpp,Content/SceneRecipeCodec.cpp}`、`H/StageStartup.cpp`、`P/Private/{HostAssets.cpp,WorldRenderScene.cpp,SceneResourceBinding.h,SceneResourceBinding.cpp}`、`P/Public/WorldRenderScene.h`、`P/CMakeLists.txt`、`V/CMakeLists.txt`。
- 测试 `Tests/Input/StageStartupTests.cpp`、`V/AssetDomainTests.cpp`，复用 `T/FakeFrameBackend.h`。对照 `E/Public/SceneAsset.h`、`P/Public/RenderAssets.h`。

**Interfaces:**
- 消费 `ecs::SceneAsset::{Recipe,Resources}`、`AssetManager::OpenClient()`、`LoadBatch(std::span<const LoadSpec>, LoadOptions)`、`AssetLoadHandle::Get<T>(std::size_t)`、`AssetHandle<T>::Borrow()` 和任务 6 重载。
- `scene::ResourceKey` 保留旧 `std::string Value`，新增 `std::optional<ResourceProduct> Product`，`ResourceProduct` 存 `std::array<std::byte,16> Asset`、`uint32_t SubId`、`std::string Kind` 及 `enum class ResourceLoad { kSoft, kHard }`、`enum class ResourceLocation { kLocal, kExternal }` 对应的 `Load`、`Location`。仅接纳 Runtime，其他 Scope 报错。使用纯值定义，避免工具侧 SceneContent 反向链接 Runtime。运行时在 `LoadStageStartup` 将已校验的 `ecs::SceneResource` 投影为该值。
- `RenderAssetBinding::Resolve(renderer::RendererSession&, renderer::SceneId, const scene::SceneRenderable&, const scene::AffineTransform&, std::optional<SceneResourceFailure>*) noexcept -> Result<renderer::InstanceDesc>`，`Detach(renderer::RendererSession&, renderer::SceneId) noexcept -> Status`。由 `WorldRenderScene` 独占每 World 的客户和实体持有。

- [x] **7.1** 把 `StageStartup.SoftMaterialIsVerifiedOnlyForForge` 中对提前读取的预期迁到 `RenderBinding.FirstVisible`，保留原 `ReadStageStartup` 兼容入口与损坏 Material 诊断。新增 `StageStartup.TypedSoftAndHard`、`RenderBinding.SecondPanelFails`、`SeparateWorlds`。

```cpp
EXPECT_EQ(softRenderReads, 0U);
EXPECT_EQ(hardRequiredReads, 1U);
EXPECT_EQ(headlessDevices, 0U);
EXPECT_EQ(meshProduct.SubId, 3U);
EXPECT_EQ(wallPhysicalReads, 1U);
EXPECT_EQ(wallLogicalChecks, 1U);
EXPECT_EQ(wallInstanceLeases, 2U);
EXPECT_EQ(wallUploadsInScene, 1U);
EXPECT_EQ(firstPanelLeasesAfterFailure, 1U);
```

- [x] **7.2** 运行 `Invoke-StageFiveTest 'StageStartup[.]|RenderBinding[.]'`，确认启动阶段仍读 Soft 材质或身份丢失。显式 Hard 对照只设一个 Mesh 依赖。
- [x] **7.3** 在 `LoadStageStartup` 复制 Recipe 时按 `VisitSceneResources` 顺序核对十进制令牌、边数及 Kind，替换 `BindForgeKeys`，不调用 `LoadBaseColor`。`SceneLoad.cpp` 校验路径或产品恰有其一，保留完整身份到 `SceneRenderable`。拒绝零 ID、错误 Kind 和混用。旧 Codec 禁止把类型化字段静默写为空字符串，保持磁盘 Envelope 和旧文件格式不变。
- [x] **7.4** 新增 `P/Private/HostAssetAccess.h` 声明 `FindHostAssets(const engine::EngineHost&) -> std::weak_ptr<HostAssetAccess>`，`HostAssetAccess::Manager() const noexcept -> asset::AssetManager*` 仅限宿主安全点，关闭后返回空。在 `HostAssets.cpp` 扩展现有 `AssetSlot`，发布当前宿主装配的弱访问凭证。`WorldRenderScene::Bind` 用所属 Host 获取，校验装配实例，失效返回错误。每个 World 一个 ClientId。按实体并行提交 Mesh、Material 的冷项，宿主帧安全点限量 `Pump`，未齐返回 Renderer `kBusy`。已在途项只检查进度，不重提，已齐项通过 Get 领取并持有。
- [x] **7.5** `SceneResourceBinding::Resolve` 将类型化字段转交 `RenderAssetBinding::Resolve`，路径字段沿用现有实现。在 `RenderAssetBinding.cpp` 用 `(SceneId, ProductId, 用途)` 复用逻辑槽，实体各自持有 Mesh、Material，Hard 基色从同次材质借用的 `BoundTexture` 取得，Soft 纹理按需显式申请。Pin 包装实际借用，不能只保护强句柄。首次上传不重复读取。Reopen 回调固定宿主凭证和产品身份，按任务 4 重读校验后借用匹配的当前载荷，避免两次解码。保留手写 `WorldMeshInstance` 和原字符串分支。
- [x] **7.6** 在 `WorldRenderScene::SyncImpl` 按实体准备、成功替换后再放旧持有，失败仅撤销该次新增资源。全场景完成才设置 `SetSceneSyncComplete(scene,true)`。清扫先移除实例，再退役最后的 Material、Texture、Mesh。Detach 取消未领取请求并只关闭本 World 客户。
- [x] **7.7** 运行 `Invoke-StageFiveTest 'StageStartup[.]|RenderBinding[.]|Asset(Domain|Host|Origin)[.]|^Renderer[.]Headless$'`，要求无窗口、两面板、共享纹理、World 隔离和旧绘制通过。保留输入全量和空集合用例。
- [x] **7.8** 提交 `git commit -m "feat: 按场景产品身份延迟装配可见渲染资源"`。

### Task 8　区分同步重试、同源显式重试与版本修复

**Files:**
- 修改 `P/Public/{WorldRenderScene.h,HostAssets.h}`、`P/Private/{WorldRenderScene.cpp,RenderAssetBinding.h,RenderAssetBinding.cpp,HostAssets.cpp,DocumentSceneFrame.cpp}`。
- 测试 `V/RenderBindingTests.cpp`、`T/GraphicsApplicationTests.cpp`。

**Interfaces:**
- 消费 `AssetLoadHandle::InspectItem(std::size_t) const -> Result<LoadReport>`、`AssetManager::Retry(const LoadReport&, LoadOptions) -> Result<AssetLoadHandle>`。沿用 `WorldRenderScene::SyncWithDiagnostics`。
- `SceneResourceKind` 增加 `kMaterial`，`SceneResourceFailure` 附带 `std::optional<asset::LoadReport> Report`。新增 `WorldRenderScene::RetryAsset(const asset::LoadReport&) noexcept -> Status` 和 `HostAssets::RetryVisibleAsset(const asset::LoadReport&) -> Status`。

- [x] **8.1** 写 `RenderBinding.ExplicitRetry`、`RebindWhileFailed`、`DecodeDoesNotSpin` 和 `SceneRecovery.PausedWorldKeepsLatestPose`。失败后连续同步 60 帧，注入同产品旧尝试、同域旧管理器、换绑新产品和退出请求方。

```cpp
EXPECT_EQ(readsAfter60Frames, readsAtFailure);
EXPECT_FALSE(retryStale);
EXPECT_EQ(readsAfterMatchingRetry, readsAtFailure + 1U);
EXPECT_EQ(retryAfterDecodeReads, 0U);
EXPECT_EQ(presentsWhileIncomplete, 0U);
EXPECT_EQ(resumedPose, latestWorldPose);
```

- [x] **8.2** 运行 `Invoke-StageFiveTest 'RenderBinding[.]|SceneRecovery[.]'`，确认原 RetrySync 对资产域缺少恢复语义。
- [x] **8.3** 在 `RenderAssetBinding.cpp` 保存实际失败成员的完整报告及请求入口、位置链。`WorldRenderScene.cpp` 将首个失败交给宿主，记录管理器实例、域、批次、ProductId、Generation、Revision、Attempt、成员、期望与实际类型、底层原因。诊断不持有载荷。缓存未变失败时不重复提交，不因旧失败跳过最新 World 的重新求值。
- [x] **8.4** 在 `HostAssets.cpp` 将显式恢复分派给仍要求该产品的活跃绑定，按失败尝试去重。`RetryAsset` 使用原报告和当前 Client 调用 Retry，其他等待者加入同一尝试。解码失败、过期报告或错误来源拒绝重试。换绑无需修旧项，摘要改变由任务 9 的新部署接纳处理。
- [x] **8.5** 在 `DocumentSceneFrame.cpp` 对可恢复同步错误暂停整个视图，下一帧按最新 World 重试。区分首次必需启动失败、未齐、上传暂时失败、缓存失败及致命设备错误。未齐或可恢复失败只跳过绘制，不销毁 World。已可见更新失败继续显示旧提交。
- [x] **8.6** 运行 `Invoke-StageFiveTest 'RenderBinding[.]|SceneRecovery[.]|Asset(Request|Sync)[.]'`，确认一个 World 关闭后另一个仍可完成且无逐帧读取。
- [x] **8.7** 提交 `git commit -m "fix: 分离可见资源同步重试和显式同源恢复"`。

### Task 9　跨场景原子热更新、回退与设备重开

**Files:**
- 新建 `P/Private/RenderAssetUpdates.{h,cpp}`、`R/Private/SceneReplacement.{h,cpp}`、`V/RenderUpdateTests.cpp`。
- 修改 `P/Private/{HostAssets.cpp,RenderAssetBinding.cpp}`、`R/Public/{RendererSession.h,SceneResourceSource.h}`、`R/Private/{RenderSceneStore.h,RenderSceneStore.cpp,RendererSession.cpp}`、`H/StageStartup.{h,cpp}`、`T/{FakeFrameBackend.h,SessionTests.cpp}`。

**Interfaces:**
- 实现任务 4 的 `GroupParticipant` 与 `GroupChange`。`RenderAssetUpdates` 由 HostAssets 持有，按产品登记所有活跃绑定的弱引用，按组准备。`StageSession::Refresh(deployment::DeploymentView view, asset::UpdateReason reason) -> Status` 重新打开并显式提交完整同项目、同目标部署，保留启动输入和场景选择契约。
- 新增 `RendererSession::PrepareSceneChange(const SceneChangeDesc&) noexcept -> Result<std::unique_ptr<SceneChange>>`。描述含目标 SceneId、按 MeshId / TextureId 列出的新输入及恢复来源、按 MaterialId 列出的纹理重绑。仅换来源时无上传输入。`SceneChange` 提供 `Validate() const noexcept -> Status`、`Commit() noexcept -> void`，未提交析构即撤销。使用任务 6 的候选协议。

- [x] **9.1** 写 `RenderUpdate.SecondSceneRejects`、`RepackAndRollback`、`ReopenBetweenPrepareAndCommit`、`MaterialChangesTexture`、`LateOldUpload`。两个 World 各自的 RenderScene 引用同一纹理，另设无关组。分别记录原句柄、弱提升、借用、GPU 内容、恢复读批次和资源 ID。

```cpp
EXPECT_EQ(idsAfterReopen, originalIds);
EXPECT_EQ(generationAfterRollback, generationBefore);
EXPECT_EQ(revisions, (std::vector<unsigned>{1, 1, 2, 2, 2, 3}));
EXPECT_EQ(sceneHashesAfterFailure, previousHashes);
EXPECT_EQ(oldBorrowPixel, firstPixel);
EXPECT_EQ(newBorrowPixel, secondPixel);
EXPECT_EQ(oldAttemptCommits, 0U);
EXPECT_EQ(repackUploads, 0U);
```

- [x] **9.2** 运行 `Invoke-StageFiveTest 'RenderUpdate[.]'`，确认当前只有逐文件纹理替换，无法关联组提交。
- [x] **9.3** 在 `SceneReplacement.cpp` 预建每场景变更。覆盖网格布局、现有纹理替换及材质换绑到新建或已共享的纹理。候选新增槽不提前公开，预留引用计数和退休清单。原 MeshId、TextureId、MaterialId 在同身份替换时不变，换到不同纹理身份仅改材质指向。提交使绘制缓存失效，撤销保留原布局、描述符和来源。
- [x] **9.4** 在 `RenderAssetUpdates.cpp` 按实际可见集收齐场景。用 `PreparedPayload::Get<T>()` 读取候选，通过 Hard 父的具体绑定取匹配纹理。候选只在 Prepare 内借用，异步读前拷贝受影响的上传数据并计入暂存预算，或在返回前完成读取。按场景、产品和用途去重。只换批次也准备来源。任一必要准备失败撤销本组全部场景，保留其他组独立提交。
- [x] **9.5** `Validate` 复核绑定集合版本、设备代次、场景及槽代次和上传完成。新可见绑定、World 退出或重开使旧候选失效。宿主单次安全点交换设备、材质依赖及恢复来源。释放旧借用、GPU 分配和旧包提供方分别等待对应保护解除。不得从 Commit 再调用管理器或执行可失败操作。
- [x] **9.6** 在 `StageStartup.cpp` 用部署适配器生成新 AssetSource，复核输入索引与不在本阶段热替换的启动配置，交给 `PrepareUpdate` / `CommitUpdate`。仅在宿主帧间调用，不自动轮询磁盘。部分失败不得用单一 `StageSession::View` 覆盖所有来源。重开经任务 7 回调取得已接纳快照；同设备同场景的 wall 只建一次。校验失败保留暂停和逻辑 ID，修复后可重开。
- [x] **9.7** 运行 `Invoke-StageFiveTest 'RenderUpdate[.]|AssetUpdate[.]|Session[.]|SceneTransfers[.]'`。按首次、失败、成功、同字节迁移、重开、回退核对 1/1/2/2/2/3。分别在失败与成功后重开，删除已无使用者的旧副本批次再重开。验证独立组、重复通知、迟到完成、借用结束及两队列末次完成。
- [x] **9.8** 提交 `git commit -m "feat: 在资产安全点统一切换多场景设备绑定和恢复来源"`。

### Task 10　按消费者交付设备常量、Engine 默认资产和 Shader

**Files:**
- 新建 `Assets/Defaults/{Checker.png,Checker.png.meta,FlatNormal.png,FlatNormal.png.meta,Error.material,Cube.gltf,Cube.gltf.meta,Cube.bin}`、`B/Private/RenderDefaults.{h,cpp}`、`U/RenderDefaultsTests.cpp`。Cube 使用相邻的外部缓冲，复用 wall 的转换链路。
- 修改 `B/Private/{StageRequest.cpp,StageBatch.h,StageBatch.cpp,BuiltinCookCommand.cpp}`、`H/Deployment/Entry.{h,cpp}`、`F/{ForgeBackend.cpp,ForgeSceneResources.h,ForgeSceneResources.cpp}`、`T/{HostTests.cpp,SessionTests.cpp}`。
- 复用 `Source/Developer/AssetTools/Public/AssetCookPlan.h` 的 `CookSelection::DefaultResources` 和 `cmake/PanguTriangleShaders.cmake`。不引入新材质模型。

**Interfaces:**
- 新增可选策略 `renderDefaults`。`consumers` 按需选 `baseColor`、`normal`、`errorMaterial`、`geometry`，`overrides` 按上述角色提供项目 ProductId，`optionalTextures` 列出允许降级的 Texture 身份。未声明保持旧包语义。
- `ToolResult<void> ResolveRenderDefaults(const nlohmann::json& policy, RenderDefaults& result)`。`deployment::Startup` 增加可选 `RenderDefaults`，含解析后的角色到 `deployment::ProductKey` 映射及可选纹理集合。`ForgeSceneResources::CreateDefaults(Renderer&, Queue*) noexcept -> Status`。

- [x] **10.1** 写 `RenderDefaults.ConsumerRoots`、`OverrideOwnership`、`StartupRoundTrip`、`Session.DeviceConstants` 和 `Host.RequiredShaderMissing`。逐项打印实际根和包成员。

```cpp
EXPECT_TRUE(headlessDefaults.empty());
EXPECT_TRUE(serverDefaults.empty());
EXPECT_EQ(overriddenBaseColor, projectTexture);
EXPECT_FALSE(engineDependsOnProject);
EXPECT_EQ(blackPixel, (std::array<unsigned, 4>{0, 0, 0, 255}));
EXPECT_EQ(whitePixel, (std::array<unsigned, 4>{255, 255, 255, 255}));
EXPECT_EQ(defaultSetsAfterReopen, 1U);
EXPECT_FALSE(startWithoutRequiredShader);
```

- [x] **10.2** 运行 `Invoke-StageFiveTest "$stage|Session[.]DeviceConstants|Host[.]RequiredShaderMissing"`，确认策略或设备默认集缺失。
- [x] **10.3** 提供可重建的最小引擎源资产。棋盘基色、平坦法线样本、指向引擎棋盘的错误材质和基础立方体各自持久 ID，遵守现有导入格式。法线仅验证独立默认项选择和载荷，未启用法线消费不选入，不扩展首版着色器。按消费者合并进 `cook.defaults`，保留原显式根，覆盖只改变项目选择。项目选 Engine 内容时显式挂载 `/Engine` 并校验域权限。
- [x] **10.4** 把解析后的配置经 `StageRequest`、`StageBatch` 写入与部署绑定的启动数据。在 `startup` 仅按需写入可选 `renderDefaults` 对象，角色值和可选项用 `{asset,subId}` 表达。`EncodeEntry` / `DecodeEntry` 对未启用项目保持 v1 字节兼容，旧读者遇新字段按原严格规则拒绝，验证新读者能读旧包，拒绝未知角色、重复项、错 Kind、未交付的必需默认、必需 Hard 被列为可选及替代循环。入口、工具回读和移动包检查使用同一规则，Catalog v1 不变。
- [x] **10.5** 在 Forge 开设备后创建 1×1 黑白纹理、最小零缓冲和默认采样器，部分失败逆序释放，关闭和重开随设备退役和重建。复用 FSL 部署，必需 Shader 缺失报启动失败，Headless 不开设备且不选无关默认项。
- [x] **10.6** 运行 `Invoke-StageFiveTest "$stage|$cook|Session[.]DeviceConstants|Host[.]RequiredShaderMissing|^Renderer[.]Headless$"`，核对旧入口回读、默认闭包与 Shader 分离，缺少必需依赖阻止发布。
- [x] **10.7** 提交 `git commit -m "feat: 按图形消费者交付默认资产并随设备创建常量"`。

### Task 11　常驻关键资产并限制可选替代

**Files:**
- 新建 `P/Private/RenderDefaults.{h,cpp}`、`V/RenderFallbackTests.cpp`。
- 修改 `H/StageStartup.{h,cpp}`、`P/Private/{HostAssets.cpp,RenderAssetBinding.cpp,RenderAssetUpdates.cpp}`。沿用 `P/Public/RenderAssets.h`。

**Interfaces:**
- 消费任务 10 的 Startup 数据。ProjectHost 将部署身份转换为运行时 `ProductId`，Application 不依赖 ProjectHost。
- 在 `pg::app::detail` 定义 `DefaultSelection`，包含四个可选角色 ID 和 `std::set<asset::ProductId> OptionalTextures`。`RenderDefaults::Acquire(asset::AssetManager&, const DefaultSelection&) -> Status`、`Substitute(asset::ProductId failed) const -> std::optional<asset::ProductId>`、`Reset() noexcept -> void`。

- [x] **11.1** 写 `RenderFallback.BrokenErrorMaterial`、`OptionalRecovers`、`StrictRequired`。损坏已选的关键材质自身，再用另一个包模拟声明可选的 Soft 纹理缺席、可用及回归失败。

```cpp
EXPECT_EQ(criticalDiagnostics, 1U);
EXPECT_EQ(recursiveLoads, 0U);
EXPECT_EQ(referenceDuringFallback, originalId);
EXPECT_FALSE(originalReportedReady);
EXPECT_EQ(displayDuringFailure, checkerId);
EXPECT_EQ(displayAfterCommit, originalId);
EXPECT_EQ(defaultHoldersAfterClose, 0U);
```

- [x] **11.2** 运行 `Invoke-StageFiveTest 'RenderFallback[.]'`，确认旧实现无法区分必需与声明可选的显示策略。
- [x] **11.3** 启动在交付消费者前按 Kind 去重获取强句柄，持有到全部绑定撤销后、管理器关闭前。关键默认加载失败只报告底层原因一次并撤销新增持有，禁止将自身作为替代。Scene、Prefab、Input、必需材质和 Hard 纹理始终严格。
- [x] **11.4** 只在消费者显示层对明确声明的可选纹理使用已就绪默认。原请求保持真实失败，禁止改写引用、递归替代或触发隐式下载。显式同源重试或成功接纳新来源后重新解析，原件 GPU 准备成功才解除替代。OriginGame 的必需 tile 不能走此路径。
- [x] **11.5** 运行 `Invoke-StageFiveTest 'RenderFallback[.]|RenderBinding[.]|RenderUpdate[.]|StageStartup[.]'`，确认未声明和循环场景拒绝，资源恢复自动替换，关闭无残余持有。
- [x] **11.6** 提交 `git commit -m "feat: 常驻关键默认资产并恢复可选纹理绑定"`。

### Task 12　用桌面独立副本验收可见更新、输入和真实设备恢复

**Files:**
- 新建 `J/OriginAssetFixture.cmake`、`J/Desktop/OriginAssetTests.cmake`、`T/Acceptance/OriginAssetObservation.cpp`、`T/Acceptance/ObserveOriginAssets.ps1`。
- 修改 `T/Acceptance/ObserveWayland.py`、`T/Acceptance/ObserveMac.sh`、`T/CMakeLists.txt`、`H/ProjectLaunch.cpp`、`Tests/SceneGraph/OriginGameDoor.cmake`、`Tests/Renderer/README.md`。
- 复用 `J/Desktop/AssetStageTests.cmake`、`T/Acceptance/ScenePresentation.cmake`、`Projects/OriginGame/Source/OriginGame/{OriginGameModule.cpp,RetainedScene.cpp}` 的观察信号。仅在测试副本接入观察代码。

**Interfaces:**
- `_pangu_prepare_origin_copy(project buildRoot request)` 先用任务 2 的独立目标请求校验，再复用任务 1–3，生成副本、方案、策略和旧包对照。`cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake` 从正式回执启动两个链接模式的 Development 与 Deploy，图形专项参数 `-DverifyGraphics=ON`。
- `StageSession::Refresh`、`RendererSession::Reopen(RendererOpenDesc)` 沿用任务 9。观察器只在测试图链接，记录本轮 PID、目标、模式、批次、产品读数、资源 ID、设备代次、可见提交和关闭次序。运行目录独立于部署目录。

- [x] **12.1** 写 `OriginAssets.RelocatedGame`、`OriginAssets.RefreshAndReopen` 两个 CTest 脚本用例，分别在默认和 `verifyGraphics` 分支执行，加入观察断言，分别用错包、旧帧、错误 PID、第二场景拒绝和旧包重开作为反例。执行脚本应对伪造的成功日志和未换画面的设备拒收。

```cpp
EXPECT_EQ(sceneKey, "/Game/Scenes/origin.scene");
EXPECT_EQ(activePriority, 0);
EXPECT_EQ(wallUploadsPerSceneAndDevice, 1U);
EXPECT_EQ(leftAfterUpdate, leftBefore);
EXPECT_NE(doorAfterUpdate, doorBefore);
EXPECT_EQ(doorAfterRejectedReopen, doorAfterUpdate);
EXPECT_EQ(doorAfterRollback, doorBefore);
EXPECT_TRUE(rendererDrainedBeforeReaderRelease);
```

- [x] **12.2** 运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake`，确认副本不能完成新场景选择、无源运行或观测。先具备可启动脚本和断言，再补生产接线。
- [x] **12.3** 在 `OriginAssetFixture.cmake` 调用正式工具，为测试副本准备 Stage 请求及 `Engine.commit`，使用同轮引擎构建根。双模式构建 `OriginGameForGame`、`OriginGameDeployGame`，读取各自 `LatestReceipt.json`。把完整回执根搬到含空格与中文的隔离目录，启动前使副本作者树、数据库、DDC 和工具不可见。对照启动前后原项目逐文件摘要与 Git 状态，不改动共享仓库原件。确认包不含作者文档、.meta、原始 PNG/glTF/bin 缓冲或构建清单，用户文件不被覆盖。
- [x] **12.4** 在 `ProjectLaunch.cpp` 确保 Stage 的选择键传到 Game 仍为 `/Game/Scenes/origin.scene`，空选择和未命中值原样交给 Game，保留 `retained-scene`。仅在副本启用受控观察，帧间送入预先产出的 A、B、坏候选、同字节重包、回退 A。用第二个真实 RenderScene 的准备拒绝点触发回滚，记录实际 Forge 上传及 Fence。重新打开部署视图校验新批次，不修改已发布文件。手写路径另验 right-panel，检查无源首次加载、用户文件和正常退出。
- [x] **12.5** 用 `OriginGameDoor.cmake` 保留旧门轨迹，并把副本键盘 E、手柄 FaceSouth 的确定性输入回放与原固定步轨迹对照。实窗分别捕获初始、门移动、tile 改色、拒绝后、受控重开后及回退后的同一稳定姿态。以面板内部固定区域的像素分类和位置验证，遮挡、窗口归属、旧帧或无呈现均不能通过。验移动 brick 文件对和 wall 重新转换后的共享与外观。
- [x] **12.6** 从仓库根执行桌面脚本，再执行 `cmake -DverifyGraphics=ON -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake`。常规 CTest 注册独立部署检查，实窗按图形能力单列。Windows D3D12 先过，Ubuntu Wayland Vulkan 和 macOS Metal 依下表复验。原 Modular Editor 另做构建、开旧项目和退出回归。不可用的设备不得折算为实窗通过。
- [x] **12.7** 提交 `git commit -m "test: 验证桌面游戏副本无源部署与设备重开"`。

### Task 13　移动提供方寿命、双模式包与阶段交接

**Files:**
- 新建 `J/Android/OriginAssetTests.cmake`、`J/iOS/OriginAssetTests.cmake`、`V/MobileRenderSourceTests.cpp`。
- 修改 `H/{AndroidGame.cpp,IOSApplication.mm}`、`H/Deployment/{FileSource.h,FileSource.cpp,AssetSourceAdapter.cpp}`、`V/CMakeLists.txt`、`T/PresentationCheck/Observe.ps1`、`Tests/README.md`、`Tests/BuildSystem/README.md`。
- 同步 `wiki/runtime/{assets.md,rendering.md}`、`wiki/foundation/shipping.md`、`wiki/decisions/0042-asset-loading-and-residency.md` 的实施状态与本计划验收记录。保留 ADR 已采纳的决策和历史理由。

**Interfaces:**
- 复用 `_pangu_prepare_origin_copy(project buildRoot request)`、`deployment::MakeAssetSource(std::shared_ptr<const DeploymentView>, module::ModuleCodePin) -> Result<asset::AssetSource>`、`StartStageSession` 与任务 5 的 Drain。移动脚本默认只做编译、最终链接与包检查。Android 增加 `-DverifyDevice=ON -DANDROID_SERIAL=<序列号>`。

- [x] **13.1** 写 `MobileRenderSource.ActivityRetiresDuringRead`、`BundleReopenBeforeHostExit`，通过可阻塞的包成员回调、真实固定文件根和按代次计数的析构观察提供方。进程内关闭后拒绝使用过期回调。

```cpp
EXPECT_EQ(providerReleasesWhileReading, 0U);
EXPECT_EQ(providerReleasesAfterDrain, 1U);
EXPECT_EQ(callbacksAfterShutdown, 0U);
EXPECT_EQ(staleDevicePublications, 0U);
EXPECT_EQ(bundleReadsAfterReopen, expectedUniqueProducts);
```

- [x] **13.2** 运行 `Invoke-StageFiveTest 'MobileRenderSource[.]'`，确认提供方提前释放或缺少受控移动来源。设备脚本另用重复成员、错误目标、损坏 KTX 和上轮回执作拒绝对照。
- [x] **13.3** 在 `AndroidGame.cpp` 使读取上下文保活 Java AssetManager 及所需原生对象，不能跨线程保存局部 JNI 引用。iOS 保留固定 Bundle 来源。`FileSource`、`AssetSourceAdapter` 的回调副本与代码 Pin 同寿命。按停止接纳、撤销 World 与未提交命令、排空上传和在途帧、释放绑定及启动句柄、关闭管理器和 IO、释放读取器及提供方、关闭 Host 的顺序退出。失败分支与正常分支一致。
- [x] **13.4** 复用同平台 `AssetStageTests.cmake` 的 APK / App 打包及最终链接流程。每模式独立回执、路径唯一、入口和 Catalog 摘要、包级输入索引、KTX 和整体网格都按逻辑成员实读。核对目标架构、原生依赖、FSL 字节码状态及工具库排除。Android 设备分支按序列号和回执 APK 摘要安装本次测试副本，按启动标记、PID、窗口和设备代次关联触摸、呈现、后台恢复、显式重开和关闭。单纯 Surface 重建不能证明设备重开。
- [x] **13.5** 运行 `Invoke-StageFiveTest 'MobileRenderSource[.]|Asset(Close|Host|Update)[.]|SceneTransfers[.]'` 和下表移动命令。检查每次状态、提供方释放及旧入口对照，无移动设备时明确记录真机项待验。
- [x] **13.6** 提交 `git commit -m "feat: 保活移动包读取来源并验证游戏副本部署"`。
- [x] **13.7** 在干净提交执行下列跨平台矩阵，逐项归档实际证据，更新规范、任务状态、关键提交及遗留问题。提交 `git commit -m "docs: 归档资产系统阶段五验收与阶段六交接"`。仅在评审和验收通过、必要结论归档且无任务依赖后，核对本计划 SDD 绝对路径并清理该目录。暂停或验收失败时保留。

## 验收矩阵与交接

每行从对应宿主的共享仓库根执行。Windows 先跑；Ubuntu 经 `ssh -o BatchMode=yes moozen-ubuntu` 进入 `/home/moozen/WindowsGit/PanguEngine`，macOS 经 `ssh -o BatchMode=yes moozen-macos` 进入 `/Users/moozen/WindowsGit/PanguEngine`，不复制引擎源码。平台脚本在本机 BuildRoot 生成受测项目副本。Ubuntu 依[桌面指南](../../misc/unlock-ubuntu-screen.md)核对 seat0、唤醒解锁并在结束后恢复锁屏；仅在指南规定情形按[虚拟显示指南](../../misc/ubuntu-wayland-virtual-display.md)隔离验证，明确保留原生待验。Android 按[真机指南](../../misc/unlock-android-screen.md)操作。

| 层次 | 命令与通过条件 |
| --- | --- |
| 三桌面宿主 | 将 `HOST` 替换为 `windows`、`linux`、`macos`，依次运行 `cmake --preset HOST-tests`、`cmake --build --preset HOST-full`、`ctest --preset HOST-full --no-tests=error --output-on-failure`。确认新套件实际列出、旧工具/SceneGraph/Input/Renderer/Asset 回归和测试分类通过。按宿主记录实际测试集合 |
| 旧入口与副本 | `cmake --preset HOST`、`cmake --build --preset HOST --target PanguEditor`，按[窗口验收](../../../Tests/Window/README.md)验证旧 Editor 加载、操作与退出。`cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake` 保留原夹具，任务 12 两条命令覆盖新副本。若已由同一图 CTest 完整执行，引用该轮结果 |
| Android | Windows 执行 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake` 与 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/OriginAssetTests.cmake`。获授权真机再执行 `cmake -DverifyDevice=ON -DANDROID_SERIAL=<序列号> -P Tests/BuildSystem/ProjectIntegration/Android/OriginAssetTests.cmake`，Modular、Monolithic 各验包内读取、触摸、SurfaceFlinger 呈现和设备重开 |
| iOS | Mac 执行 `cmake -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake` 与 `cmake -P Tests/BuildSystem/ProjectIntegration/iOS/OriginAssetTests.cmake`。两模式分别报告编译、最终链接和 Bundle 结构。签名、安装、呈现与交互仅按实测记录 |
| 受控压力 | 在 Windows 已构建图执行 `ctest --preset windows-full --repeat until-fail:50 -R 'SceneTransfers[.]|RenderUpdate[.]|MobileRenderSource[.]' --no-tests=error --output-on-failure`。记录上传与释放数、峰值、迟到通知及失败轮次，不混加根与内层计数 |

[Tests 记录规则](../../../Tests/README.md#平台验证与验收记录)适用于每项。记录提交与 tree、命令、配置、工具链、链接模式、设备/驱动、用例数、耗时、跳过和每次重试。Windows 的 `Host` 与 `SceneRecovery` 用例仅在实际注册它们的图计数。区分 GTest 假后端、真实 Forge 对象、实窗像素、移动包和真机。相同已测 tree 整合且远端基线未变时复用全量结果，核对提交关系和工作区，仅对具体风险补测。

**交接判据**　任务 1–3 提供可恢复的迁移方案和目标 Cook 证据。任务 4–9 证明同字节迁移、失败隔离、重开与旧持有释放。任务 10–11 证明默认资源闭包及替代边界。任务 12–13 给出实际无源副本和平台证据。设备不足时列明缺口，不能宣称五平台完成。阶段 6 继续验证真实预览与 PIE 同步、错拖后的文档和撤销栈、正式迁移及退役；本阶段两 World 结果不替代编辑器验收。

## 执行记录

**任务 1 已完成**　2026-12-29，Windows，`df0d23e4`、`25adc79c`。迁移组先因缺少接口失败，补实现后通过。评审发现相对路径导出边界、父路径冲突及缺失登记调用点三处问题，回归先红后绿，复审通过。Windows AssetStage 根组 1/1，内层 58/58，最后一次样式修改后迁移组 6/6。clang-format 通过，clang-tidy 保留 toml++ 聚合头、既有夹具和 STL 提示。任务 3 已按两份真实 glTF 的缓冲引用修正重转集合。

**任务 2 已完成**　Windows，`b7525da6` 的 BuiltinCook、AssetStage、Forge Cook 根组 3/3，内层分别 22、59、12 项通过。副本 8 个产品，实际转换 2 个网格和 2 张纹理，冷缓存 Catalog 摘要一致。`b210210a` 补请求祖先目录保护和四处代码位置校验，红绿后定向迁移 8/8、RealDoor 1/1，复审通过。格式通过，静态检查保留 STL 和既有夹具提示。待桌面消费图复核窗口默认值。

**任务 3 已完成**　Windows，`0ab8c112`。首轮旧发布同步超时，重试通过。千纹理和逐写入点中断并发均超 300 秒，隔离新增用例后保留原时限，三个根组通过，内层分别 22、60、16 项。`d41eb359` 增加暂存归属和候选改名边界的恢复，定向 Stage 5/5、迁移恢复 5/5，复审通过。格式通过，静态检查保留 STL 和旧头文件提示。未模拟断电和跨卷。

**任务 4 已完成**　`15713800`，Windows，无窗口资产定向 54/54，三个资产测试目标 115/115，复审通过。两组范围重叠。格式和定向静态检查通过，首次红灯构建出现已有 XInput 链接提示。组准备只临时借用候选，重读在宿主安全点进行。

**任务 1–3 跨平台补验**　`d41eb359` 版本的 Ubuntu、macOS 真实 Cook 测试在 libc++ 下无法编译，Mac 另有四项独占写入失败。`7603068f` 改用字节视图与原有独占写接口。Windows、Ubuntu、macOS 的 PanguBuildTool 与 PanguBuiltinForge 子图分别定向验证 AssetMigration 8/8、OriginMigrationCook 2/2。Ubuntu 与 Mac 另跑 MigrationRecovery，各 5/5。跨平台修复复审通过。

**任务 5 已完成**　`aba0c096`，Windows 定向 54/54，Renderer 回归 80/80，范围重叠。先因缺少接口失败，补测又发现无所有权的别名指针及窗口退役期间通知未收取，修正后通过。格式、定向静态检查及评审通过，保留已有 XInput 链接提示。受控后端验证了跨代读取、录制撤销、双队列完成和设备丢失，真实 Forge 提交和 Fence 由任务 6 验证。

**任务 6 已完成**　`c5dfc32c` 增加受保护的内存输入、Forge 上传和稳定槽恢复。先缺少重载，补测发现同步输入领取和文件就绪状态遗漏，修复后 Windows Renderer 86/86，Ubuntu 73/73，macOS 通过 73 项、跳过 Metal GPU 读回 1 项。`c9018f50` 修复评审发现的无窗口退役积压，两项新增回归先失败，修复后三桌面定向各 37/37，Windows D3D12 Host 3/3。格式和定向静态检查通过，复审通过。实际设备验证了上传和受控重开，未注入真实设备丢失或验收窗口像素。任务 5 的三桌面补验中，Ubuntu 初次宽筛选命中旧输入测试，重建相关目标后 40/40，macOS Renderer 定向 29/29。

**任务 7 已完成**　`8ce706bc` 保留类型化产品身份，按首次可见申请并复用逻辑槽。新用例因缺少身份接口先失败。补齐宿主登记、目录排序与主产品测试数据后，Windows、Ubuntu、macOS 定向各 52/52，含在途换绑、失败回滚、跨 World 隔离、旧绘制和真实 DDS/KTX 无窗口装配。Windows `Renderer.Headless` 在提交前被脏树版本锁拒绝，提交后保持覆盖关闭，独立复验 1/1。评审和格式检查通过。静态检查保留 AssetRef 和既有 ECS 测试未改行提示。

**任务 8 已完成**　`96ee55c1` 区分帧同步、缓存故障和显式同源重试。首次显示后读取失败曾导致帧循环退出，改为暂停并按最新 World 恢复。`9b56ce13` 修复排队等待者错过重试及暂时预算不足后无法恢复。`649a7bae` 修复 Hard 组撤销自身预留后反复读盘，验证连续 60 帧无额外读取，257 个冷项预载一项后余下 256 项成功装配。两轮回归先红后绿，复审通过。Windows 扩测 153/153，末轮三个预算与槽位用例各过 20 轮。Ubuntu、macOS 扩测各 147/147。格式通过，静态检查保留既有 AssetRef 提示，真实设备与新来源切换另验。

**任务 9 已完成**　`0c971ea9` 实现部署刷新、跨场景组提交和逐产品来源恢复。验证第二场景拒绝后两处维持原绑定，换包、重开、回退的 Revision 依次为 1/1/2/2/2/3。`feda3755` 修复纯来源迁移阻挡 Soft 换绑及两个独立材质重复上传同一新目标的问题。红灯复现后一次刷新只准备和发布一份纹理，撤销、重开、最终释放及过期来源竞争均通过。Windows 定向 171/171，Ubuntu、macOS 相关筛选各 103/103。格式和复审通过，静态检查保留既有 AssetRef、SessionTests 诊断。这里使用受控后端，实际多场景画面由任务 12 验收。

**任务 10 已完成**　`2996d3e4` 接入按需默认资产、设备常量与新场景入口的必需 Shader 检查。Windows Renderer、D3D12 Host、RenderUpdate 112/112，Headless 1/1。BuiltinCook 与 AssetStage 内层分别 22/22、63/63。Forge Cook 18/19，逐写入点迁移恢复两次超时。`0162221f` 修复未打包的内置非纹理产品被列为可选纹理的问题，先红后绿，策略与部署读取 10/10，复审通过。重建 Forge 后单独串行验证默认资产及迁移恢复 2/2，后者 199.78 秒，未调整原 300 秒限制。Ubuntu、macOS 策略各 3/3，真实默认资产转换各 1/1，Renderer、热更新和启动各通过 105 项，Mac 另跳过一项 Metal 读回。格式通过，静态检查保留已有提示。移动入口编译和设备专项待验。

**任务 11 已完成**　`357b1815` 接入关键默认资产的常驻、显式可选 Soft 纹理替代及跨场景恢复。补测发现同轮重复恢复会提前换回原件，已修正。`9b57260c` 修复替换最后一个旧实体后无法恢复，以及可选诊断遮蔽必需项重试凭证。两项回归先红后绿，复审通过。Windows 定向 54/54，Ubuntu 与 macOS 含旧绘制和资产宿主的筛选各 68/68。格式通过，静态检查保留既有 AssetRef 提示。任务 10 的内置类型修复另在 Ubuntu、macOS 验证策略与部署读取各 10/10。

**任务 12 已完成，实窗能力分列**　`50b789f2` 修复真实迁移包仍默认 Hard 的问题，更新场景分析缓存。工具回归 79/79，Forge 5/5。`6fecd04a` 交付独立副本，修正旧绘制键与热更新时的输入校验。三桌面均通过 Modular、Monolithic 的 Development、Deploy 搬移启动。Windows D3D12、Ubuntu 原 GNOME 会话内嵌套 Sway/Vulkan 四包均完成手写绘制及主场景 7 阶段取色、拒绝后重开和回退，Ubuntu 复锁。Windows 旧门轨迹内层 8/8，Windows 和 Ubuntu 旧 Modular Editor 交互通过。E 与 FaceSouth 的副本轨迹使用固定步回放，未验实体手柄。Mac 旧编辑器链接通过，预检缺图形会话、权限、Metal 设备及 Shader 工具，实窗待验。`98f2be72` 补齐末次 Fence 与作者 schema 拒收，四包日志回放通过，拒绝 48 条异常记录及 schema 泄漏，复审通过。

**任务 13 已完成**　`42fa51f5`、`ac366697` 使包读取上下文在退役后拒绝新请求，等待已借出的读取器释放。新增用例先因缺少接口失败，随后 Windows 定向 48/48、Ubuntu 42/42。评审发现触摸与呈现可能错配，静态工具库也可能漏检。`e5150d80` 逐事件检查设备、图层和时间戳，并展开最终链接的响应文件。离线回放拒绝 11 个异常事件序列和两种模式合计 8 个异常链接，复审通过。

Windows 按矩阵验证旧 Android 暂存入口和新副本。`0d8fa454` 和 `cb643212` 的 arm64 agdkDebug 均完成最终链接和验包。Monolithic、Modular 分别核对 26、39 个逻辑成员，各含 2 张 KTX、2 个网格和 10 份 FSL 字节码。两种模式均拒绝重复成员、错误目标、损坏纹理和过期回执。

`185fe9c3`（tree `3c0233e0858da543ec1a59311d4dd7508a1429a1`）归档真机结果，统一设备选择并支持手动安装和触摸。收尾时离线复验了 ADB 选择、CMake 序列号检查、脚本与文档示例语法、scrcpy 复用。观察脚本的自动和手动流程均通过模拟回放，16 组异常全部拒绝。此轮未重新构建或安装 APK。

**任务 13 Android 真机补验通过**　2026-12-30，Windows 构建的 `cb643212`（tree `6f50c5b417238cbadf8102afda1355143921c210`）arm64 agdkDebug 副本，使用工作区更新后的 [Observe.ps1](../../../Tests/Renderer/PresentationCheck/Observe.ps1) 按[手动安装后续验](../../../Tests/BuildSystem/README.md#手动安装后续验)执行 `-UseInstalledApk -ManualTouch`。小米 23127PN0CC，Android 16，Adreno 750，Vulkan 驱动 512.762.1，1200×2670。两模式均核对回执、本地 APK 与已安装 base.apk 的完整 SHA-256。

| 模式 | APK 摘要前缀 | 启动标记 | 启动至关闭（含等待点击） | 结果 |
| --- | --- | --- | --- | --- |
| Monolithic | `ff150610` | `d1f33e4bb27146de9482c679` | 82.64 秒 | 通过 |
| Modular | `ba06af82` | `31db3abfd38e47ad8fe28f28` | 16.01 秒 | 通过 |

两次均在手机屏幕上手动按下并松开，验证了场景映射、触摸后呈现、后台恢复后重建窗口、同一窗口内渲染设备从第 1 代重开至第 2 代、来源仅释放一次及宿主正常关闭。每次运行的 5 组 SurfaceFlinger 采样均有递增的呈现时间戳。未做像素比对或真实设备丢失注入。

此前无线 ADB 中断，重连后系统拒绝安装，改从 Download 手动安装。首次焦点检查失败后补查 Android 16 的显示焦点，并排除投屏附加显示的空焦点。ADB 和 scrcpy SDK 注入被拒，首次手动等待及投屏尝试超时，最终按提示在真机操作通过。复验保留原有事件顺序、进程、窗口与呈现检查。

## 平台验收与阶段 6 交接

2026-12-29 至 30 日，`feat/asset-stage-five` 基于 `d2be8a85`。按[验收矩阵](#验收矩阵与交接)执行桌面 Release Modular 宿主的 Full 和独立 Game 双模式专项。各宿主共享源码，隔离构建目录，项目版本锁开启，本地覆盖关闭。Unix 验收进程使用与 Windows 检出一致的 `core.autocrlf=true`，关闭可选索引写锁。

首轮 Full 从 `9470a3df`（tree `1a241bcd60755e96f4c7644f351cb59b035e4ac1`）开始。下表分列首轮和后续复验，期间有代码修复，不能合计为同一 tree 上一次全绿。

| 宿主与工具链 | 首轮 Full | 原时限复验 |
| --- | --- | --- |
| Windows x64，Clang 23.1.5，CMake 4.4.3 | 938 项，929 通过、9 失败，8748.97 秒 | `ctest --preset windows-full --parallel 1 --rerun-failed --no-tests=error --output-on-failure` 通过 9/9，1489.01 秒，覆盖工具、日志、测试发现、项目切换与配置矩阵 |
| Ubuntu x64，Clang 23.1.0，CMake 4.4.2 | 912 项，910 通过、2 失败，13680.15 秒 | 重建后按 `BuildTools.PanguBuildTool.AssetStage`、`Window.IndependentProject` 串行复验 2/2，2016.32 秒，结束后恢复锁屏 |

Ubuntu 暴露了 Framework 目录按普通文件独占改名的问题。`0d8fa454`（tree `eb5a0e5a895ccbb83fd77bc5de9b39db19a65e9b`）改为按目录提交，Ubuntu 的 Framework 与并发读取定向 5/5，AssetStage 内层 68/68。另一次并发读失败在修正前单独复验 71 次均未复现。独立项目首轮出现 Wayland 指针错误，原包及重建后均正常退出，未改指针实现。Windows 发布定向 17/17，AssetStage 两次发现超时后通过，内层 64/64。两桌面均已验证原暂存入口、独立副本与旧编辑器，实窗环境见任务 12。

**整分支评审与回归**　`e541b230` 为已可见材质准备尚未加载的 Soft 目标，处理多个材质同时离开共享槽。复审发现 Soft 与 Hard 跨组离开后仍可能残留零引用槽，删去旧纹理再重开即可复现。`cb643212` 按提交后的引用数退役，另有用户时保留并更新纹理。覆盖预算不足、第二场景拒绝、第三方持有及重开。

按 `^PanguAsset(Domain|Loader|Host)?Tests[.]|^PanguRendererTests[.]|StageStartup[.]|WorldRenderScene[.]` 筛选，Windows 在提交前构建最后一轮修复并通过 286/286（83.29 秒），Ubuntu 在 `cb643212` 通过 272/272（5.62 秒）。两桌面双模式各四包实窗复验通过。Windows 脚本启动锁定 `e541b230`，构建期间重新编译了两处运行时修复，Ubuntu 锁定 `cb643212`。Windows 定向 clang-tidy 保留已有 AssetRef 提示。

**压力与呈现**　Windows 按矩阵先跑 27 项各 50 轮，扩充后 32 项各 50 轮，共 1600 次，19.51 秒，无失败轮次。跨代重号用例每轮登记两个上传，重复旧回报只释放一次旧输入，新输入保留到自己的确认。两代移动读取提供方各释放一次。独立 AssetHost 的 ForgeDds、ForgeKtx 预算峰值各 3604 字节，未采集整个进程和显存峰值。Windows D3D12 使用 Radeon RX 580 2048SP，驱动 31.0.12029.10015。首轮 Full 各主场景日志有 4 次网格上传、14 次纹理上传，Modular 的 Development、Deploy 各有 305、161 条 Fence，Monolithic 各有 220、206 条。Ubuntu Vulkan 使用 GTX 1050 Ti，驱动 580.196.07。

**范围外记录**　macOS 14.8.9 x86_64（Clang 23.1.2，CMake 4.4.3）在 `0d8fa454` 的 Full 共 877 项，852 通过、3 跳过、22 失败，25588.56 秒。缺图形会话和 Metal 条件，5 项原生窗口失败，另 17 项降并发复验仍有 13 项失败。`cb643212` 定向 273 项中 1 项 Metal 读回跳过，后续独立项目复验未取得完整结果。iOS 在 `9470a3df` 使用 iPhoneOS 18.2 SDK 完成 arm64 Release 最终链接及包结构检查，两模式分别 15、28 个成员，无 Metal 字节码，未签名、安装或运行。以上均不计入本次通过范围。

**阶段 6**　正式 `Projects/OriginGame` 保持原样。迁移副本窗口为 OriginGame 640×480，旧项目未显式配置时为 Pangu Application 720×480。正式迁移前应分别核对采样配置和窗口设置，继续验证编辑器预览、PIE 同步、错误拖放及撤销栈，交接完成前保留旧入口。
