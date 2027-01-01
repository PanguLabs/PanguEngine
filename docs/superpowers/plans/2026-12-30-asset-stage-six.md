# 资产系统阶段 6　编辑器联调、OriginGame 正式迁移与旧路径退役 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让编辑器在可保存、可撤销的作者文档上工作，让预览、PIE 与独立 Game 使用一致的产品身份，在正式项目与夹具通过验收后退役逐项登记和旧资源加载路径。

**Architecture:** Editor Core 叠加只读 Registry 快照与工作区修订，Frontend 负责交互和后台请求，项目宿主打开经过验证的开发包。每个 EngineHost 使用一个 HostAssets，预览与 PIE 通过各自的 World 消费同一组已接纳产品。先用迁移副本完成纵向验收，再用同一套验收切换正式项目，保留历史输入和恢复测试。

**Tech Stack:** C++23、Clang、CMake 4.0+、Ninja、GoogleTest、CTest、Dear ImGui、flecs、Taskflow、The Forge、Stage v1。

**Spec:** [资产编辑器设计](../specs/2026-12-26-asset-editor-design.md) · [资产系统设计与分期](../specs/2026-12-25-asset-system-design.md#迁移与回退) · [OriginGame 验收样例](../specs/2026-12-25-asset-system-design.md#origingame-验收样例) · [阶段 5 交接](2026-12-29-asset-stage-five.md#平台验收与阶段-6-交接) · [编辑器职责](../../../wiki/runtime/asset-editor.md) · [ADR-0044](../../../wiki/decisions/0044-asset-editing.md)

## Global Constraints

- 基线 `eaa44e5a`，分支 `feat/asset-stage-six`。已完成正式迁移与旧生产入口退役，验收范围及遗留项见[阶段六交接](#阶段六交接)。规格为 Partially Frozen，本文新增签名是实施选择，不代表接口已全部冻结。
- 按[工程规范](../../../AGENTS.md)、[C++23 规范](../../../wiki/foundation/cpp-guidelines.md)与[测试规范](../../../Tests/README.md)执行。C++ 无异常，保留 RTTI，可失败接口标 `[[nodiscard]]`，仅 Runtime 定义 `Pangu::` 别名。修改的 CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)` 并检查目标平台编译器。
- 只有编辑器发起的明确新建自动分配 UUID。原生文档内嵌身份，外部源与 `.meta` 成对操作。Engine 和 Plugin 根只读。浏览与诊断不依赖可写缓存，未保存文档不进入正式构建。
- 沿用 Stage v1、`/Game`、`/Game/Scenes/origin.scene` 和 `{asset, subId}`。场景、Prefab、输入文档版本为 2，主产品 `subId = 0`。Project、源资产、产品、管理器实例、Generation 和 Revision 分开校验。
- 磁盘发布、运行时接纳、GPU 就绪分别记录。只有 Asset Manager 能提交更新。Prepare → Commit → Notify → Retire 按依赖组执行，允许无关组成功。回调不得递归提交，旧借用与在途 GPU 命令按各自完成证据退役。
- Texture、Material 自动更新。首版 Mesh 采用宿主统一的重启策略，Scene、Prefab、InputMapping 的实例化变化重启 PIE 生效。已启动的模拟不因编辑被重建。PIE 默认严格，显式替代只允许符合策略的缺失；独立 Game 读取已发布 Recipe。
- 正式 Shipping 必须显式触发。任务 16 前禁止写正式 OriginGame。禁止放宽 `migrate-assets apply` 的 `Copy` 约束、在发布失败后回落旧表或静默更换身份。无资产的空壳工程仍可启动。
- 本阶段覆盖 T09 的公共更新接口和受控第二来源；真实 DLC 挂载、插件工具进程由阶段 7 接入。阶段 8 的归档、流送、远端传输不在本计划。阶段 5 的平台豁免不自动沿用。

## Review Focus

1. **扫描后被替换的目录**。确认导入后父目录变为越根链接或目标被抢占，不得写入外部或覆盖新文件。任务 4。
2. **保存竞争**。外部工具同长度改写并恢复时间戳，作者再保存时保留磁盘新版本与本地脏内容。任务 3。
3. **过期拖放**。拖动中切换场景或同路径换了身份，放下时文档、选择和 Undo/Redo 均不动。任务 6。
4. **异步结果跨会话**。关闭后立刻重开相同场景，即使修订号相同也丢弃旧回报，不能解引用已销毁的 World。任务 8。
5. **部分接纳**。同一批中纹理上传失败而无关组成功，重开仍使用各自最后一次成功的来源，新材质和新 PIE 不能混读。任务 9、10、12。

---

## 文件职责与依赖

路径从仓库根展开。`X/Foo.{h,cpp}` 表示两个文件。每任务新增的翻译单元和测试都随该任务加入所属 `CMakeLists.txt`，沿用现有平台条件、运行库、标签与工具组。`pg::editor` 下的 `Status` 是编辑错误类型，以下显式写 `pg::Status` 的位置使用引擎错误。`Path` 统一指 `std::filesystem::path`，`Product` 指 `asset_tools::ProductId`，Runtime 始终用 `asset::ProductId`，通过已有 ID 字节规则转换。

| 缩写 | 目录 | 文件职责 |
| --- | --- | --- |
| C、F | `Source/Editor/SceneEditor/Core`、`Source/Editor/SceneEditor/Frontend` | Core 的 EditorAssetIndex、SceneWorkspace、ScenePlaySession 负责作者态。新建 AssetEdits、AssetDrop、PreviewBuildQueue。Frontend 的 EditorPanels、EditorRuntime、PlayInput 接入新建的 AssetBrowser、PreviewWorker |
| A、B | `Source/Developer/AssetTools`、`BuildTools/PanguBuildTool/Private` | 提取共享编辑分析和项目策略。工具生成、验证开发包，沿用 MigrationJournal |
| E、I | `Source/Runtime/ECS`、`Source/Runtime/Input` | v2 文档编解码、场景合成和 Play 时读取映射 |
| R、L、H | `Source/Runtime/Asset`、`Source/Runtime/Application`、`Source/Runtime/ProjectHost` | 管理器事件和持有关系、渲染准备、宿主来源与启动。Editor 通过传入的回调访问宿主，Runtime 不依赖 Editor 或 AssetTools |
| T、V、U | `Tests/SceneGraph`、`Tests/Asset`、`Tests/BuildTools/PanguBuildTool` | 编辑器 Core、Frontend，运行时组提交，迁移与真实 Cook |
| J、O | `Tests/BuildSystem/ProjectIntegration`、`Projects/OriginGame` | 迁移副本和正式包对照，正式项目只在任务 16 切换 |
| 构建与契约 | `cmake`、`Templates/Android`、`wiki/runtime` | 消费图、打包、旧路径移除与实施状态 |

按编号实施。1 固定旧输入，2–6 完成作者工作流，7–10 打通开发包与宿主，11–13 在副本联调，14–16 切换项目，17–18 退役与归档。先在副本上证明所有消费者可用，后续再移除旧入口。每项单独评审，任务 13 和 16 是跨层验收点。

## 共同执行方式

Windows 从仓库根运行 `cmake --preset windows-tests`，接线变化后重新配置。以下函数用于每项红绿验证，传入的是 CTest 正则。工具组运行外层 CTest，同时查看内层结果确认具体新用例被执行。不得把空筛选、旧二进制或环境错误当作红灯。新增接口缺失或指定断言失败才是有效红灯。绿灯要求构建成功、新用例实际列出、无失败或意外跳过。

```powershell
function Invoke-StageSixTest([string]$Pattern) {
    cmake --build --preset windows-full
    if ($LASTEXITCODE -ne 0) { throw "构建失败" }
    ctest --preset windows-full --no-tests=error --output-on-failure -R $Pattern
    if ($LASTEXITCODE -ne 0) { throw "验收失败" }
}
$stage = '^BuildTools[.]PanguBuildTool[.]AssetStage$'
$cook = '^BuildTools[.](PanguBuildTool[.]BuiltinCook|PanguBuiltinForge[.]Cook)$'
```

- T 中 Core 与 Frontend 测试分别加入 `PanguSceneEditorCoreTests`、`PanguSceneEditorFrontendTests`，V 的组提交用 `PanguAssetDomainTests`，U 的 Stage 和真实 Forge 分别用 `PanguAssetStageTests`、`PanguForgeCookTests`。有子进程、线程、图形或实机依赖的测试按实际依赖分组，禁止塞进纯无窗口单元组。示例断言里的局部量由同一步的夹具操作取得。
- 每个提交步骤先在本计划记录勾选、首次失败、命令、结果与遗留项。仅 `git add --` 本项文件、对应接线和计划。对改动的自有 C++ 执行 `clang-format --dry-run --Werror` 和 `clang-tidy -p` 加所属目标编译数据库目录及翻译单元。检查 `git diff --cached --check` 和 `git diff --cached --stat` 后提交。实际提交号在下一次计划更新中补记。
- 需要 `Engine.commit` 的集成脚本只在已提交干净树执行，关闭本地覆盖。先用不依赖版本锁的断言完成红绿并提交，再执行脚本，失败则在同一任务修正、复验，未通过不进入依赖项。临时记录只放 `.superpowers/sdd/2026-12-30-asset-stage-six/`。正式测试不得依赖该目录。

### Task 1　固定升级输入，隔离生产项目与历史测试

**Files:** 新建 `U/Fixtures/OriginV1/` 和 `J/PrepareOriginUpgrade.cmake`。修改 `U/{CMakeLists.txt,AssetMigrationTests.cpp,MigrationFixture.h,MigrationRecoveryTests.cpp,OriginMigrationCookTests.cpp}`、`J/OriginAssetFixture.cmake`。

**Interfaces:** 消费 `pg::build::InspectMigration(const Path&) -> ToolResult<MigrationPlan>`。新增 `pangu_prepare_origin_upgrade(buildRoot)`，在全新 `buildRoot/Copy` 生成可构建副本，返回父作用域 `originProjectId`。现有 `_pangu_prepare_origin_copy(project buildRoot request)` 暂时委托给它。

- [x] **1.1** 在 `AssetMigration.FrozenOrigin` 对冻结输入执行盘点，`ASSERT_TRUE(plan); EXPECT_TRUE(plan->Conflicts.empty()); EXPECT_EQ(plan->Textures.size(), 2U); EXPECT_EQ(plan->Meshes.size(), 2U);`。核对两个纹理字段、覆盖位置、4 个 C++ 调用点、右面板额外纳入理由，以及原目录逐文件摘要不变。
- [x] **1.2** 运行 `Invoke-StageSixTest $stage`，确认找不到冻结夹具或仍从可变项目读取。
- [x] **1.3** 固定 `eaa44e5a` 的 `O/Project.toml`、`Assets/`、`Source/OriginGame/OriginGameModule.cpp`、`Tests/DoorTrajectoryTests.cpp` 为测试数据。将这两个 C++ 文件作为文本样本存放，构造副本时还原文件名，避免作为编译源被发现。其余未改动的构建入口、Shaders、门逻辑等在测试工作区从正式项目补齐，明确列出允许复用的文件，禁止合入正式新版 Assets 或策略。U 的三个读者统一改用该夹具。
- [x] **1.4** 从 J 提取隔离升级流程，逐项检查 export、apply、独立验证请求、批次与回执摘要，失败保留记录。另以恢复后重新执行、作者中途改写、目标已占用验证不会覆盖已有数据。
- [x] **1.5** 运行 `Invoke-StageSixTest "$stage|$cook"`，确认 FrozenOrigin、MigrationRecovery、OriginMigrationCook 与原有恢复矩阵通过，两次放置共享 wall，真实转换仍为 2 网格、2 纹理。
- [x] **1.6** `git commit -m "test: 固定资产升级样本并隔离正式项目"`。

### Task 2　统一作者策略与多根只读索引

**Files:** 新建 `A/Public/{AuthorProject,AuthorManifest}.h`、`A/Private/{AuthorProject.cpp,AuthorPolicy.h}`、`H/Deployment/RenderRoles.h`。修改 `A/{CMakeLists.txt,Public/AssetScan.h}`、`B/{StageRequest,BuiltinCookCommand}.cpp`、`B/RenderDefaults.{h,cpp}`、`B/{MigrationDocuments,MigrationJournal}.h`、`C/{AssetRegistryView,EditorAssetIndex}.{h,cpp}`、`F/EditorPanels.cpp`、`H/Deployment/Entry.h`、`T/AssetRegistryParityTests.cpp`、`U/StageCommandTests.cpp`。

**Interfaces:** `asset_tools::ReadAuthorProject(const Path& manifest, const Path& policy, std::string_view target) -> asset_tools::Result<AuthorProject>`，复用 `AssetBuildTask.h` 的错误类型。`AuthorProject` 拥有 ProjectId、规范根、挂载、域、Schema、初始映射、预设和选择规则。`AuthorProject::Scan() const & -> ScanRequest` 在调用时生成借用视图。`EditorAssetIndex::RefreshAuthor(const asset_tools::AuthorProject&) -> pg::Status`，`Disk() const -> const asset_tools::RefreshResult&`，`Epoch() const noexcept -> std::uint64_t`。

- [x] **2.1** `AssetRegistryParity.AuthorPolicy` 使用同名 Game、Plugin 纹理、只读 Engine、无写权限缓存。比较工具与 Editor 的规范键、ID、产品、边、错误位置与有效设置。`EXPECT_EQ(matches.size(), 2U); EXPECT_EQ(afterWrites, 0U); EXPECT_FALSE(stale.CanCheckDeletion());`。增加越根、重复 ID、旧新混合字段、损坏 Schema 和未完成迁移对照。
- [x] **2.2** `Invoke-StageSixTest 'AssetRegistryParity[.]'`，确认当前 Editor 无法从策略构造同一视图。
- [x] **2.3** 将 `ThirdParty::TomlPlusPlus` 作为 PanguAssetTools 的私有依赖，分别核对独立 BuildTool 与 Editor 子图。提取 Stage 与 Editor 共用的纯作者策略解码。统一 `Project.toml` 的非零 ID、`AssetStage.json` 相对根、Owner、`sceneSchema`、`initialMappings` 顺序及目标设置。明确写权限来自宿主的 Project 根白名单，禁止配置扩大权限。目标工具、输出目录和批次仍由 BuildTool 验证。
- [x] **2.4** 用 `AssetRegistryView::Refresh(const asset_tools::ScanRequest&)` 和 `RegistrySnapshot` 建立 Editor 行。逐项保留 Kind、身份状态、源诊断、构建状态、标签与设置来源。保留缺失伴随文件和无效源行。扫描失败保留旧快照并标记 Stale，刷新或失效递增 Epoch。旧项目入口单独保留到 17。
- [x] **2.5** `Invoke-StageSixTest "AssetRegistryParity[.]|AssetIndex[.]|$stage"`，确认缓存关闭和只读结果一致，目录恢复后无需触碰引用者即可清除诊断。
- [x] **2.6** `git commit -m "feat: 统一编辑器与构建工具的作者资产视图"`。

### Task 3　v2 文档、内存覆盖与并发保存

**Files:** 修改 `E/Public/SceneContent.h`、`E/Private/SceneContent.cpp`、`E/Private/Content/SceneDocumentCodec.{h,cpp}`、`C/{SceneWorkspace,SceneDocumentSession,SceneSourceFile}.{h,cpp}`、`A/Private/NativeAssets.cpp`。新建 `C/AuthorReferences.{h,cpp}`、`T/AuthorDocumentTests.cpp`。

**Interfaces:** 新增 `scene::DecodeDocument(std::string_view bytes) -> std::expected<SceneDocument, ContentIssue>`、`scene::EncodeDocument(const SceneDocument& document) -> std::expected<std::string, ContentIssue>`。`SceneWorkspace::Revision() const noexcept -> std::uint64_t`，`Register(scene::AssetId id, const Path& path, scene::DocumentKind kind) -> editor::Status`。`FindAuthorUses(const EditorAssetIndex& index, const SceneWorkspace& workspace, scene::AssetId id) -> pg::Result<std::vector<AuthorUse>>`，每个 AuthorUse 记录来源键、字段位置、磁盘或内存、引用原因。

- [x] **3.1** `AuthorDocument.RoundTripAndConflict` 在 1020 放置改材质并撤销、重做，外部同长度改写且恢复 mtime 后保存。`EXPECT_FALSE(workspace.Save(root)); EXPECT_TRUE(workspace.IsDirty(root)); EXPECT_EQ(diskAfter, externalBytes); EXPECT_TRUE(workspace.CanUndo());`。另验 v2 重开保持精度、未知字段诊断和覆盖目标，失败不增修订。
- [x] **3.2** `Invoke-StageSixTest 'AuthorDocument[.]'`，确认当前编解码版本或保存冲突断言失败。
- [x] **3.3** 经已有 `DecodeSceneSource` 与共享字段编码写回原生 v2，保持 Recipe 编码独立。在 `SceneDocumentSession::OpenScene(std::string_view key, DirtyChoice choice)` 以规范键查 ID，注册所有所需 Prefab 和场景，允许打开尚未列入发布根的合法场景。按 ID 打开，验证 Kind、根与磁盘身份，复用 `SceneWorkspace::Apply(const EditTransaction&)`。提交、撤销、重做递增工作区修订，单纯选择不递增。打开与保存绑定文件身份及内容摘要，保存前在写入保护下复核并原子替换，冲突返回 `kVersionChanged`，保留内存及历史。
- [x] **3.4** 复用 NativeAssets 中的资源字段解析，叠加已打开文档的引用与磁盘反向边，包含默认资产、初始映射、导入预设、Cook 规则和辅助输入。引用不完整时返回错误。`AuthorDocument.DoubleView` 断言 `EXPECT_TRUE(hasDiskTile); EXPECT_TRUE(hasMemoryBrick); EXPECT_FALSE(hasMemoryBrickAfterUndo);`，按覆盖字段定位，排除 Prefab 自身的 brick 引用。
- [x] **3.5** `Invoke-StageSixTest 'AuthorDocument[.]|Editing[.]|SceneSwitch[.]|AssetRegistryParity[.]'`，验证无可用产品时仍可编辑保存，正式 Cook 只看磁盘。
- [x] **3.6** `git commit -m "feat: 支持新版作者文档与保存冲突保护"`。

### Task 4　导入、恢复配对、移动、复制与安全删除

**Files:** 新建 `C/AssetEdits.{h,cpp}`、`C/AssetFileTransaction.{h,cpp}`、`T/AssetEditTests.cpp`。修改 `C/EditorAssetIndex.cpp`、`C/SceneWorkspace.{h,cpp}`、`A/Private/AssetFileSystem.{h,cpp}`。

**Interfaces:** `PlanAssetEdit(const EditorAssetIndex& index, const SceneWorkspace& workspace, const AssetEdit& edit) -> pg::Result<AssetEditPlan>`，`ApplyAssetEdit(EditorAssetIndex& index, SceneWorkspace& workspace, const AssetEditPlan& plan) -> pg::Status`。AssetEdit 含操作枚举、新建或恢复决定、源与目标键、可选外部来源和预期 ID。计划持有 Epoch、Revision、文件身份与摘要、写集和需人工确认的引用位置。

- [x] **4.1** `AssetEdit.IdentityAndRollback` 对移动第二次写入、复制、新建、删除分别逐点注入失败。`EXPECT_EQ(original, restored); EXPECT_EQ(movedId, oldId); EXPECT_NE(copyId, oldId); EXPECT_EQ(copySettings, settings);`。`AssetEdit.SwappedParent` 在预检后替换父目录或抢占目标，`EXPECT_FALSE(applied); EXPECT_EQ(outsideAfter, outsideBefore);`。
- [x] **4.2** `Invoke-StageSixTest 'AssetEdit[.]'`，确认缺少计划或回滚机制。
- [x] **4.3** 区分明确新建、已知丢失和来源不明。根外文件显式复制进可写根或先挂载。只有明确新建和明确指定的副本可生成新 UUID。全挂载域跨种类检查非零且唯一。PNG 与 glTF 分别写 `BaseColorTexture`、`StaticMesh`，`settings={}` 继承缺省值，Schema 和 `wall-data.bin` 不生成身份。旧文件须恢复可核对的伴随文件或由作者重新配对。外部重复身份保留冲突，禁止自动改号。复制保留设置、子产品映射和出站引用。
- [x] **4.4** 原生文档单文件移动，外部源与伴随文件成对移动、移出或删除。检查大小写别名、跨根、链接、路径调用点、Schema、启动参数及 glTF 相对 URI。要求确定目标语义，未知依赖拒绝。删除需 `CanCheckDeletion()`、`ReferencesChecked()` 和任务 3 的完整无引用结果。脏文档移动先保存或取消。
- [x] **4.5** 在受保护的父目录内独占暂存并记录回滚清单，提交前复核两次身份、路径和摘要，失败只恢复本次变更。刷新后按 ID 定位，保留原选择。`AssetEdit.ColdRescan` 验证缺失、损坏、孤立、重复、恢复，以及未激活映射与被预设引用时的删除拒绝。
- [x] **4.6** `Invoke-StageSixTest 'AssetEdit[.]|AuthorDocument[.]|AssetRegistryParity[.]'`，确认只读根零写入、所有故障点原件可恢复。
- [x] **4.7** `git commit -m "feat: 为资产文件操作增加身份保护与失败恢复"`。

### Task 5　资产浏览器与批量确认

**Files:** 新建 `F/AssetBrowser.{h,cpp}`、`T/AssetBrowserTests.cpp`。修改 `C/AssetEdits.{h,cpp}`、 `F/{EditorPanels,EditorRuntime}.{h,cpp}`、`C/EditorAssetIndex.{h,cpp}`。

**Interfaces:** `EditorAssetIndex::SearchAuthor(const AssetQuery& query) const -> std::vector<AssetRow>`，查询条件为名称、Kind、状态、ID、标签和域。`AssetBrowser::Queue(std::span<const AssetEdit> entries) -> void`、`Confirm() -> void`、`Cancel() -> void`、`Pump(EditorAssetIndex& index, SceneWorkspace& workspace) -> void`。`AssetQuery` 以可选条件求交，`AssetRow` 拥有规范键、ID、Kind、状态、标签和诊断。新增 `PlanBaseColorMaterial(const EditorAssetIndex& index, const SceneWorkspace& workspace, Product texture, std::string_view targetKey) -> pg::Result<AssetEditPlan>`。行和批次持有值，不跨刷新缓存指针。

- [x] **5.1** `AssetBrowser.Batch500` 用 500 张无伴随文件的纹理，确认前零写入，处理 37 项后取消。`EXPECT_EQ(committed, 37U); EXPECT_EQ(cancelled, 463U); EXPECT_EQ(results.size(), 500U);`。`AssetBrowser.SameName` 验证跨域同名结果可按 ID 消歧，无效源可查看错误。
- [x] **5.2** `Invoke-StageSixTest 'AssetBrowser[.]'`，确认缺少批量确认与取消。
- [x] **5.3** 在现有 Assets 面板增加过滤、引用者、有效设置与出处、状态列和操作菜单。显示待恢复、待决定、冲突的不同操作。未开场景也能浏览，删除检查使用空内存层。批量决定后逐项调用任务 4，每次 Pump 最多启动一项，使用新 Epoch 重新预检后续项，取消停止未开始项，已开始项走完提交或回滚，展示逐项原因。
- [x] **5.4** `AssetBrowser.CreateMaterial` 用新导入的 PNG 主产品创建 `/Game/Materials/door.material`，校验 `EXPECT_EQ(doc.at("version"), 1); EXPECT_EQ(doc.at("baseColorTexture"), textureId); EXPECT_NE(materialId, textureId);`。从纹理菜单进入，验证域与 Kind 后经任务 4 独占写入，拒绝非纹理和已有目标。导入设置复用 `*.importpreset`，显示最终值和逐层出处，禁止把预设作为运行时产品。
- [x] **5.5** `Invoke-StageSixTest 'AssetBrowser[.]|AssetEdit[.]|EditorRouting[.]'`，核对键盘焦点、连续刷新和取消后重试不会重复导入。
- [x] **5.6** `git commit -m "feat: 接入资产浏览器与批量导入确认"`。

### Task 6　类型化拖放与单步撤销

**Files:** 新建 `C/AssetDrop.{h,cpp}`、`T/AssetDropTests.cpp`。修改 `F/{AssetBrowser,EditorPanels,EditorRouter}.cpp`、`C/SceneDocumentSession.{h,cpp}`。

**Interfaces:** `AssetDrag` 保存 Product、Kind、域、Epoch、源键、会话号和修订。`SceneDocumentSession::DropAsset(const AssetDrag& drag, const scene::FieldKey& key) -> editor::Status`，`FieldKey` 由当前选择的解析目标和 Schema 决定。

- [x] **6.1** `AssetDrop.Placement1020` 把 brick Material 拖到 1020 的 Material 字段。`ASSERT_TRUE(result); EXPECT_EQ(prefabAfter, prefabBefore); ASSERT_TRUE(workspace.Undo()); EXPECT_EQ(restored, original); EXPECT_TRUE(workspace.CanRedo());`。
- [x] **6.2** `AssetDrop.RejectedDrag` 覆盖 Mesh 错拖、无效身份、同路径换号、切换后再打开同场景和只读目标。`EXPECT_FALSE(result); EXPECT_EQ(revision, workspace.Revision()); EXPECT_EQ(historyAfter, historyBefore); EXPECT_EQ(selectionAfter, selectionBefore);`。运行 `Invoke-StageSixTest 'AssetDrop[.]'` 确认红灯。
- [x] **6.3** 在 ImGui 载荷只传本会话令牌，释放时重新查找拥有型 AssetDrag 和目标。验证域、身份、类型、字段、纪元和文档版本。通过一次 `EditTransaction` 写入 `SetField` 的类型化 JSON 字符串，放置覆盖只改所属场景。同值放下不增加历史。拒绝时提示具体原因并恢复焦点。
- [x] **6.4** `Invoke-StageSixTest 'AssetDrop[.]|AuthorDocument[.]|EditorRouting[.]'`，验证撤销、重做、保存重开和反向引用同步。
- [x] **6.5** `git commit -m "feat: 将类型化资产拖放接入场景撤销事务"`。

### Task 7　独立开发包与可核对的构建回执

**Files:** 新建 `B/PreviewStage.{h,cpp}`、`U/PreviewStageTests.cpp`。修改 `A/{Public/AuthorProject.h,Private/AuthorProject.cpp}`、 `B/{Main,StageRequest,StageCommand}.cpp`、`BuildTools/PanguBuildTool/CMakeLists.txt`、`U/OriginMigrationCookTests.cpp`、`U/CMakeLists.txt`。

**Interfaces:** `pg::build::RunPreviewStage(std::span<const std::string_view> args) -> int` 新增 `PanguBuildTool preview-assets --request <json> --batch <32位非零小写十六进制>`。内部使用 `RunStageRequest(const Path&, std::string_view, const DesktopPublishObserver&, CookReport*) -> ddc::Result<StageReceipt>`，保留 `verify-stage` 原协议。标准输出为单个 JSON 对象，含 `version=1`、`batch`、`fingerprint`、`receipt`（原 Stage 回执对象）、`catalogHash`、`inputManifestHash` 和逐产品 `products`（ID、有效输入摘要、实际重建与否）。错误写标准错误流并返回非零。

- [x] **7.1** `PreviewStage.IsolatedReceipt` 在迁移副本上提交 development/bundle，拒绝 shipping、外部输出、错误目标与过期回执。`EXPECT_EQ(receipt.Batch, batch); EXPECT_EQ(shippingBefore, shippingAfter); EXPECT_NE(inputHashA, inputHashB); EXPECT_EQ(catalogA, catalogB);`，最后两项使用输入改变但产物相同的样本。
- [x] **7.2** `Invoke-StageSixTest $stage`，确认缺少 preview-assets 或误写正式入口。
- [x] **7.3** 请求沿用 Stage v1，用同一作者策略、工具链与当前目标，覆盖 `strategy=development`、`layout=bundle`、已保存根和内存引用新增的可构建产品根。仅在宿主 BuildRoot 的 `EditorPreview/<ProjectId>/<target>/<batch>/` 写工作区，每次独立 Payload，共享合规 DDC。拒绝绑定到 Shipping 的目的地。保持源文件只读，禁止将未保存场景序列化给工具。
- [x] **7.4** 从本次实际 Cook 计划与产物生成回执。提交前重验源集、有效设置、工具、目标与额外输入。`fingerprint` 为规范有序输入清单的 SHA-256，包含选择与目标，排除时间戳和输出路径。与 Editor 共用 `A/Public/AuthorProject.h` 中 `PreviewFingerprint(const AuthorProject& project, const RegistrySnapshot& snapshot, std::span<const ProductId> roots) -> Result<std::string>`，在 `A/Private/AuthorProject.cpp` 实现，工具自身版本和额外输入再由 Stage 验证。每产品摘要区分直接内容和引用的目标身份，不能把仅依赖像素变化传播为材质重编码。
- [x] **7.5** `OriginMigrationCook.PreviewDelta` 对照冷、热、预设、tile、wall 缓冲。`EXPECT_EQ(hotRebuilt, 0U); EXPECT_EQ(tileRebuilt, 1U); EXPECT_EQ(rebuiltMeshes, bufferReaders);`。修改 tile 不重编码材质、场景、输入或网格。新增未选局部坏模型不阻塞，重复身份、选中缺失、构建中增删输入不得交付错误闭包。
- [x] **7.6** `Invoke-StageSixTest "$stage|$cook"`，核对真实 Forge 转换、同配置写入互斥和回执拒收。
- [x] **7.7** `git commit -m "feat: 为编辑器生成隔离的增量开发包和回执"`。

### Task 8　自动重建、乱序结果与关窗排空

**Files:** 新建 `C/PreviewBuildQueue.{h,cpp}`、`F/PreviewWorker.{h,cpp}`、`T/PreviewQueueTests.cpp`。修改 `F/{EditorRuntime.cpp,SceneEditor.h,CMakeLists.txt}`、`H/CMakeLists.txt`、`cmake/PanguBuildTool.cmake`。

**Interfaces:** `PreviewStamp` 含 Session、Revision、Attempt 三个 `std::uint64_t` 及 Fingerprint、Batch、Target 字符串。`PreviewBuildQueue::Submit(PreviewRequest request) -> pg::Result<PreviewStamp>`、`TakeCurrent() -> std::optional<PreviewResult>`、`BeginClose() -> void`、`Drain() -> pg::Status`。PreviewRequest 拥有根集合、输入快照和工具参数，PreviewResult 拥有 Stamp、成功时的 Payload 路径、ProjectId、Catalog 和输入清单摘要及经验证的产品表、失败时的诊断。`PreviewWorker::Run(const PreviewRequest& request, const PreviewStamp& stamp) -> PreviewResult`。Core 在构造队列时注入 `std::function<PreviewResult(const PreviewRequest&, const PreviewStamp&)>`，仅由后台执行，生产端绑定 PreviewWorker，测试绑定可控完成点。

- [x] **8.1** `PreviewQueue.NewestOnly` 用可控完成点提交 A、B、B 重试，旧任务最后回报。`ASSERT_TRUE(result); EXPECT_EQ(result->Stamp.Attempt, retry.Attempt); EXPECT_FALSE(queue.TakeCurrent());`。`PreviewQueue.CloseAndReopen` 重用相同路径和修订号，`EXPECT_EQ(oldCallbacks, 0U); EXPECT_EQ(liveChildren, 0U); EXPECT_EQ(livePins, 0U);`。
- [x] **8.2** `Invoke-StageSixTest 'PreviewQueue[.]'`，确认尚无会话隔离和排空逻辑。
- [x] **8.3** 保存、导入及后台目录复扫触发请求，目录变化通知只作唤醒信号，定期按内容补扫，同一批按有效输入、产品及目标合并。扫描不完整标过期并重试。仅摆放或已就绪覆盖复用产品表，不启动场景 Cook。撤销回相同内容仍复核当前修订。
- [x] **8.4** 在 Editor 构建图定位同一构建的工具与转换器，工具路径由宿主注入，不读项目提供的可执行命令。用 `task::TaskScheduler::Submit(TaskDesc)` 做有限并发的扫描和候选整理，子进程按 argv 独立启动、非阻塞轮询和回收，禁止占住宿主进度线程。校验任务 7 的回执和原始 `verify-stage`，限制输出并保存失败原因。
- [x] **8.5** 主线程交付前复核整份 Stamp、当前输入与预览修订，旧结果只释放。关闭先撤销会话和回调，再取消未开始任务、终止或等待所属子进程、排空已开始工作后释放 CodePin。后台不捕获 World、UI、借用 span 或裸会话指针。只清理无读者的批次。
- [x] **8.6** `Invoke-StageSixTest 'PreviewQueue[.]|AssetBrowser[.]'`，另测构建工具缺失仍可浏览、保存，恢复工具后只接纳一次。
- [x] **8.7** `git commit -m "feat: 调度可取消的编辑器构建并隔离过期结果"`。

### Task 9　运行时按组报告接纳、变化与失败

**Files:** 修改 `R/Public/{AssetManager,AssetUpdate}.h`、`R/Private/{AssetManager,RequestTable,UpdateGroup,LoadGraph,AssetShutdown}.cpp`、`R/Private/{RequestTable,UpdateGroup}.h`、`L/Private/RenderAssetUpdates.cpp`、`V/{AssetUpdateTests,RenderUpdateTests,AssetDomainTests}.cpp`。

**Interfaces:** 沿用 `AssetManager::PrepareUpdate(AssetSource source, UpdateReason reason) -> Result<UpdateTicket>`、`CommitUpdate(UpdateTicket ticket) -> Status`、`AbortUpdate(UpdateTicket ticket) -> Status`。新增 `AssetManager::CommitUpdate(UpdateTicket ticket, UpdateReport& report) -> Status`，单参数版复用同一提交。`UpdateReport` 持有每组的 ProductId 集合、接纳结果、来源批次、失败阶段、错误与引用链，以及 `ProductChange` 序列。事件含 ID、Generation、旧新 Revision、可组合的 Content、Layout、Dependencies、Metadata、Location 位和拥有型领域细节。

- [x] **9.1** `AssetUpdate.EditorSourceParity` 用同一真实管理器与受控第二来源分别提交等价候选，冻结旧借用，交错提交两张票。`EXPECT_EQ(accepted, 1U); EXPECT_EQ(notified, 1U); EXPECT_EQ(revisionAfter, revisionBefore + 1); EXPECT_EQ(generationAfter, generationBefore); EXPECT_EQ(oldBytes, borrowedBytes);`。重载期间原强句柄、弱提升、同步加载与 Get 均可读取旧内容，提交后重新借用均见新版。旧票不得覆盖新版。首次读取中切源只向原有效等待者交付最新内容一次。
- [x] **9.2** `RenderUpdate.PartialAcceptance` 让第二个场景拒绝纹理组，另一组成功。`EXPECT_FALSE(status); EXPECT_EQ(acceptedGroups, 1U); EXPECT_EQ(rejectedGroups, 1U); EXPECT_EQ(textureRevision, oldRevision); EXPECT_EQ(reopened, expectedMixedSources);`。运行 `Invoke-StageSixTest 'AssetUpdate[.]|RenderUpdate[.]'` 确认缺少逐组证据。
- [x] **9.3** 从已有 Partition、Prepare、Validate、Commit/Abort、Notify 路径输出本次报告，不能从总返回值推断各组结果。拒绝前复制错误上下文，释放候选持有。无变化迁移只换来源，位置和标签只影响索引与筛选，不抬高内容 Revision。回退到旧字节仍按一次新变化处理。
- [x] **9.4** 复用已有 GroupParticipant 和每产品 UpdateParticipant，保持单一渲染参与者。按已加载反向边和消费者去重，未知范围保守重验，不加载冷 Soft 项。Material 重验纹理尺寸及格式，Shader 接口变更通知所属管线重新验证。拒绝递归提交，排空订阅时保活代码，Notify 失败报告且不回滚。保留旧借用直至最后释放。
- [x] **9.5** 增加 `AssetUpdate.NotifyScope`，`EXPECT_EQ(coldReads, 0U); EXPECT_EQ(metadataRevision, prior); EXPECT_EQ(callbacksAfterRevoke, 0U);`。重跑 `Invoke-StageSixTest 'AssetUpdate[.]|RenderUpdate[.]|SceneTransfers[.]|AssetClose[.]'`，覆盖准备中重开、已录制命令、释放与首次读取竞争。这里只验证 T09 的第二来源适配，不声称已挂载 DLC。
- [x] **9.6** `git commit -m "feat: 按依赖组报告资产接纳和领域变更"`。

### Task 10　把开发包接入同一宿主与安全点

**Files:** 新建 `H/EditorStage.{h,cpp}`、`F/EditorAssetAccess.h`、`V/EditorStageTests.cpp`。修改 `H/{ProjectLaunch.cpp,StageStartup.h,StageStartup.cpp,CMakeLists.txt}`、`F/{SceneEditor.h,EditorRuntime.cpp,EditorScenePreview.cpp}`、`L/Private/{HostAssets,RenderAssetUpdates}.cpp`、`V/CMakeLists.txt`。

**Interfaces:** `pg::project::EditorStage` 实现 `pg::editor::EditorAssetAccess`。接口为 `Accept(const PreviewResult& result, asset::UpdateReason reason) -> pg::Result<asset::UpdateReport>`、`Check(Product product, std::string_view fingerprint) const -> ProductState`、`Inspect() const -> asset::AssetStats`、`Close() -> pg::Status`。ProductState 持有真实 Kind、源批次、有效输入摘要、接纳状态与失败链。工具类型仅在桌面 Editor 编译。`EditorProject` 持有运行期有效的非拥有访问指针，拥有者为 `RunDesktopEditor` 的调用作用域。EditorAssetAccess 只由 Frontend 和宿主使用，Core 不依赖 Frontend。`V/EditorStageTests.cpp` 使用独立的桌面集成目标 `PanguEditorStageTests`，复用 `_pangu_attach_stage_startup`、`PanguSceneEditorFrontend` 与 V 中测试宿主接线，不能把 Editor 依赖传递到通用 PanguAssetDomainTests。

- [x] **10.1** `EditorStage.SharedHost` 在无开发包、损坏入口、正确首包、部分失败、修复及回退间切换。`EXPECT_EQ(managerOpens, 1U); EXPECT_EQ(wallReads, 1U); EXPECT_FALSE(newMaterialReady); EXPECT_EQ(recoveredTileBatch, oldBatch);`。预览与两个独立 Play 会话共享 CPU 记录，关闭一个等待者不影响其他人。用既有测试宿主模拟两个 Play 客户端，任务 12 再验真实启动。
- [x] **10.2** `Invoke-StageSixTest 'EditorStage[.]'`，确认当前 Editor 缺少宿主资产接入。
- [x] **10.3** 仅在桌面 Editor 目标接入部署读取和 EditorStage，复用 `_pangu_attach_stage_startup` 已有源，避免重复加入。让 `RunDesktopEditor` 和无窗口 `RunEditorScene` 按新项目策略启用作者视图。打开失败允许文档模式。用 `deployment::OpenFiles`、`OpenDeployment` 的 `kBundle` 读取验证后的 Payload，核对 ProjectId、目标、完整摘要与批次。复用 `MakeAssetSource`、`app::OpenHostAssets` 和默认资源选择，禁止加载已 Cook 场景覆盖内存文档。
- [x] **10.4** 在 EditorRuntime 帧间、两处 Sync 之前消费最新结果，提取 `StageSession::Refresh` 共用的校验和管理器提交逻辑。提交前再核对会话、请求、设备代次。提交已执行时即使部分组失败也返回完整报告，整体无法准备才返回错误。用每产品真实来源维护接纳表，禁止直接以最新目录替代。未加载的新产品同样校验闭包，不得引用被拒绝的新版本。Mesh 改动涉及可见用户时整组推迟到相关消费者重启。
- [x] **10.5** 关闭先停止队列，再撤销订阅、停止 PIE、分离两处渲染、排空上传与在途帧、放开句柄和来源，最后关闭宿主。`EditorStage.GenerationChange` 检查 `EXPECT_EQ(invalidDeviceCommits, 0U); EXPECT_EQ(closedHolders, 0U);`。`Invoke-StageSixTest 'EditorStage[.]|StageStartup[.]|RenderUpdate[.]'` 应通过。
- [x] **10.6** `git commit -m "feat: 在编辑器宿主安全点接纳开发包"`。

### Task 11　内存场景投影与可恢复预览

**Files:** 新建 `C/AuthorScene.{h,cpp}`、`T/AuthorSceneTests.cpp`。修改 `A/Private/AssetBuildTask.cpp`、`A/Public/AssetBuildTask.h`、`C/SceneWorkspace.{h,cpp}`、`C/{SceneDocumentSession,ScenePlaySession}.cpp`、`F/EditorScenePreview.cpp`、`L/Private/{RenderAssetBinding,RenderDefaults,WorldRenderScene}.cpp`。

**Interfaces:** `ComposeAuthorScene(SceneWorkspace& workspace, scene::AssetId root, const EditorAssetIndex& index) -> scene::Composition`。提取 `asset_tools::ProjectSceneResources(scene::Composition& composition, const RegistrySnapshot& snapshot, std::span<const ReferenceSite> sites) -> Result<void>` 供作者投影，Cook 继续编码资源表索引。`SceneWorkspace::Preview(scene::AssetId root) -> scene::Composition` 保持签名。新增 `SceneWorkspace::BindAuthorIndex(const EditorAssetIndex& index) -> void`，由 SceneDocumentSession 在 v2 工作区打开时绑定，索引须晚于工作区销毁。Preview 在绑定时调用 ComposeAuthorScene，后者直接调用 `scene::Compose`，不回调 Preview。

- [x] **11.1** `AuthorScene.LiveOverride` 从任务 2 的 v2 同构数据合成，尾号 1020 只改内存覆盖。`EXPECT_EQ(leftMesh, doorMesh); EXPECT_NE(leftMaterial, doorMaterial); EXPECT_EQ(afterDrop, leftMaterial); EXPECT_EQ(sceneCookCount, 0U);`。旧发布 Game 保持原外观，Undo 后恢复。
- [x] **11.2** `Invoke-StageSixTest 'AuthorScene[.]'`，确认旧路径合成无法提供类型化资源。
- [x] **11.3** 共用 `ComposeBuildScene` 的字段识别与覆盖解析，在 `SceneWorkspace::Read` 的内存文档上合成，资源位置由当前解析后的引用决定。为 `scene::ResourceKey::Product` 填入 16 字节身份、SubId、Kind、Load、Location，不把 ID 当磁盘路径或 Cook 表下标。Mesh、Material 默认 Soft + Local + Runtime，显式 Hard 不丢失。缺失仍保留作者原引用。
- [x] **11.4** 经 `ScenePlaySession::RefreshPreview` 和 `EditorScenePreview::Sync` 使用任务 10 的绑定。旧画面存在时更新失败保留原绑定及来源，首次缺失按领域使用可用默认项并保留真实失败。关键默认项失败只报告一次，禁止递归。修复后原位置自动换回，禁止每帧重读故障输入。
- [x] **11.5** `AuthorScene.MissingAndRestored` 断言 `EXPECT_FALSE(markedReady); EXPECT_EQ(defaultFailureCount, 1U); EXPECT_EQ(restoredProduct, originalProduct);`。`Invoke-StageSixTest 'AuthorScene[.]|RenderBinding[.]|WorldRenderScene[.]|SceneRecovery[.]'` 通过。
- [x] **11.6** `git commit -m "feat: 按内存场景与产品身份更新编辑器预览"`。

### Task 12　PIE 启动一致性与资产检查器

**Files:** 新建 `F/PlaySnapshot.{h,cpp}`、`F/AssetInspector.{h,cpp}`、`T/PlaySnapshotTests.cpp`。修改 `C/ScenePlaySession.{h,cpp}`、`F/{PlayInput,EditorPlay,EditorPanels,EditorRuntime}.cpp`、`I/Public/InputAssets.h`、`I/Private/InputAssets.cpp`、`T/{PlayInputTests,DoorParityTests}.cpp`。

**Interfaces:** `PreparePlay(SceneWorkspace& workspace, scene::AssetId root, const EditorAssetIndex& index, const EditorAssetAccess& assets, PlayPolicy policy) -> pg::Result<PlaySnapshot>`。PlaySnapshot 拥有 Recipe、`input::MappingBundle`、作者修订及已接纳依赖的版本。`PlayPolicy` 为 `kStrict` 或 `kAllowFallback`。`ScenePlaySession::RequestPlay(scene::SceneRecipe recipe, std::uint64_t revision) -> pg::Status`，仅传快照的 Recipe 与修订进入 `PumpPlay`，输入和接纳校验留在 Frontend。`input::LoadSources(const InputManifest& manifest, const ReadAsset& read, std::string& diagnostic) -> Result<MappingBundle>`。

- [x] **12.1** `PlaySnapshot.NoMixedBatch` 用任务 9 的失败组，分别尝试默认启动、显式可选替代和依赖新版纹理的新材质。`EXPECT_FALSE(strict); EXPECT_TRUE(optionalOnly); EXPECT_FALSE(requiredNewMaterial); EXPECT_FALSE(session.HasPlay());`，准备检查不创建 World。`PlaySnapshot.RestartBoundary` 验证保存 Scene、Prefab、InputMapping 不改当前模拟，下一次启动才生效。
- [x] **12.2** `Invoke-StageSixTest 'PlaySnapshot[.]'`，确认未核对最新输入或使用旧清单读取映射。
- [x] **12.3** 在 Play 时从已提交内存场景与 Prefab 取快照，从 Registry 按源身份构造映射清单，在 `InputAssets.cpp` 复用 `input::content::ReadSourceMapping`，按最新源映射重新读取并验证 ID、初始顺序和优先级。对依赖产品逐项比较有效摘要、Kind 与已接纳闭包。没有已知新鲜度即默认拒绝，允许完全无关的组落后。启动前再核修订，失败清理输入和世界；只有明确可替代的渲染缺失可放行。Scene、Prefab 和输入错误始终阻断。
- [x] **12.4** 资产检查器显示真实状态、来源、失败阶段、引用链、当前和峰值字节、请求与持有原因。只读 `AssetManager::Inspect()` 的值快照和已加载边。`PlaySnapshot.InspectWithoutHolding` 反复打开、切换、关闭检查器，`EXPECT_EQ(externalAfter, externalBefore); EXPECT_EQ(ioAfter, ioBefore);`。支持定位源、重试和提示重启，错误仍允许编辑保存。
- [x] **12.5** `Invoke-StageSixTest 'PlaySnapshot[.]|PlayInput[.]|DoorParity[.]|EditorStage[.]'`，对照 E、FaceSouth、触摸、取消、窗口失焦和会话重开。平台限定的 DoorParity 按 T/README.md 在注册图补验。
- [x] **12.6** `git commit -m "feat: 校验试玩快照并展示资产持有与失败原因"`。

### Task 13　用副本联调实际 Editor、PIE 与 Game

**Files:** 新建 `T/EditorAssetFlow.cmake`、`T/EditorAssetFlowTests.cpp`、`T/EditorAssetEvidence.py`。修改 `T/{EditorProjectFixture.cmake,InteractiveEditor.cmake,ObserveInteractiveEditor.ps1,ObserveWaylandEditor.py,ObserveMacEditor.mm,README.md}`、`F/{EditorRuntime,EditorPanels}.cpp`、`J/Desktop/OriginAssetTests.cmake`。

**Interfaces:** `cmake -DoriginSource=upgrade -P Tests/SceneGraph/EditorAssetFlow.cmake` 先调用任务 1 的升级入口，`originSource=project` 在任务 16 切换到正式项目副本。`python -B Tests/SceneGraph/EditorAssetEvidence.py --check <证据目录>` 校验会话、进程、World、产品、帧号、操作前后截图及回执，退出 0 表示全部满足。只在受测副本启用观测与受控失败。

- [x] **13.1** `EditorAssetFlow.SameFrameBoundary` 通过实际 Editor 事件入口送入旧、拒绝、成功和回退结果，记录两处 World 首次可见的版本。`EXPECT_EQ(previewCommit, pieCommit); EXPECT_EQ(revisions, (std::vector<int>{1, 1, 2, 2, 3})); EXPECT_EQ(notifyCount, 2U);`，依次为启动、失败、成功、同字节重包、回退。补 `EditorAssetEvidence.py --self-test` 拒绝复用截图、错窗口、上一进程日志、无呈现及只更新一侧。
- [x] **13.2** `Invoke-StageSixTest 'EditorAssetFlow[.]'`，确认两处刷新时序或观察缺失。
- [x] **13.3** 复用原生平台观察器，保留输入路由、旧门轨迹和正常退出。构建真实 Modular Editor，打开 `/Game/Scenes/origin.scene`，操作过滤、错拖、正确覆盖、撤销重做、保存重开。记录场景与 Prefab 摘要，确认错拖和撤销不会落盘，独立 Game 不读取未保存改动。
- [x] **13.4** 完整走一次新内容流程。把一张不同颜色的 PNG 导入副本，创建基色材质并拖到 1020，保存、等增量刷新、启动 PIE。显式构建并搬移独立 Game，断开源目录后比较三处滑动门取色。移动 PNG 文件对再验 ID 与外观，热替换像素只重转一张纹理。下一组使用独立干净副本。
- [x] **13.5** 在同一宿主同时显示预览和 PIE。移动 brick 文件对，改变 tile 像素，注入第二场景准备失败、重开、修复、同字节重包、回退。两处各取固定内部区域与基准色对照，检查 Fence 与实际帧前进。修改 wall-data.bin 后按重启策略验证两个放置仍共享网格。检查源不完整、关窗中完成和再次打开。对照 E 和 FaceSouth 的固定步轨迹，实体操作单列。
- [x] **13.6** `Invoke-StageSixTest 'EditorAssetFlow[.]|EditorStage[.]|PlaySnapshot[.]'` 和 `python -B Tests/SceneGraph/EditorAssetEvidence.py --self-test` 通过后，`git commit -m "test: 联调资产预览与试玩的提交回退和设备恢复"`。
- [x] **13.7** 在干净提交执行本任务的 upgrade 命令、`cmake -P Tests/SceneGraph/InteractiveEditor.cmake` 与 `cmake -DverifyGraphics=ON -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake`。先 Windows，再按平台矩阵。确认升级项目、原项目和两种链接模式的独立 Game 均正常，归档分平台结论。Windows、Ubuntu 通过，macOS 已预检但图形验收未通过。

### Task 14　让正式构建入口识别带策略的项目

**Files:** 修改 `B/ProjectManifest.{h,cpp}`、`B/{ProjectBuildLauncher,Main}.cpp`、`cmake/{PanguProjectConsumer,PanguProjectRun,PanguAssetStage,PanguRuntimeDeployment}.cmake`、`cmake/PanguProject/CMakeLists.txt`、`Templates/Android/{app/build.gradle.kts,gradle/project_cache.py}`、`Tests/BuildSystem/ProjectContracts/Manifest.cmake`、`J/{Desktop,Android,iOS}/AssetStageTests.cmake`、`J/Android/AndroidPackageTests.cmake`。新建 `U/ProjectAssetModeTests.cpp`。

**Interfaces:** 在 `B/ProjectManifest.{h,cpp}` 增加 `pg::build::project::SelectAssetPolicy(const Path& manifest, const Path& explicitPolicy) -> std::expected<std::optional<Path>, std::string>`。`PanguBuildTool projects --engine-root <root> --project <manifest>` 输出项目对应的 `assetPolicy`，值为规范化绝对路径或 null。保留 `--asset-mode stage`、`PANGU_ASSET_STAGE_REQUEST` 和 `-PpanguAssetStageRequest` 的显式语义。

- [x] **14.1** `ProjectAssetMode.Selection` 经 `PANGU_COOK_EXE` 调用真实 projects 子命令，按返回码与 JSON 解析结果断言，避免把仅编入可执行文件的 ProjectManifest.cpp 链入测试。检查带策略、无资产、显式覆盖、身份不符、损坏、切换项目与混合登记。`ASSERT_TRUE(autoPolicy); EXPECT_EQ(*autoPolicy, expectedPath); EXPECT_FALSE(mixed); EXPECT_FALSE(corrupt);`。Editor 只选择作者策略，不执行 Game Deploy。
- [x] **14.2** `Invoke-StageSixTest $stage`，确认当前必须显式指定 Stage，或选择被上次配置缓存污染。
- [x] **14.3** 由 C++ 判断显式策略优先，否则选择清单同级 `AssetStage.json`，检查目标、所属项目与未完成迁移。策略缺失但已有 Stage 身份或作者源需报错。保留无资产模块项目，旧清单仅在变更前过渡。配置变化重算并刷新依赖，禁止将推导路径写成用户显式 CACHE 值。
- [x] **14.4** 桌面与 iOS 使用返回的策略接入既有 Game Stage 图。Android 要在 Gradle 选择变体和声明任务输入前完成相同选择，包含项目、策略、模式和目标的缓存键，移动两端都核对最终原生链接。Editor 图不创建 Game 入口。窗口有显式配置时保留，OriginGame 原始默认 `Pangu Application`、720×480 与迁移样本 `OriginGame`、640×480 分开断言。
- [x] **14.5** `Invoke-StageSixTest $stage` 通过后 `git commit -m "feat: 让项目构建入口自动选择资产策略"`。在干净提交按矩阵执行三个 `AssetStageTests.cmake`，验证未指定策略的带策略项目与显式模式的产品集合相同，部署后断开作者源仍可启动。

### Task 15　迁移正式测试夹具与输入对照

**Files:** 修改 `T/Fixtures/Docking/{Project.toml,Assets/,DockingProject.h,DockingSnapshot.h}`、`Tests/Input/Fixtures/{Deployment,InputProject}/`、`Tests/Window/Fixtures/WindowProject/` 的清单与资产，在这四处新建 `AssetStage.json`。修改 `U/ProjectAssetModeTests.cpp`、`T/{ProjectScene.cmake,ProjectSceneEditor.cmake,SceneProjectFixture.cmake,ProjectSceneTests.cpp,CookWorkspaceComparison.cpp}`、`Tests/Input/{Deployment.cmake,MappingCodecTests.cpp}`、`Tests/Window/{IndependentProject.cmake,InspectPackage.cmake,MobileInputTests.cpp,WindowAcceptance.cmake,CMakeLists.txt}`、`U/{SceneCookTests,InputCookTests}.cmake`、`Tests/BuildSystem/Fixtures/ProjectBehavior/cmake/PanguProject/Project.cmake`。

**Interfaces:** 正式夹具保持现有测试名与行为期望。`T/SceneProjectFixture.cmake` 新增 `pangu_verify_fixture_stage(projectRoot receipt)`，校验项目身份、已选映射、初始顺序、入口与实际块；只消费本轮回执。工具 v1 编解码对照留在历史数据测试。

- [x] **15.1** 新增 `ProjectAssetMode.FormalFixtures` 逐个解析四份清单及策略。`EXPECT_EQ(stageCount, 4U); EXPECT_EQ(registrationCount, 0U); EXPECT_EQ(activations, originalActivations);`。把脚本生成的临时场景和 Inactive 映射也纳入核对。
- [x] **15.2** `Invoke-StageSixTest $stage`，确认四个工程仍使用逐项登记。
- [x] **15.3** 为每个夹具固定独立 ProjectId。Docking 保留 0100、0200、0300 尾号和嵌套覆盖，InputProject 保留 game 与 overlay 的初始激活差异，Deployment 保留第二项优先、优先级 -1 和 2，WindowProject 保留已选未激活项损坏阻止启动。改生成器与磁盘文档为 v2，转换后原 ID 不变。无资产的插件、诊断和模块测试继续走无内容路径。
- [x] **15.4** 将原有 SceneCook 与工作区对照、跨平台部署和输入失败测试转到本轮 Stage 入口。保留两种链接模式、错误 Kind、必需输入缺失、独立搬移、窗口与用户文件保护。坏样本放测试临时副本，禁止以移除注册、缩小筛选或放宽比较换取通过。
- [x] **15.5** `Invoke-StageSixTest "$stage|InputParity[.]|PanguSceneEditorCoreTests[.]"` 通过，`git commit -m "test: 将场景输入与窗口夹具切换到资产目录"`。干净树运行 `Invoke-StageSixTest '^(SceneCook[.]WorkspaceParity|SceneGraph[.]ProjectScene|Input[.]IndependentProject|Window[.]IndependentProject)$'`，四组实际列出且退出 0。

### Task 16　正式迁移 OriginGame，核验作者源与独立交付

**Files:** 修改 `O/Project.toml`、`O/Source/OriginGame/OriginGameModule.cpp`、`O/Tests/DoorTrajectoryTests.cpp`。新建 `O/AssetStage.json`、`O/Assets/Materials/{brick,tile}.material`、`O/Assets/Meshes/{wall,right-panel}.gltf.meta`、`O/Assets/Textures/{brick,tile}.png.meta`。将 `O/Assets/{Scenes/origin.scene,Prefabs/panel.prefab,Input/Gameplay.input}` 各自原有的 `.json` 后缀移除并转换。修改 `J/{OriginAssetFixture.cmake,Desktop/OriginAssetTests.cmake,Android/OriginAssetTests.cmake,iOS/OriginAssetTests.cmake}`、`T/{CMakeLists.txt,DoorParityTests.cpp,EditingTests.cpp,InteractiveEditor.cmake,EditorProjectFixture.cmake,ObserveInteractiveEditor.ps1,ObserveWaylandEditor.py,ObserveMacEditor.mm,WaylandObserverTests.py,WaylandRecovery.py}`、`V/{OriginInputTests.cpp,StageOriginInput.cmake}`、`Tests/Window/Android/ObserveDoor.ps1`、`Tests/Renderer/Acceptance/{ConvertAssets,SceneAssetDeployment}.cmake`。新建 `J/ExportOriginUpgrade.cmake`、`U/FormalOriginTests.cpp`。修改 `U/CMakeLists.txt`，分别为正式项目和升级夹具传入不同的测试根。

**Interfaces:** `cmake -P Tests/BuildSystem/ProjectIntegration/ExportOriginUpgrade.cmake` 在 Windows 的 `Build/Windows/Tests/OriginUpgrade/` 产生 `Copy`、`Migration/plan.json`、验证结果和 `changes.json`。`changes.json` 只列相对路径、旧摘要、新摘要、增删改类型和导出时的 Git tree。`_pangu_prepare_origin_copy(project buildRoot request)` 从此只复制当前正式项目，升级测试仍显式调用任务 1 的入口。

- [x] **16.1** `FormalOrigin.IdentityAndClosure` 对真实仓库目录扫描，`EXPECT_EQ(sceneId.Low, 0x1000U); EXPECT_EQ(prefabId.Low, 0x2000U); EXPECT_EQ(inputId.Low, 0x3000U); EXPECT_EQ(priority, 0); EXPECT_EQ(projectProducts, 8U);`，产品数按项目域排除 Engine 默认项。检查两次放置、覆盖 1020、共享 wall、brick/tile 材质到纹理的引用及 right-panel 显式根。
- [x] **16.2** `Invoke-StageSixTest $stage`，确认正式项目仍是旧格式。以本任务开始前的 HEAD 固定基线 tree、原项目摘要和上一版匹配部署，关闭写入会话。禁止直接对正式目录执行 apply。
- [x] **16.3** 在导出脚本内以当前正式项目构造隔离 Copy，先 inspect 再 export。对照任务 1 的预期清单和路径调用点，迁移的三个资源字段包括网格、默认材质和 `/overrides/0/original`，方案中的新 ID 只生成一次。用同一 plan 在副本 apply 并独立校验请求、目标 Cook 和回执。运行本任务导出命令，核对所有变更属于上述 O 清单，禁止复制 Build、备份、回执、引擎锁或日志。重试须复用方案，指纹变化要求重新预演。
- [x] **16.4** 按审核过的清单把副本的作者源及两处 C++ 改动作为一次 Git 变更导入。逐项对照旧摘要与新增目标空闲状态，保留原 Schema、注释、输入顺序和 glTF URI。将正式窗口策略显式设为 `Pangu Application`、720×480，保留副本 640×480 对照。在副本中以修订后的窗口策略单列差异并重新验证，重新计算受影响的新摘要，再将已复核的变更带入正式项目，最后切换清单。失败仅恢复本次写入，外部改动冲突停止；发布失败保留旧包，整体回退使用迁移前提交及匹配的包。
- [x] **16.5** 更新样本路径引用和脚本生成的变体，运行时传虚拟键，磁盘访问使用根内相对路径。保留 `retained-scene`、空选择、手写场景、右面板及旧门轨迹。用正式 v2 输入直接建立对照，禁止二次迁移。新策略读取失败不能回落旧表。冷扫描、清缓存和再次运行的 ID、依赖及产品集合一致。
- [x] **16.6** `Invoke-StageSixTest "$stage|$cook|AuthorScene[.]|PlaySnapshot[.]"`，`git diff --check`，人工核对变更清单和 `git diff --stat -- Projects/OriginGame`，确认原始图像、缓冲、网格和 Schema 字节未变。`git commit -m "feat: 正式迁移原始游戏资产与启动入口"`。
- [x] **16.7** 在该提交执行下列平台矩阵的旧行为对照、实窗与包验收，`originSource=project`。桌面分别用常规构建脚本和隔离副本验证自动选择，Android 和 iOS 实际消费正式项目内容。检查不同目标、发布中断和缺依赖，不得混用 DDS 与 KTX。逐项归档，跨平台门槛未满足时保留旧入口并注明所缺证据。

### Task 17　退役生产登记、配置期映射与旧运行时读取

**Files:** 修改 `B/{ProjectManifest,ProjectBuildLauncher,Main,SceneCook}.cpp`、`cmake/{PanguProjectConsumer,PanguProjectRun,PanguRenderAssets,PanguRuntimeDeployment}.cmake`、`cmake/PanguProject/{CMakeLists.txt,MobileGameConfig.h.in}`、`H/{ProjectLaunch,DesktopLaunch,GameInputAssets,AndroidGame}.cpp`、`H/{IOSApplication.mm,GameInputAssets.h,GameSceneRecipe.h,ProjectSelection.h,LinkedGame.cpp.in}`、`C/EditorAssetIndex.{h,cpp}`、`F/{SceneEditor.h,PlayInput.cpp}`、`Templates/Android/app/build.gradle.kts`。修改 `U/ProjectAssetModeTests.cpp`、`T/AssetIndexTests.cpp`、`Tests/BuildSystem/{ProjectContracts/Manifest.cmake,MobileLink/CrossCompileTests.cmake}` 和 `J/{Desktop,Android,iOS}/AssetStageTests.cmake`。

**Interfaces:** 生产项目只有带策略的内容项目与无资产项目两种。`SelectAssetPolicy` 返回空只表示后者。Game 按 `DeploymentRequest` 验证入口，场景用 `StartStageSession`，输入用 `LoadStageMappings`。Editor 从多根索引读取作者文档。旧字段的唯一合法输入为隔离升级工具和历史拒收样本。

- [x] **17.1** `ProjectAssetMode.RetiredRegistration` 分别输入单独和混合的 `meshes`、`baseColorTextures`、`scenes`、`prefabs`、`inputMappings` 及旧资源路径，`EXPECT_FALSE(selected); EXPECT_TRUE(diagnostic.contains(field)); EXPECT_TRUE(emptyProjectWorks);`。删除 Current.json、伪造合法旧表和旧文件，要求启动失败且旧文件读取计数为 0。
- [x] **17.2** `Invoke-StageSixTest $stage`，确认仍可选择旧清单。对比任务 16 的测试清单，记录原测试与替代测试的逐项对应。
- [x] **17.3** 删除正常发现、项目生成、配置期输入和场景映射以及移动模板的旧分支。保留 Shader、模块、原始资源白名单及手写绘制。审计 `cmake/{ConvertRenderAsset,CookInputAsset,CookSceneAsset}.cmake`、`cmake/StageRenderAssets.cmake.in` 与相关目标，只移除被等效 Stage 覆盖且不再有消费者的接线；工具测试不得让 Game 重新链接工具。
- [x] **17.4** 删除 `ReadEditorAssets` 逐项声明、旧路径 Scene 和输入读取分支及相应配置字段，分离手写绘制仍使用的合法 Stage 成员映射。无资产项目不合成虚假入口。删除旧索引实现前将未登记场景浏览、异常路径、重复身份和不可读源测试迁到新索引。保留升级专用 v1 解码及中断恢复，不在运行时探测或自动升级。
- [x] **17.5** `Invoke-StageSixTest "$stage|$cook|AssetIndex[.]|AssetRegistryParity[.]|StageStartup[.]|InputParity[.]"`。用 `git grep -n -E 'baseColorTextures|inputMappings|origin[.]scene[.]json|panel[.]prefab[.]json' -- Projects Source cmake BuildTools Templates Tests` 核对残余命中，仅接受历史工具、拒绝诊断与测试证据，检查旧图不再生成旧输入和场景映射。
- [x] **17.6** `git commit -m "refactor: 退役逐项登记与旧资源启动路径"`，干净提交复验任务 16 的对照命令，特别验证错目标、无源部署、保留的升级入口及空工程。

### Task 18　发布隔离回归与阶段交接

**Files:** 新建 `J/VerifyAssetBoundary.py`，修改 `J/{Desktop,Android,iOS}/OriginAssetTests.cmake`、`J/VerifyMobileOrigin.py`、`Tests/{README.md,BuildSystem/README.md,SceneGraph/README.md,Window/README.md}`、`Scripts/README.md`、`wiki/runtime/{asset-editor,assets,input,rendering}.md`、`wiki/foundation/{build-system,shipping}.md`、`wiki/decisions/0044-asset-editing.md` 和本计划。

**Interfaces:** `python -B Tests/BuildSystem/ProjectIntegration/VerifyAssetBoundary.py --receipt <本轮回执> --inventory <包实际成员及最终链接输入清单>`，成功退出 0，失败列出违规路径、模式、批次与原因。三个 OriginAssetTests 脚本分别生成并传入自身真实清单，移动侧复用 VerifyMobileOrigin 的成员读取与最终链接展开。

- [x] **18.1** `VerifyAssetBoundary.py --self-test` 实现 `test_rejects_leaks` 与 `test_rejects_stale_receipt`。对加入 Editor 工具、Forge 转换器、作者文档、.meta、开发缓存、迁移备份、错目标纹理和旧批次的样本逐项 `self.assertNotEqual(exit_code, 0)`，保留合法 Shader 与已声明支持文件 `self.assertEqual(clean_code, 0)`。
- [x] **18.2** `python -B Tests/BuildSystem/ProjectIntegration/VerifyAssetBoundary.py --self-test`，确认当前缺少跨端边界检查。
- [x] **18.3** 对本轮回执和实际部署目录、APK、App 独立枚举，核对入口与 Catalog、项目和目标、成员大小和摘要，验证工具未链接、作者源和暂存数据未分发。检查移动包级输入索引与产品主块互不冲突。重复打包打乱源枚举，比较 Catalog 字节与成员摘要，排除物理路径及发布修订。
- [x] **18.4** 重跑自测，要求 0 failures。`git commit -m "test: 校验正式游戏包的资产和工具边界"`。在提交上执行完整矩阵，保存原始计数、首次失败及每次复验。整分支评审 `git diff main...HEAD`，重点追踪五个 Review Focus、旧路径残留、迁移回退和实际打包边界。
- [x] **18.5** 更新说明、规范与 ADR 的实施状态，保留历史决策与草案状态，列出后续 DLC 真实挂载与 T09 复验入口。在本计划记录最终提交、tree、平台证据和缺口。`git diff --check` 通过后 `git commit -m "docs: 归档资产系统阶段六验收与扩展交接"`。
- [x] **18.6** 确认评审与约定验收完成、必要结论已纳入 Git、无运行任务依赖，核对 SDD 绝对路径与目录链接后仅删除本计划的临时目录。失败或暂停保留现场。保留测试、规格、计划及其他构建树。分支整合由用户决定。

## 平台矩阵与完成判据

> 2026-12-31 根据用户最新要求，本阶段 macOS 和 iOS 只要求编译通过。下表中的 Apple 设备运行、实窗、Metal 呈现、签名与安装步骤保留作后续参考，不计入当前退出条件。其余平台按实际环境分列验证。

任务 13 用升级副本，任务 16 切至正式来源，任务 17 定向验证退役影响，任务 18 执行最终 Full 与未被同图覆盖的专项。所有图从共享仓库根配置。`HOST` 依次取 `windows`、`linux`、`macos`。每个平台先设置 LLVM_ROOT，保留正式版本锁，串行使用同一桌面。Windows 先跑，Ubuntu 用 `ssh -o BatchMode=yes moozen-ubuntu` 进入 `/home/moozen/WindowsGit/PanguEngine`，Mac 用 `ssh -o BatchMode=yes moozen-macos` 进入 `/Users/moozen/WindowsGit/PanguEngine`，不得复制源码另建临时 checkout。

| 范围 | 命令与证据 |
| --- | --- |
| 桌面 Full | `cmake --preset HOST-tests`、`cmake --build --preset HOST-full`、`ctest --preset HOST-full --no-tests=error --output-on-failure`。用 `ctest --preset HOST-full -N` 核对注册清单及各平台差异。保留 SceneGraph、Input、Window、Renderer、Asset、工具、构建、部署与测试分类回归 |
| 真实项目入口 | Windows 运行 `.\Scripts\build.ps1 build -Project .\Projects\OriginGame`，再加 `-Kind Game -LinkMode Modular -Target OriginGameDeployGame` 和 `-Kind Game -LinkMode Monolithic -Target OriginGameDeployGame` 分别运行。Unix 运行 `bash Scripts/build.sh build --project Projects/OriginGame`，再分别加 `--kind Game --link-mode Modular --target OriginGameDeployGame` 和 `--kind Game --link-mode Monolithic --target OriginGameDeployGame`。不传显式 Stage 路径。核对正式项目源树零改动 |
| 编辑器与实窗 | `cmake -P Tests/SceneGraph/InteractiveEditor.cmake`、`cmake -DoriginSource=project -P Tests/SceneGraph/EditorAssetFlow.cmake`（任务 13 用 `upgrade`）。`cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake`、`cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake`，后者再加 `-DverifyGraphics=ON` 置于 `-P` 前。验证两种链接模式的 Development、Deploy、无源启动、拒绝、重开、回退和用户文件 |
| Ubuntu、Mac 条件 | 按[Ubuntu 桌面指南](../../misc/unlock-ubuntu-screen.md)核对 seat0，唤醒解锁原会话并在结束后复锁。只有失败或无本地会话才按[隔离指南](../../misc/ubuntu-wayland-virtual-display.md)补验。另按[场景测试说明](../../../Tests/SceneGraph/README.md)运行 `dbus-run-session -- cmake -P Tests/SceneGraph/WaylandRecovery.cmake`。Mac 分列 AppKit、Metal、实窗与权限预检，缺失条件保留待验 |
| Android | Windows 运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake` 和 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/OriginAssetTests.cmake`。按[设备指南](../../misc/unlock-android-screen.md)选择已授权设备，再运行 `cmake -DverifyDevice=ON -DANDROID_SERIAL=<序列号> -P Tests/BuildSystem/ProjectIntegration/Android/OriginAssetTests.cmake`。安装失败将本轮 APK 复制至 `/sdcard/Download/`，告知文件名并等待手动安装，核对 base.apk 与回执后按[续验说明](../../../Tests/BuildSystem/README.md#手动安装后续验)执行。双模式分列最终链接、验包、触摸、后台恢复、呈现、设备代次与关闭 |
| iOS | Mac 运行 `cmake -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake`、`cmake -P Tests/BuildSystem/ProjectIntegration/iOS/OriginAssetTests.cmake`。两模式分列 arm64 编译、链接、App 结构、Metal 字节码，签名、安装及真机交互仅按实测记载 |
| 压力与取消 | `ctest --preset windows-full --repeat until-fail:50 -R 'PreviewQueue[.]|EditorStage[.]|RenderUpdate[.]|AssetUpdate[.]|PlaySnapshot[.]' --no-tests=error --output-on-failure`。记录实际用例、轮次、迟到回报、持有与预算峰值、失败点和关窗后剩余任务。500 项批量导入另按任务 5 核对 |

按[验收记录规范](../../../Tests/README.md#平台验证与验收记录)分列提交与 tree、命令、目标、宿主、工具链、链接模式、设备/驱动、用例数、耗时、重试和跳过。无窗口、模拟回放、真实 Forge、实窗和真机分别记载。异轮结果不拼成同树全绿。若基线未变化且整合后与已通过全量的 tree 完全相同，核对提交关系、tree 和工作区，复用全量结果。

## 执行记录

### 2026-12-30　任务 1

- 在 `feat/asset-stage-six` 从 `c5439b70` 接续。红灯 `Invoke-StageSixTest $stage` 完成构建，内层 64/65。仅 `AssetMigration.FrozenOrigin` 失败，仍从正式 OriginGame 查找 `OriginGameModule.cpp.txt`。
- 冻结 `eaa44e5a` 的 12 个文件，按清单补齐 14 个支持文件。三个测试入口和集成副本不再复制正式项目的 Assets、策略或两处待迁移代码。新增独立验证期间作者改写、目标抢占及同方案重试回退检查，正式项目未改动。
- Windows 配置 `cmake --preset windows-tests`，执行 `Invoke-StageSixTest "$stage|$cook"`。改动前及切换夹具后，原 `InterruptedAtEachWrite` 分别在 300.05 秒和 300.04 秒超时。按项目与发布、文档、资源拆分同一完整故障点集合，各组独立初始化并串行执行，保留失败、恢复、重试及回退矩阵，时限不变。
- 分组后重新配置和构建，联合筛选内层 AssetStage 65/65、BuiltinCook 22/22，Forge 21/22，仅项目与发布组在同盘负载下超时（CTest 记录 320.12 秒）。使用相同二进制执行 `ctest --preset windows-full --no-tests=error --output-on-failure -R '^BuildTools[.]PanguBuiltinForge[.]Cook$'`，外层 770.65 秒通过，内层 22/22。三组分别记录 9、6、7 个写点。FrozenOrigin、MigrationRecovery、OriginMigrationCook 及 BuiltinCook.RecoveryMatrix 均已执行，无跳过。RealDoor 验证两次放置共享 wall，真实转换为 2 网格、2 纹理。
- `clang-format --dry-run --Werror` 通过。`clang-tidy -p` 分别使用 `Build/Windows/Tests/PanguBuildTool` 和 `Build/Windows/Tests/PanguBuiltinForge`，改动文件无诊断，公共夹具与 MSVC STL 有既有告警。保留 Windows 磁盘争用引发的超时风险。其他平台未验证。
- 提交 `2f0730a5` 后在干净树运行升级脚本成功。`Engine.commit` 锁定 `2f0730a5`，本地 override 为 OFF。重复写入被拒绝，181 个文件的摘要未变。

### 2026-12-30　任务 2

- 以 `2f0730a5` 为基线。Windows 红灯执行 `cmake --preset windows-tests` 和 `Invoke-StageSixTest 'AssetRegistryParity[.]'`。依赖扫描在 `AssetRegistryParityTests.cpp:8` 报 `'AuthorProject.h' file not found`，未使用旧二进制。
- AssetTools 在 Editor 和独立工具图私有使用 toml++。Stage、独立 Cook 和 Editor 复用挂载、Owner、映射、Schema、选择规则与渲染角色解码。只读浏览不授权写入，宿主仍须独立校验 Project 白名单。尚无可信外部提供方时可浏览并报告引用不完整，禁止判断可删除。
- 初次构建暴露 Windows `max` 宏与 JSON 对尚未定义的默认值类型进行重载转换的问题。改用 `UINT64_MAX` 及独立命名的部署转换函数。Windows 六路补构建后用原 preset 复核。
- `cmake --build --preset windows-full --parallel 6` 与 `cmake --build --preset windows-full` 均成功。执行 `ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R 'AssetRegistryParity[.]|AssetIndex[.]|^BuildTools[.]PanguBuildTool[.](AssetStage|BuiltinCook)$'`。Editor 10/10、BuiltinCook 22/22 通过。AssetStage 首轮 65/66，新 `StageCommand.AuthorPolicy` 通过，`DesktopPublish.VersionMemberAppearsWhileRevalidatingInputs` 在 `writer.Await("revalidate-inputs")` 等待失败（用例 20.05 秒）。
- 用同一二进制设置 `CTEST_PARALLEL_LEVEL=1`，单独复跑 `ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R '^BuildTools[.]PanguBuildTool[.]AssetStage$'`。内层 66/66 通过，前述用例 5.04 秒，保留高负载时等待超时风险。`ctest --test-dir Build/Windows/Tests/PanguBuiltinForge --parallel 1 --no-tests=error --output-on-failure -R 'StageForge[.]RenderDefaults$'` 通过 1/1。无意外跳过。
- `clang-format --dry-run --Werror` 检查 20 个 C++ 文件通过。`clang-tidy -p` 使用 `Build/Windows/Tests/{Engine,PanguBuildTool}`，待工具图生成 modmap 后复检。改动行无诊断，保留 EditorPanels 旧行、公共夹具、SceneDocumentSession 和 MSVC STL 的既有告警。其他平台与 Forge 全组未验，正式 OriginGame 未改动。
- 任务 2 已提交为 `f306f828`。

### 2026-12-30　任务 3

- 以 `f306f828` 为基线。Windows 执行 `cmake --preset windows-tests` 和 `Invoke-StageSixTest 'AuthorDocument[.]'`，构建使用 `--parallel 6`。红灯在 `AuthorDocumentTests.cpp:5` 报缺少 `AuthorReferences.h`，未执行旧程序。
- 复用 v2 原生字段编解码和 AssetTools 资源字段分析。文档保留原始值、标签和覆盖位置，未知成员按 JSON Pointer 拒收。分析版本升级至 2。编辑器按规范键和稳定身份装入未列入发布根的场景，成功提交、撤销和重做递增修订。只允许宿主实体 Project/Assets 下的 Project 域 /Game 来源写入。反查包含当前内存、磁盘原始边、策略和辅助输入。未验证的 requiredExternal 声明定位到对应数组。
- 新增接线后重新配置。修正工具图 JSON Pointer 构造和重复声明后，首次运行 29/32，`RoundTripAndConflict` 返回 kSaveFailed 而非 kVersionChanged，两项正常保存也失败。补齐 Windows 独占临时文件句柄的读取属性权限，清理作用域从创建成功即生效。增加身份、额外挂载及外部声明用例后复验 35/35 通过。
- 复核命令为 `cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AuthorDocument[.]|Editing[.]|SceneSwitch[.]|AssetRegistryParity[.]'`。加上独立磁盘刷新及正式 `PlanCook` 断言后 35/35 通过，9 项新用例均执行。未保存的覆盖不影响正式 Cook 计划。
- 最终代码重复上述构建与筛选，35/35 通过。补跑 `ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R '([.]Document|EditorPosition)[.]'`，9/9 通过。`ctest --test-dir Build/Windows/Tests/PanguBuildTool --parallel 1 --no-tests=error --output-on-failure -R 'AssetAnalysis[.]NativeVersions$|AssetDatabase[.]|AssetCookPlan[.]'`，9/9 通过。均无跳过。
- `clang-format --dry-run --Werror` 通过 23 个文件，`clang-tidy -p Build/Windows/Tests/Engine` 检查 13 个翻译单元。编辑期间曾读到未写完的声明，完整复检及定向重检后改动行无诊断，保留 SceneDocumentSession 旧行和 MSVC STL 提示。未验其他平台和全量 CTest，POSIX 锁须其他写者协作。正式项目未改动。

#### 任务 3 第一轮评审修复

- 初版提交 `5d1c08c1`。Ubuntu 在初版执行 `linux-tests` 配置和 `linux-full --target PanguSceneEditorCoreTests`，定向 35/35 通过（1.27 秒）。该结果仅覆盖修复前的提交。
- Windows 在此基线上新增用例，执行 `cmake --build --preset windows-full --parallel 6` 与 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AuthorDocument[.]'`。红灯 9/13，复现 Prefab 编辑未经确认被切换、保存未报告 Prefab 冲突、跨项目反查和无效引用未报错。
- 切换、关闭、保存和工具栏统一依据会话内所有脏文档。保存前先检查整组已知冲突，再逐文件复核和替换。工作区绑定 Project 身份，反查拒绝不同项目。无效作者引用报告 JSON Pointer 和包含放置的字段键，格式正确但尚无产品的引用可继续编辑。
- Windows 重建并执行 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AuthorDocument[.]|Editing[.]|SceneSwitch[.]|AssetRegistryParity[.]|EditorPlay[.](CloseCancelPreservesWorld|SkippedCloseFrameUsesNativeDecision|SaveFailureResumesAndSaveWritesAuthoringPose)$|EditorPosition[.]'`，首次 44/44 通过。
- 增加同项目编辑期间刷新索引后立即保存、切换并重读 Prefab 的断言，按文件记录保存时的索引代次。再次运行相同构建和筛选，44/44 通过（5.29 秒），无意外跳过。`clang-format --dry-run --Werror` 检查 10 个文件、`clang-tidy -p Build/Windows/Tests/Engine` 检查 7 个翻译单元并复检 2 个，改动行无诊断。保留 SceneDocumentSession、EditorPanels 旧行与 MSVC STL 提示。逐文件原子替换，预检后若出现新的 I/O 失败，旧工作区保留，已成功写入的文件可能先行落盘。
- 第一轮修复提交 `ae291da5`。Ubuntu 共享源码，Clang 23.1.0、CMake 4.4.2，执行 `cmake --preset linux-tests` 和 `cmake --build --preset linux-full --target PanguSceneEditorCoreTests PanguSceneEditorFrontendTests --parallel 3`。Linux Full CTest 筛选 Core 的 AuthorDocument、Editing、SceneSwitch、AssetRegistryParity、EditorPosition 和 Frontend 的 EditorPlay，51/51 通过，1.61 秒。

### 2026-12-30　任务 4

- 以 `ae291da5` 为基线，Windows Clang 23.1.5、CMake 4.4.3。首次配置因沙箱拒绝路径规范化而中止。授权后运行 `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6`，红灯为 `AssetEditTests.cpp:3` 找不到 `AssetEdits.h`，未使用旧二进制。
- 通过宿主实体 Project/Assets 白名单和启用的 Project Owner 限定写入。移出须绑定额外未挂载的实体目录。计划记录项目与策略输入、磁盘快照、文档修订、来源和父目录身份、摘要及具体路径确认位置。无场景时仍可独立绑定空工作区。外部移错的源按实体身份关联历史记录，重复身份由作者指定副本处理。
- 受保护目录内独占创建，成对移动使用无覆盖改名，删除及修复先保留原件。提交前两次核对并重扫，刷新通过后按 ID 更新工作区路径与撤销记录。回滚时若原路径被占用，保留对方文件，原件备份路径在同项目会话内随刷新保留，要求人工核实。POSIX 文件锁须写者协作，未实现进程崩溃后的日志重放。
- 新增接线后重新配置。初次运行 `AssetEdit[.]`，夹具缺少 `initialMappings`，补上空数组后定向构建 `--target PanguSceneEditorCoreTests`，6/6 通过。扩充回滚记录时一次增量构建与索引头文件改动重叠，发生访问异常。停止并行编辑并统一重建受影响目标后，三组合计 25/25 通过，10.93 秒。
- 再补外部改名、刷新失败回滚用例和清理后的成员集合复核。最终执行 `cmake --build --preset windows-full --parallel 6`、`ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetEdit[.]|AuthorDocument[.]|AssetRegistryParity[.]'`，26/26 通过，10.81 秒，含 8 个 AssetEdit 用例。相同 CTest 命令改用 `-R '^PanguSceneEditorCoreTests[.](Editing|SceneSwitch|EditorPosition)[.]|^PanguSceneEditorFrontendTests[.]EditorPlay[.]'`，33/33 通过，7.87 秒，无跳过。
- `clang-format --dry-run --Werror` 检查 15 个文件，`clang-tidy -p Build/Windows/Tests/Engine` 检查 8 个翻译单元并定向复查 4 个，改动行无诊断。保留 MSVC STL、SceneDocumentSession 旧行及链接器 xinput.lib 提示。未运行其他平台或全量 CTest，正式 OriginGame 未改动。

#### 任务 4 第一轮评审修复

- 修复前提交 `1d720ada`。Ubuntu 共享源码执行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguSceneEditorCoreTests` 和 Linux Full CTest，筛选 AssetEdit、AuthorDocument、Editing、SceneSwitch、AssetRegistryParity，47/47 通过（1.81 秒）。
- 同一提交在 macOS 14.8.9 共享源码执行 `cmake --preset macos-tests`、`cmake --build --preset macos-full --target PanguSceneEditorCoreTests` 和 macOS Full CTest，相同筛选 47/47 通过（7.62 秒）。以上两项均不含本轮修复。
- Windows 红灯执行 `cmake --build --preset windows-full --target PanguSceneEditorCoreTests --parallel 6` 及 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetEdit[.](GltfImageDependencies|ReleasedOriginalKey|PhysicalMoveOutBoundary)$'`。1/3 通过。带 `images[].uri` 的 glTF 未阻止 PNG 被移走或删除，原键仍持有已移动的身份。Windows 已有打开目录时核验拼写的保护，大小写别名用例在此平台原已通过。
- FindAuthorUses 对照版本化 glTF 原文，按挂载根解析外部图像并返回精确位置，保留 data URI 和 bufferView。无法核对的路径或扩展阻止移动与删除。图像位置不加入网格 Cook 输入。索引仅在源及伴随文件均已离开旧键时释放历史记录。移动到根外前，双向核验授权目录和所有挂载根的实体身份及祖先链。
- Windows 执行 `cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetEdit[.]|AuthorDocument[.]|AssetRegistryParity[.]|^PanguSceneEditorCoreTests[.](Editing|SceneSwitch|EditorPosition)[.]|^PanguSceneEditorFrontendTests[.]EditorPlay[.]'`，62/62 通过（16.37 秒）。修正测试初始化器的尾逗号后定向重建 `PanguSceneEditorCoreTests`，复跑相同筛选 62/62 通过（11.47 秒），无跳过。PhysicalMoveOutBoundary 记录 `caseInsensitiveVolume=true`。
- `clang-format --dry-run --Werror` 检查 5 个文件，`clang-tidy -p Build/Windows/Tests/Engine` 检查 4 个翻译单元并复查测试，改动行无诊断。保留 MSVC STL 和链接器 xinput.lib 既有提示。本轮未跑 Windows 全量 CTest，修复后 Ubuntu 和 macOS 待复验。
- 修复提交 `62400494` 在共享源码上沿用 `1d720ada` 的配置、目标及筛选，Ubuntu 50/50 通过（2.10 秒），macOS 50/50 通过（7.91 秒）。PhysicalMoveOutBoundary 的 XML 在 Linux 记录 `caseInsensitiveVolume=false`，在 macOS 记录 `caseInsensitiveVolume=true`。

#### 任务 5 资产浏览器与批量确认

- 基线 `62400494`。Windows 执行 `cmake --preset windows-tests` 并按 `Invoke-StageSixTest 'AssetBrowser[.]'` 构建（加 `--parallel 6`）。配置时沙箱阻止规范化路径，授权后重试成功。红灯出现在依赖扫描，`AssetBrowserTests.cpp:2` 缺少 `AssetBrowser.h`，因此没有运行旧测试程序。
- Assets 面板以值保存查询结果和待确认项，按 Epoch 和查询条件刷新列表。仅在选中资产并展开引用时查询工作区，空场景使用宿主绑定的空工作区。菜单区分补回原身份、待决定、冲突副本与只读来源。确认导入后每帧先处理取消，再最多预检和提交一项。路径影响另行逐项复核，源被替换的项拒绝执行。由项目纹理主产品创建材质沿用任务 4 独占写入。
- 显式作者策略优先，默认检查项目内 `AssetStage.json`，损坏时报告错误。导入设置在现有求值路径记录覆盖顺序，分析缓存布局升至 3，旧缓存按版本失配重新分析。Stage v1 和产品格式保持不变。
- 首轮 `cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetBrowser[.]|AssetEdit[.]|EditorRouting[.]'` 通过 24/24（36.34 秒）。Batch500 的 37 次 Pump 共 8295 毫秒，平均约 224 毫秒，463 项取消。每项仍同步复核全部挂载根，提交帧可能卡顿。该轮不含后加的键盘焦点、缓存命中和路径复核断言。
- 扩展用例后首次构建 `PanguSceneEditorFrontendTests` 暴露 `RunEditorLoop` 链接依赖。将宿主和面板共用的刷新逻辑移至 AssetBrowser.cpp，保留窗口循环的生产接线。重建后 SameName、ReviewChanges、RefreshWithKeyboardFocus 通过 3/3（4.00 秒）。补测空工作区修复及删除后重跑上述 Windows 完整构建与定向筛选，27/27 通过（20.26 秒），其中 AssetBrowser 7 项。Batch500 的 XML 记录 37 次 Pump 共 9822 毫秒，单次平均约 265 毫秒。
- 额外执行 `ctest --preset windows-full --no-tests=error --output-on-failure -R '^BuildTools[.]PanguBuildTool[.]AssetTools$|AssetRegistryParity[.]|EditorText[.]|EditorHost[.]OneWindowDockLayout'`，12/12 通过（22.82 秒）。核对 AssetTools 内层日志，42/42 通过（19.88 秒），含 AssetDatabase 的 ColdWarmParity、Invalidation、Recovery。以上均无跳过。
- `clang-format --dry-run --Werror` 检查 15 个自有 C++ 文件。首轮静态检查读取到正在改写的面板头文件。完成编辑后 `clang-tidy -p Build/Windows/Tests/Engine` 检查 8 个翻译单元，并复查 AssetBrowser、EditorRuntime 和测试，改动行无诊断。保留原面板和文档会话、MSVC STL 及 xinput.lib 的既有提示。尚未执行全量 CTest、真实窗口操作、Linux 和 macOS 验收，未改动正式 OriginGame。

#### 任务 5 第一轮评审修复

- 修复前提交 `e1db6f9a`。Ubuntu 共享源码执行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguSceneEditorCoreTests PanguSceneEditorFrontendTests --parallel 3` 和 `ctest --preset linux-full --no-tests=error --output-on-failure -R 'AssetBrowser[.]|AssetEdit[.]|EditorRouting[.]'`，27/27 通过（3.15 秒），Batch500 记录 `pump37Ms=1395`。不含本轮修复。
- Windows 红灯执行 `cmake --build --preset windows-full --parallel 6 --target PanguSceneEditorFrontendTests` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetBrowser[.](MixedDecisions|DistinctRejections)$'`。0/2 通过（2.88 秒），第三项无法加入待确认批次，占用目标与恢复 ID 不符显示相同原因。
- 待确认批次可追加导入项，按源键修改新建、恢复路径或原 ID 配对决定。缺少决定时禁止确认。重复筛选保留已选决定及最初观察到的文件，明确批量新建时跳过已知原身份。资产选择同时保存键和 ID，按唯一 ID 跟随移动，原 ID 消失且同键换号时取消选择。Plan 和 Apply 保留原签名，事务层区分目标占用、身份不符、准备、写入、复核和回滚失败等原因。
- Windows 执行 `cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetBrowser[.]|AssetEdit[.]|EditorRouting[.]'`，30/30 通过（17.55 秒），Batch500 记录 `pump37Ms=8959`。补充重复加入未决定项的断言并修正静态诊断后，以 `--target PanguSceneEditorCoreTests PanguSceneEditorFrontendTests` 重建两目标，执行 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetBrowser[.]|AssetEdit[.]|EditorRouting[.]|EditorText[.]|AssetRegistryParity[.]|EditorHost[.]OneWindowDockLayout'`，41/41 通过（19.08 秒），均无跳过。末轮 37 次 Pump 为 11161 毫秒，同步执行仍有帧卡顿风险。
- `clang-format --dry-run --Werror` 检查 10 个 C++ 文件，`clang-tidy -p Build/Windows/Tests/Engine` 检查 6 个翻译单元，修正后复查 AssetBrowser、EditorPanels 及浏览器测试。改动行无诊断，保留原面板和文档会话的既有提示。本轮未执行全量 CTest、真实窗口操作或修复后的跨平台验收。
- 评审修复提交 `8fe520c0`。Ubuntu 共享源码执行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguSceneEditorCoreTests PanguSceneEditorFrontendTests --parallel 3` 和 `ctest --preset linux-full --no-tests=error --output-on-failure -R 'AssetBrowser[.]|AssetEdit[.]|EditorRouting[.]'`，30/30 通过（3.17 秒）。

#### 任务 6　类型化拖放与单步撤销

- Windows 基于 `8fe520c0`。沙箱内配置时无法解析构建根，授权后 `cmake --preset windows-tests` 成功。按计划用 `Invoke-StageSixTest 'AssetDrop[.]'`（构建加 `--parallel 6`）验证红灯，`AssetDropTests.cpp:4` 报错 `'AssetDrop.h' file not found`，未运行旧二进制。新增 Core 接线后重新配置，两项 Core 测试首次通过。
- 浏览器持有拖动快照，ImGui 仅传一次性令牌。放下时复核项目输入、索引纪元、会话、修订、磁盘版本、源和伴随文件、域权限及所选节点的 Schema。单次 SetField 事务写根场景，保留原引用策略，继承值与省略 subId 的等价引用都不增加历史。
- `EditorRouting.AssetDragFocus` 首轮连续拖动时第二次按下触发双击，Inspector 切到源资产，目标不再接收。限制双击后，实际 ImGui 面板回归覆盖错拖、刷新拒绝、令牌失效、焦点与成功写入。Windows `Invoke-StageSixTest 'AssetDrop[.]|AuthorDocument[.]|EditorRouting[.]'` 首轮 27/27 通过（4.42 秒）。另执行 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetBrowser[.]|SceneSwitch[.]|EditorText[.]|EditorHost[.]OneWindowDockLayout'`，22/22 通过（17.83 秒）。
- 补充未验证外部域拒绝和无效拖动诊断后，`cmake --build --preset windows-full --parallel 6` 成功，`ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetDrop[.]|AuthorDocument[.]|EditorRouting[.]'` 28/28 通过（5.93 秒），无跳过。覆盖新增放置覆盖、既有覆盖、保存或 Prefab 外部改写导致的拖动失效、撤销重做、保存重开和反向引用。
- `clang-format --dry-run --Werror` 检查 12 个自有 C++ 文件，`clang-tidy -p Build/Windows/Tests/Engine` 检查 7 个翻译单元，修正后复查涉及文件，改动行无诊断。保留原面板和文档会话、xinput.lib 的既有提示。放下时同步核对文件，超大源的延迟未测。未执行全量 CTest、真实窗口及跨平台验收，正式渲染产品投影留给任务 11。

#### 任务 6 第一轮评审修复

- 任务 6 首次提交 `c81560dc`。修复前 Ubuntu 执行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguSceneEditorCoreTests PanguSceneEditorFrontendTests --parallel 3` 和 `ctest --preset linux-full --no-tests=error --output-on-failure -R 'AssetDrop[.]|AuthorDocument[.]|EditorRouting[.]'`，28/28 通过（1.21 秒）。
- Windows 先执行 `cmake --build --preset windows-full --parallel 6 --target PanguSceneEditorCoreTests` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetDrop[.]ChangedIntermediatePrefab$'`，0/1 通过（3.25 秒）。中间 Prefab 同路径换号但未刷新时，拖放错误成功，修订从 2 变为 3，重做丢失。
- 沿所选对象的完整放置路径逐层复核文档身份和磁盘版本，再核对末端与合成节点来源一致。测试先完成正常的嵌套拖放和撤销，确认过期拖放不改变场景、选择、修订和历史，并实做重做比对场景。
- Windows `cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetDrop[.]|AuthorDocument[.]|EditorRouting[.]'`，29/29 通过（6.92 秒），新增用例 XML 为 completed，无跳过。`clang-format --dry-run --Werror` 和 `clang-tidy -p Build/Windows/Tests/Engine` 检查 AssetDrop.cpp 与 AssetDropTests.cpp，改动行无诊断，保留 SceneDocumentSession.h 原有冗余初始化提示。未执行全量 CTest、实窗及修复后的跨平台验收。
- 任务 6 修复提交 `4272c04e` 在 Ubuntu 按上轮相同配置、构建及筛选命令复验，29/29 通过（1.27 秒）。

#### 任务 7　独立开发包与构建回执

- 基于 `4272c04e` 的 Windows 工作树。先接入迁移副本测试，`cmake --preset windows-tests` 后运行 `cmake --build --preset windows-full --parallel 6`，因缺少 `PreviewStage.h` 获得红灯。实现后修正命名空间；首次 `$stage` 内层 66/67，长路径影响候选写入及旧目录清理。测试工具改用构建图固定的 `<PANGU_TEST_ARTIFACT_ROOT>/Preview` 短根。隔离用例定向通过后，真实 Forge 用例因新坏模型漏配伴随文件被全局拒绝，补成独立有效身份和损坏模型。正式项目保持只读。
- Stage v1 直接请求或 `buildGraph` 显式传 `strategy=development`、`layout=bundle`，可用 `previewRoots` 追加已有磁盘产品。生产 `buildRoot` 固定在宿主平台根。工具独占创建 `EditorPreview/<ProjectId>/<targetId>/<batch>`，其下 `Stage`、`Delivery` 分别为 workRoot 和 destination，原请求文件应放在批次外。保留原四参数 RunStageRequest，由内部重载额外传递本轮预览证据。共享指纹合并已保存与附加入口，比较分析平台，完整配置身份另核对 `receipt.targetId`。逐产品输出 `asset/subId/inputHash/rebuilt`，catalogHash 对应 CatalogSetHash。实跑两批 preview-assets 与原 verify-stage（仅传内层 receipt）均成功，指纹和 Catalog 相同，Payload 独立。
- 重新配置并完成上列正式构建，运行 `ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R "$stage|$cook"`。首轮外层 2/3（818.31 秒），内层 BuiltinCook 22/22、AssetStage 67/67、Forge 22/23，无跳过。两条新增用例均通过，覆盖父目录链接、回执拒收、写锁、提交前成员增删、冷建八项、热建零项、预设与 tile 各一项、共享 wall 缓冲两项。
- 唯一失败为内层四路并行的 `BuiltinCookCosts.OriginAndTexture1000` 超时（300.06 秒）。同一工作树、相同时限单独运行 `ctest --test-dir Build/Windows/Tests/PanguBuiltinForge --parallel 1 --no-tests=error --output-on-failure -R '^PanguForgeCookTests[.]BuiltinCookCosts[.]OriginAndTexture1000$'` 并输出 JUnit，1/1 通过（173.89 秒），未调整超时或工具组配置。保留首轮记录。
- `clang-format --dry-run --Werror` 覆盖本项九个 C++ 文件。按目标使用 `clang-tidy -p Build/Windows/Tests/PanguBuildTool` 与 `-p Build/Windows/Tests/PanguBuiltinForge`，仅保留未修改的 BuiltinCookFixture.h:99 末尾逗号提示。最后只补测试初始化列表末尾逗号，重建 PanguAssetStageTests 并复跑 IsolatedReceipt，1/1 通过（4.87 秒）。未跑全量 CTest、实窗及跨平台验收。

#### 任务 7 第一轮评审修复

- 首次提交 `2835c6b1`。Windows 重建 PanguAssetStageTests，运行 `ctest --test-dir Build/Windows/Tests/PanguBuildTool --parallel 1 --no-tests=error --output-on-failure -R '^PanguAssetStageTests[.](StageCommand[.]GraphPreservesAuthorStrategy|PreviewStage[.]IsolatedReceipt)$'`，0/2 通过（5.20 秒）。普通图带 development 和 bundle 时，按磁盘 Shipping 策略生成的回执按原请求核验失败。预览请求误投普通 Stage 时还创建了批次目录。
- 预览以 `previewRoots`（含空数组）或 `buildRoot/EditorPreview` 专属工作区识别。Editor 应在 `buildGraph` 中显式提供 `previewRoots`、`strategy=development`、`layout=bundle`。普通入口在 Cook 前拒绝预览请求。普通图生成和核验均遵循磁盘策略。原 verify-stage 参数不变，核验预览时按预期批次和宿主目标只读绑定 Stage 和 Delivery，拒绝篡改的目的地。
- 运行 `cmake --build --preset windows-full --parallel 6`、`ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R "$stage"` 及 `ctest --test-dir Build/Windows/Tests/PanguBuiltinForge --parallel 1 --no-tests=error --output-on-failure -R '^PanguForgeCookTests[.]OriginMigrationCook[.]PreviewDelta$'`。首次修复与静态检查调整后，AssetStage 外层均为 1/1（78.04、74.68 秒），内层均为 68/68，PreviewDelta 均为 1/1（17.00、15.92 秒），JUnit 无跳过。`clang-format --dry-run --Werror` 和 `clang-tidy -p Build/Windows/Tests/PanguBuildTool` 检查本项文件，改动无诊断，保留 BuiltinCookFixture.h:99 原提示。本轮未跑其余 Forge 用例、全量 CTest 或跨平台验收。

### 任务 8　自动重建、乱序结果与关窗排空

- 补记任务 7 第一轮修复 `f10ace7b`。Windows `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6` 首次有效红灯为 PreviewQueueTests.cpp:1 缺少 PreviewBuildQueue.h。加入队列后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'PreviewQueue[.]'` 通过 2/2。
- 三个独立后台 worker 共享有限调度器。保存、导入、目录信号及定期内容复扫触发检查，按磁盘指纹、所需产品和目标合并。同图预览工具生成隔离开发包，沿原请求执行 verify-stage 并复核清单摘要、完整目标、批次和产品键。交付前再次复扫，跨会话或修订的结果只释放。关闭先撤销交付，取消排队任务，回收所属进程树，排空后释放 Editor CodePin。
- 工具恢复用例首版误调用旧 FindScene，换为作者索引 FindEntry。组合重跑时残留的工具副本使缺失前提失效（12/13），改成每轮独立路径。按上述配置和构建命令以及 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'PreviewQueue[.]|AssetBrowser[.]'` 复验，最终 13/13（16.00 秒）。三个新用例 XML 均无跳过或禁用，覆盖迟到重试、错误链接变体、关窗前已运行与待执行工作、缺工具下编辑保存、恢复后单次交付及等长改写还原 mtime。
- 七个 C++ 文件通过 `clang-format --dry-run --Werror`。四个翻译单元按 `clang-tidy -p Build/Windows/Tests/Engine` 检查，改动无诊断，保留未修改的 SceneDocumentSession.h、SceneEditorModule.h 提示。已发布批次保留至宿主确认读者全部释放，Task 10 从 State::PumpBuilds 接入值型结果。未做全量 CTest、跨平台、实窗及 GPU 验证。

#### 任务 8 第一轮评审修复

- 初次提交 `a94b7e4a`。修复前 Ubuntu 配置 linux-tests、构建 linux-full 的 PanguSceneEditorCoreTests 和 PanguSceneEditorFrontendTests（--parallel 3），linux-full 定向 PreviewQueue 与 AssetBrowser 通过 13/13（2.64 秒）。
- Windows `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6`、`ctest --preset windows-full --no-tests=error --output-on-failure -R 'PreviewQueue[.](PolicyRefresh|DeliveryInputs|NewSession)'` 首次 1/3（3.61 秒）。同队列 NewSession 隔离有效，策略只改空白却无法继续复制场景，末轮扫描与领取之间的场景改写、成员增加均误交付。补测按需 glTF 缓冲等长改写，仍 1/3（7.24 秒）。
- 作者文件证据变化时更新索引，继续按有效语义复用产品。仅待交付候选通过身份与修订检查后，同步复核完整挂载成员、文件摘要、按需输入及策略，失败标记过期并安排重试。交付所在帧有一次复核成本，普通帧不做全盘同步扫描。
- 重建 windows-full 后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'PreviewQueue[.]|AssetBrowser[.]'` 通过 16/16（13.68 秒）。六项 PreviewQueue XML 无跳过或禁用。四个改动的 C++ 文件通过 `clang-format --dry-run --Werror`，两份翻译单元及包含的头文件经 `clang-tidy -p Build/Windows/Tests/Engine` 检查，改动无诊断。此轮未重新执行跨平台或实窗验证。
- 补记修复提交 `ca731e45`。在 Ubuntu 共享源码上重新配置 `cmake --preset linux-tests`、构建 `cmake --build --preset linux-full --target PanguSceneEditorCoreTests PanguSceneEditorFrontendTests --parallel 3`，linux-full 定向 `PreviewQueue[.]|AssetBrowser[.]` 通过 16/16（5.04 秒）。

### 任务 9　运行时按组报告接纳、变化与失败

- Windows 以 `ca731e45` 为基线，`cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6`。首轮有效红灯为 AssetUpdateTests.cpp:363 与 RenderUpdateTests.cpp:321 缺少 UpdateReport，后者第 322 行提交只接受一个参数。实现后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetUpdate[.]|RenderUpdate[.]'` 通过 38/38（3.85 秒）。
- Commit 单参和报告重载共用一次提交。每组记录当前实际来源、错误阶段和引用路径，按子先父后报告变化，Notify 失败保留已提交状态。纯迁移、改名和标签变化不增加修订。首次读取重建有效等待者的装配路径，主动取消的请求保持取消。DrainLoader 在撤销候选后解除对应订阅和代码保护。身份绑定的已加载 Scene 只重验一次。
- 按同一构建命令重建后，`ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetUpdate[.]|RenderUpdate[.]|SceneTransfers[.]|AssetClose[.]'` 首次 58/59（5.98 秒）。LateBorrowRejectsWholeGroup 新断言遗漏独立换源组。分别核对拒绝与接纳，加入 DrainSubscription 后 60/60（4.79 秒）。再以 `-R 'AssetUpdate[.]|RenderUpdate[.]|SceneTransfers[.]|AssetClose[.]|Asset(Domain|Batch|Request|Sync|Budget|Record)[.]|RenderBinding[.]'` 扩展验证，首次 140/140（9.57 秒），静态检查修正后 140/140（7.55 秒），逐项核对 140 份 XML 均实际运行且无跳过。
- 13 个 C++ 文件通过 `clang-format --dry-run --Werror`，9 个翻译单元按 `clang-tidy -p Build/Windows/Tests/Engine` 检查，改动无诊断，保留未修改的 AssetRef.h:39 提示。T09 使用受控第二来源。Shader 内容变化保守携带 Layout，由登记的参与者重验。现有 FSL 独立部署，本轮未验证真实 Shader 管线热更新、DLC 挂载、实机 GPU、其他平台或全量 CTest。

#### 任务 9 第一轮评审修复

- 初次提交 `2f0ce0bc`。修复前 Ubuntu 共享源码 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguAssetDomainTests PanguAssetLoaderTests PanguRendererTests --parallel 3`，linux-full 同 11 套件通过 140/140（2.22 秒）。
- Windows 复用 windows-tests，`cmake --build --preset windows-full --parallel 6` 首次在 AssetUpdateTests.cpp:546 因缺少三参 PrepareUpdate、RenderUpdateTests.cpp:84、473 因缺少 ShaderInterface 和 BindShaderPipeline 编译失败。实现后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetUpdate[.]AllRejected|RenderUpdate[.]ShaderInterface'` 首次 1/2（4.35 秒），新 Shader 夹具的成员表未排序，Catalog 正确拒绝。按成员名排序并重建后 2/2（3.04 秒）。
- 全组拒绝时 `PrepareUpdate(source, reason, report)` 保留原错误并交出每组证据，有票据时统一由 CommitUpdate 填写最终报告。HostAssets 显式绑定使用中的 Shader 接口，RenderAssetUpdates 在准备期间按管线检查需求槽位，重复阶段合并，无关绑定不触发。准备后新增的相关管线须重新提案，不兼容时保留原组版本与来源。测试模块只提供受控 Shader 接口，现有 FSL 仍独立部署。
- 同一构建命令后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'AssetUpdate[.]|RenderUpdate[.]|SceneTransfers[.]|AssetClose[.]|Asset(Domain|Batch|Request|Sync|Budget|Record)[.]|RenderBinding[.]'` 通过 142/142（8.09 秒），XML 均完成且无跳过。11 个 C++ 文件通过 `clang-format --dry-run --Werror`，6 个翻译单元按 `clang-tidy -p Build/Windows/Tests/Engine` 检查，改动无诊断，保留原有 AssetRef.h:39 提示。未做 FSL 热替换、实机 GPU 或全量 CTest，修复后跨平台结果另记。
- 修复提交 `839b091b`。Ubuntu 共享源码重新配置 `cmake --preset linux-tests`，构建 `cmake --build --preset linux-full --target PanguAssetDomainTests PanguAssetLoaderTests PanguRendererTests --parallel 3`，linux-full CTest 按上述 Windows 11 套件通过 142/142（2.29 秒）。

### 任务 10　把开发包接入同一宿主与安全点

- Windows `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6` 首次在 EditorStageTests.cpp:1 缺少 EditorStage.h，未运行旧二进制。定向构建 `cmake --build Build/Windows/Tests/Engine --target PanguEditorStageTests --parallel 6` 后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'EditorStage[.]'` 首次 1/2，驻留材质阻止删除。断言保留旧组、显式卸载后再回退，复验 2/2。加入固定包证据、可见 Mesh、设备重建及上传失败后 4/4。
- `EditorStage.SharedHost` 补冷 Soft 材质和全部准备失败的断言，首次 0/1，新材质在目标纹理被拒后仍可加载。增加默认关闭的 `GroupsSoftMapping`，仅桌面编辑器宿主将材质与已安装 Soft 纹理同组，不预加载冷目标。可见网格变化整组拒绝，消费者退出后可重新提案。首包不加载 Cook 场景。后续由管理器在帧间切换，按实际运行批次和产品维护来源，逐组保留失败链。
- 同一 Windows 完整构建命令后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'EditorStage[.]|StageStartup[.]|RenderUpdate[.]|PreviewQueue[.]|AssetUpdate[.]'` 通过 65/65（13.43 秒）。补作者策略 Schema、预览 Busy 重试及真实回执对应入口后重新构建，追加 `|RenderBinding[.]|AssetClose[.]` 通过 91/91（7.85 秒），逐一核对 XML，均已完成且无失败或跳过。单独复跑 `EditorStage[.]|StageStartup[.]|RenderUpdate[.]` 通过 38/38（3.02 秒）。
- 最后移除一个 lambda 空参数列表，再次 `cmake --build --preset windows-full --parallel 6` 及上述三套件通过 38/38（4.25 秒）。20 个 C++ 文件通过 `clang-format --dry-run --Werror`，11 个翻译单元使用 `clang-tidy -p Build/Windows/Tests/Engine` 分组检查，修改处无诊断。保留未改文件 AssetRef.h、SceneDocumentSession.h、SceneEditorModule.h 和 MSVC xfilesystem_abi.h 的诊断。上传与重建设备通过测试后端模拟。未实测编辑窗口、无窗口 Editor 入口、真实 GPU、其他平台或全量 CTest。

#### 任务 10 第一轮评审修复

- 初次提交 `8ef012af`。Ubuntu 的 libc++ 在 PreviewWorker.cpp:647 缺少 `std::char_traits<std::byte>`。两处 JSON 入口改用字符数据。Windows 定向构建 PanguEditorStageTests，先跑 `EditorStage[.]VisibleMeshAndUpload` 首次 0/1（2.63 秒），旧 Soft 材质重开后读到像素 03，预期 02。再构建该目标及 PanguSceneEditorFrontendTests，首次因缺少 PreviewDelivery 和 ValidateDelivery 编译失败。
- 更新组同时连接旧来源和新提案中的已安装 Soft 目标，冷材质改绑失败时原纹理保持原版，Soft 引用仍按需读取。设备重开后在重试前核对实际设备内容、旧材质目标以及新旧两组像素。PreviewDelivery 在取消、Busy 或部分失败后保留候选，设备代次变化或消费者退出才重试，重新核对会话、请求和完整输入。用例移走 Cook 工具，验证无需重建、普通帧不重试且失效候选不再提交。
- Windows 复用 windows-tests，`cmake --build --preset windows-full --parallel 6` 后 `ctest --preset windows-full --no-tests=error --output-on-failure -R 'EditorStage[.]|StageStartup[.]|RenderUpdate[.]|PreviewQueue[.]|AssetUpdate[.]|RenderBinding[.]|AssetClose[.]'` 通过 91/91（14.60 秒），整理测试静态诊断后再构建和复验通过 91/91（12.24 秒），XML 全部完成且无跳过。8 个 C++ 文件通过 clang-format，5 个翻译单元按 `clang-tidy -p Build/Windows/Tests/Engine` 检查，修改处无诊断。
- Ubuntu 复用共享源码的 linux-tests 配置，`cmake --build --preset linux-full --target PanguEditorStageTests PanguAssetDomainTests PanguInputIntegrationTests PanguProjectHost --parallel 3` 后 `ctest --preset linux-full --no-tests=error --output-on-failure -R 'EditorStage[.]|RenderUpdate[.]|StageStartup[.]'` 最终 38/38（1.09 秒）。补建 PanguSceneEditorFrontendTests 并筛选 `PreviewQueue[.]`，6/6（3.22 秒）。未运行真实图形设备、编辑窗口及全量 CTest。
- 本轮修复提交 `cebd51f7`。

### 任务 11　内存场景投影与可恢复预览

- Windows `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6` 后，`ctest --preset windows-full --no-tests=error --output-on-failure -R 'AuthorScene[.]'` 首次 0/1，LiveOverride 仍得到字符串，leftMesh 无 Product。新建 Core 翻译单元后重新配置。投影后首次拖放回归失败，改为从内存合成的作者 JSON 保留显式策略。MissingAndRestored 初次缺少预览同步参数，接通后真实缺失材质仍阻断同步。
- 作者与 Cook 共用字段位置标记及覆盖解析。预览按产品身份去重选根，Cook 继续写资源表索引。新增 Core 用例核对 1020 覆盖、独立磁盘规划、Undo、模拟隔离、Hard 与 External。复用 PanguAssetDomainTests 中的线程与渲染夹具检查错误材质、缺失几何体、坏 Soft 纹理、旧来源重开及原位置恢复。仅作者预览显式启用扩展替代。
- 同一完整构建命令后用上述 CTest 命令筛选 `AuthorScene[.]|RenderBinding[.]|WorldRenderScene[.]|SceneRecovery[.]` 通过 44/44（4.43 秒）。扩展回归初次 136/140，补测试端 flecs 组件注册，并在静态检查结束后单独复验曾超时的队列。最终 `--parallel 6` 筛选 `AuthorScene[.]|RenderBinding[.]|WorldRenderScene[.]|SceneRecovery[.]|RenderFallback[.]|AssetDrop[.]|AuthorDocument[.]|EditorStage[.]|RenderUpdate[.]|Play[.]|EditorRouting[.]|EditorHost[.]` 通过 135/135（5.52 秒）。`--parallel 1` 分别筛选 `PreviewQueue[.]` 通过 6/6（11.18 秒）、`^BuildTools[.]PanguBuildTool[.]BuiltinCook$` 通过 1/1，内层 22/22，核对 XML 均执行完成且无跳过。
- `clang-format --dry-run --Werror` 覆盖 23 个 C++ 文件，`clang-tidy -p Build/Windows/Tests/Engine` 覆盖 15 个翻译单元，改动处无诊断。本次使用测试后端和隔离项目，未运行真实窗口、真实 GPU、独立 Game 实包、其他平台或全量 CTest。真实 PlaySnapshot 与副本联调留给后续任务。

#### 任务 11 第一轮评审修复

- 初次提交 `35303800`。修复前 Ubuntu 共享源码使用 linux-tests，linux-full 定向构建 PanguSceneEditorCoreTests、PanguSceneEditorFrontendTests、PanguEditorStageTests、PanguAssetDomainTests、PanguRendererTests、PanguEcsWorldTests，扩展回归含 PreviewQueue 通过 135/135（5.46 秒）。
- Windows 定向构建 `cmake --build Build/Windows/Tests/Engine --target PanguAssetDomainTests --parallel 6` 后筛选 `AuthorScene[.](RestoreMeshFirst|RestoreMaterialFirst|MissingMeshColdTexture)` 首次 0/3。任一方先修好后对应产品仍无显示持有，缺 Mesh 时冷 Soft 纹理未读取。预览独立推进网格及材质请求，分别保留失败和重试凭证，区分各角色的真实持有与默认项。测试核对两种修复顺序、原始失败、旧默认持有释放、实际像素及重复同步不增加物理读取和申请次数。
- 同一定向构建后筛选 `AuthorScene[.]|RenderBinding[.]|RenderFallback[.]` 通过 38/38（3.68 秒）。补充区分材质像素后 `cmake --build --preset windows-full --parallel 6`，扩展筛选首次有 6 个文档与模拟用例超时。保留原时限，`ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R 'AuthorScene[.]|RenderBinding[.]|WorldRenderScene[.]|SceneRecovery[.]|RenderFallback[.]|AssetDrop[.]|AuthorDocument[.]|EditorStage[.]|RenderUpdate[.]|Play[.]|EditorRouting[.]|EditorHost[.]|AssetUpdate[.]|AssetClose[.]'` 通过 167/167（7.72 秒），XML 全部完成无跳过。4 个 C++ 文件通过 clang-format，3 个翻译单元按编译数据库检查 clang-tidy，改动处无诊断。修复后本轮仅验证 Windows 测试后端。
- 修复提交 `c5db1978`。Ubuntu 在同一共享源码上按修复前相同目标和筛选补验 138/138（5.62 秒）。

#### 任务 12　PIE 启动一致性与资产检查器

- 基线 `c5db1978`。Windows 按 `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6`、`ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R '<正则>'`。先用 Frontend 目标参数检查新测试，缺少 AssetInspector.h。首轮正式构建在 PlaySnapshot.NoMixedBatch 等新用例链接时缺少 PreparePlay 和 RuntimeProduct，未进入 CTest。
- 复用 Registry 的源身份及有效设置、发布回执和实际接纳来源。PIE 逐项核对产品闭包，重新读取 v2 源映射，快照请求与实例化分别核对作者修订。首次渲染就绪后才推进模拟，只有明确允许的可选纹理缺失可使用基色替代。无窗口作者试玩复用同一发布队列、接纳和快照校验。检查器只读取管理器状态、失败和持有值，重试由显式操作触发。
- 重新配置并完整构建后首次发现测试时 PanguLogHostTests 超时。保留原时限，筛选 `PlaySnapshot[.]|PlayInput[.]|PlayInputSource[.]|DoorParity[.]|EditorStage[.]` 重试通过 17/17（46.80 秒）。增加真实 Stage 拒绝组后，`cmake --build Build/Windows/Tests/Engine --target PanguEditorStageTests PanguSceneEditorFrontendTests --parallel 6` 同筛选 18/18（20.83 秒）。再执行完整构建，筛选 `PlaySnapshot[.]|PlayInput[.]|PlayInputSource[.]|DoorParity[.]|EditorStage[.]|AuthorScene[.]|Play[.]|EditorPlay[.]|EditorHost[.]|EditorRouting[.]|AssetRecord[.]|AssetBudget[.]|AssetUpdate[.]|AssetClose[.]|RenderFallback[.]|RenderUpdate[.]|PreviewQueue[.]|InputParity[.]|InputAssets[.]` 通过 148/148（16.32 秒）。最后定向构建 PanguProjectHost 和上述两个目标，PanguEditor 链接成功，同首个筛选 18/18（12.89 秒）。核对扩展和末轮 XML 均执行完成，无跳过。
- 31 个自有 C++ 文件通过 clang-format。以 `clang-tidy -p Build/Windows/Tests/Engine` 覆盖 Windows 图中 16 个翻译单元，改动处无诊断。DoorParity 仅在 Linux 和 macOS 图注册，留待提交后补验。本轮未实跑独立项目的 --play、桌面实窗、真实 GPU 或全量 CTest，未改正式项目。

#### 任务 12 第一轮评审修复

- 初次提交 `4225202c`。Ubuntu 在 linux-tests 的 linux-full 构建 PanguSceneEditorFrontendTests、PanguEditorStageTests、PanguProjectHost，筛选 PlaySnapshot、PlayInput、DoorParity 和 EditorStage 得到 20/20（1.01 秒），DoorParityTests.cpp 在该图运行 clang-tidy 未发现自身诊断。macOS 三目标编译和链接成功，CTest 发现时 PanguAssetDomainTests 旧二进制无法解析 SyncWithDiagnostics，未执行目标测试。
- 首帧同步成功时汇总实际采用替代的所有产品。PlayInput 只在首次绑定前保存启动快照，复核沿用原管理器、项目、根场景和工作区修订，仅重查原渲染根的当前策略、基色及依赖闭包，不重开输入、不重建模拟。未通过则停止并在第一步前清理。管理器分离原始失败和各请求入口的最后一条实际路径，失效后不再显示。检查器按入口、父级和失败子项双向定位。
- Windows 复用 windows-tests。先 `cmake --build Build/Windows/Tests/Engine --target PanguEditorStageTests --parallel 6`，再 `ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R 'PlaySnapshot[.]InspectHardFailure'` 首次 0/1（21.01 秒），父材质入口为空且失败链长度为零。新冷读测试按 Frontend 编译参数执行 clang++ -fsyntax-only，缺 ConfirmPlayFallbacks。
- `cmake --build --preset windows-full --parallel 6` 后同 CTest 命令改筛选 `PlaySnapshot[.]|PlayInput[.]|PlayInputSource[.]|DoorParity[.]|EditorStage[.]|RenderFallback[.]|AuthorScene[.]|Asset(Request|Retry|Sync|Update|Close|Load|Record|Budget|Batch|Async|Host)[.]|EditorPlay[.]|EditorRouting[.]|RenderBinding[.]|WorldRenderScene[.]|RenderUpdate[.]|SceneRecovery[.]`，196/196（28.82 秒）。整理测试静态提示后，`cmake --build Build/Windows/Tests/Engine --target PanguProjectHost PanguSceneEditorFrontendTests PanguEditorStageTests PanguAssetDomainTests --parallel 6`，同 CTest 命令筛选 `PlaySnapshot[.]|PlayInput[.]|EditorStage[.]|RenderFallback[.]RetryWaitsForGpu` 通过 20/20（4.49 秒）。两轮 XML 无跳过。19 个文件通过 clang-format，13 个翻译单元按编译数据库运行 clang-tidy，改动处无诊断。修复后本轮仅验证 Windows 测试后端。

- 修复提交 `6ac3a397`。Ubuntu 和 macOS 分别按 linux-tests、macos-tests 的平台 full preset 构建 PanguSceneEditorFrontendTests、PanguEditorStageTests、PanguProjectHost、PanguAssetDomainTests、PanguSceneEditorCoreTests 和 PanguEcsWorldTests。筛选 `PlaySnapshot[.]|PlayInput[.]|DoorParity[.]|EditorStage[.]`，Ubuntu 22/22（1.10 秒），macOS 22/22（20.45 秒）。

#### 任务 13　双场景及隔离图

- Windows 基线 `6ac3a397`，执行 `cmake --preset windows-tests` 和 `cmake --build --preset windows-full --parallel 6`。初次构建 EditorAssetFlowTests.cpp 调用 BuildSceneDrawData 报四参数接口缺失，CTest 尚不能运行。补充并排正交场景绘制后，同一构建成功，`ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R 'EditorAssetFlow[.]|EditorStage[.]|PlaySnapshot[.]'` 13/13（32.64 秒）。SameFrameBoundary 复用 PanguEditorStageTests 的真实 EditorStage 发布夹具、后台线程和两个 World，测试 Renderer 读取两侧槽位的像素版本，按实际依赖纳入该集成目标。
- 隔离图单独编入 Editor 的控件、呈现回执及既有 Forge 故障观察点。定向构建 PanguSceneEditorFrontendTests、PanguEditorStageTests、PanguProjectHost 和 PanguRendererTests，扩展上述筛选加入 SceneDrawData、EditorHost、EditorRouting，36/36（8.91 秒），清理静态诊断后同范围 36/36（24.51 秒）。`python -B Tests/SceneGraph/EditorAssetEvidence.py --self-test` 拒绝复用、错窗、错 PID、旧进程、无新呈现、同 World 和单侧更新。按编译数据库执行 clang-tidy，另带观察宏检查 EditorRuntime 和 EditorPanels，clang-format 按仓库配置核对。
- 干净提交 `9389a75c` 执行 `cmake -DoriginSource=upgrade -P Tests/SceneGraph/EditorAssetFlow.cmake`，迁移成功，Editor 配置按旧模式验证 input.initialMappings，报缺少登记 ID。相同清单传 PanguBuildTool projects 的 --asset-mode stage 正常。当前仅在显式传入副本 AssetStage.json 时使用 Stage 解析，跳过 Editor 旧资产构建，不触发 Game 发布。补入实窗驱动、同进程呈现回执、两种固定步回放和原生观察器，等待版本锁实测。修复上一轮 PowerShell 传给 Python 时中文编码丢失的计划记录。
- 第二轮 `cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R 'EditorAssetFlow[.]|EditorStage[.]|PlaySnapshot[.]'` 13/13（37.41 秒）。`python -B Tests/SceneGraph/EditorAssetEvidence.py --self-test` 七个反例通过。按实际参数附加观察宏检查 EditorRuntime、EditorPanels，clang-tidy 复核夹具及新增测试，整理直接包含。Windows 只运行 Objective-C++ 格式检查，AppKit 目标和平台静态检查需用 Mac。三个 Windows 专项的原生窗口使用同一文件锁，隔离 HOME 只给 Editor 子进程。
- 干净提交 `36eac1df` 按 upgrade 命令完成迁移、Modular Editor 和 Monolithic Game 构建。`PanguEditor --project <副本>/Project.toml --play-scene /Game/Scenes/origin.scene` 退出 1，报 Preview manifest or product evidence mismatch。真实 inputs.json 含两项的 Input/Index.json 索引行，产品行有三项。新增 EditorAssetFlow.InputIndexEvidence，按 windows-tests 图构建 PanguEditorStageTests 后 CTest 首次遇无关 StageOriginInput 发现超时，保持时限重试，EditorAssetFlow 两例 1/2（15.95 秒），真实 Stage.Accept 拒绝索引。仅按成员名、用途和摘要识别两项索引，普通产品保留完整校验。补构建 PanguProjectHost、PanguSceneEditorFrontendTests 和 PanguEditorStageTests 后筛选 `EditorAssetFlow[.]|EditorStage[.]|PlaySnapshot[.]|PreviewQueue[.]`，20/20（12.28 秒）。离线校验使用作者会话规范化场景键。预备复用本次独立图重新锁定干净提交诊断，不计入正式全流程。macOS 观察器在 `36eac1df` 用 macos-full 的 PanguEditorAcceptanceObserver 目标构建通过，按 macOS 编译数据库及 Objective-C++ 例外做 clang-tidy，无自有诊断。
- `09adda56` 在相同升级副本更新 Engine.commit 后，按正式消费图重建 Editor，`--play-scene /Game/Scenes/origin.scene` 返回 0。启动专属观察器，八个子进程正常退出并取得 23 张截图。离线检查首次错误要求 Editor 打印仅 PG_PROJECT_GRAPHICS_HOST 定义的 EngineHost closed。改为共同核对退出码和关闭失败信号，Editor 还须有 drain 成功，Game 另核对关闭行，重验这轮日志及实图通过。加强实包 Catalog 和依赖、搬移后产品字节、双设备上传序列、Fence、重启网格和跨会话截图去重检查。证据自测仍为七项反例通过。实测复用本轮专属图，正式升级入口待干净提交重跑。

#### 任务 13　Windows 正式副本验收

- `3dfe2d83` 连续三项均从干净工作区运行，Engine.commit 锁定本提交，local override=OFF。首项 `cmake -DoriginSource=upgrade -P Tests/SceneGraph/EditorAssetFlow.cmake` 从冻结输入升级全新副本，构建 Modular Editor 和 Monolithic Game，实际 --play-scene 成功。八进程、23 张截图及两次 --check 均通过。观察目录为 Build/Windows/Tests/SceneGraph.EditorAssetFlow/Run/Observe。
- PID 90204 过滤、错拖、覆盖、撤销、重做及保存，场景 SHA-256 前缀 44a86b90 → feac1189，只在保存时变化。Prefab 保持 766e79b4。未保存时构建的独立 Game 在脱离源目录后仍显示蓝绿。保存后重开，预览、PIE 和独立 Game 的门均为 #bb37db。纹理 d1c1b28bd59342e1b6a0b4eac5f4ff0a 成对移动前后身份和外观不变，改像素仅重转该纹理，两视图均为 #20ccea。
- 干净资产树的 PID 94924，在帧 182、325、473、505、536、665、809、920、1013 分别核对初始、brick 移动、第二场景拒收、不完整源、重开、修复、重包、回退和 Mesh 待重启。两次设备的 Fence 完成数为 530、508。tile 修订依次为 1、1、1、1、1、2、2、3、3，修复后两视图 #de44aa，回退恢复 #1e5bde 与 #36d28f。重启后两放置继续共享网格。分别在新建 PIE 上用 E、FaceSouth 合成输入重放十二步，均符合 Game 固定轨迹。关窗时排空在途构建，下一进程重开后双视图读到新色。实体键盘和手柄未操作。
- 第二项 `cmake -P Tests/SceneGraph/InteractiveEditor.cmake` 记录 81 条 PASS，原项目副本的交互路由、缺失资源显式重建、PIE、独立 Game 与正常退出均通过。第三项 `cmake -DverifyGraphics=ON -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake` 通过。Modular 和 Monolithic 各自 Development、Deploy 的门场景分别实际呈现 148、236、325、120 帧。四份包均验证两条十二步轨迹及修订 1、1、2、2、2、2、3，正常退出。正式 OriginGame 未变。其余平台单列，13.7 待平台矩阵汇总。

#### 任务 13　第一轮评审修复

- 复核 `eb7b6fa7` 的第一轮实窗证据，旧 Game 样本的帧号由 201 改为 1 仍会通过；作者会话最后一次发布的场景源摘要仍是保存前版本；恢复组共用了物理项目根。前一轮 Windows 统计保留历史结果，三项均以修复后重验为准。修订后 Editor 每张采样画面编码真实呈现帧并匹配该帧的完整回执。Game 实际呈现白帧，接到白帧图摘要后只呈现一次场景，持有到观察器交回场景图摘要，同时核对 Forge Fence。作者进程等待新批次 inputs.json 的保存源摘要、产品接纳和 GPU 就绪再进 PIE，另保留关闭重开。恢复组使用相同资产身份、随机物理工程根、新的消费图和专用 HOME，按工作区定位 DDC 与分析库。
- Ubuntu 在 `eb7b6fa7` 已完成 Editor 和 Game 构建，首次 --play-scene 报 Preview receipt identity mismatch，桌面恢复锁定后仅作无窗口诊断。相同输入冷建的 preview-assets 正常退出，stdout 为 1,968 字节合法 JSON，stderr 为 2,656 字节 Forge 日志，热建 stderr 为零。分离两路输出并限长排空。linux-full 定向构建 PanguSceneEditorFrontendTests，`ctest --preset linux-full --parallel 3 --no-tests=error --output-on-failure -R 'PreviewQueue[.]ColdMeshReceipt'` 首次 0/1（1.08 秒），重现相同错误。修复后两端构建 PanguSceneEditorFrontendTests、PanguEditorStageTests、PanguProjectHost，筛选 `PreviewQueue[.]|EditorAssetFlow[.]|EditorStage[.]|PlaySnapshot[.]|DoorParity[.]`，Ubuntu 24/24（2.89 秒），Windows 首次遇无关 PanguAssetHostTests 发现超时，同命令重试 21/21（36.21 秒）。`EditorAssetEvidence.py --self-test` 十二个反例通过，clang-format 和编译数据库 clang-tidy 已运行，正式 upgrade 待新干净提交实测。
- 父任务的 macOS `eb7b6fa7` 预检结果为 EditorAssetFlow 和 InteractiveEditor 均退出 77，缺图形会话、辅助功能、录屏、Metal 设备及 metal/metallib。OriginAssets.RefreshAndReopen 首次取色器缺 CoreGraphics，指定 SDKROOT 后两模式构建完成，首包激活 retained-scene 后因 No renderer device available（domain=70672e72656e64，code=261）退出 1，未进入呈现。
- 修复提交 `8eb6afd7`。Windows 干净树按 `cmake -DoriginSource=upgrade -P Tests/SceneGraph/EditorAssetFlow.cmake` 重建，两次 --check 均通过。八会话，25 张场景图、2 张 Game 白帧图。作者 PID 88508 从 375 帧批次 9e2540b8 更新至 484 帧批次 cde6030d，在同进程 516 帧取得预览和 PIE 紫色画面，重开后 25、44 帧再验。两次独立 Game 均实际呈现 120 个预热场景帧，完成白帧确认后仅再呈现一次正式场景，第 121 帧保留至截图交回，分别为蓝绿与紫色；各有 122 次 Fence。恢复组独立工程 Recovery-b253f63080d4 的两代设备 Fence 为 1,176、650。核对冷建产品、双 World 修订与两条轨迹均通过。对本轮实图仅在内存修改 Game 帧号为 1、将 516 帧标为同请求 515、回填保存前批次以及复用作者 HOME，四项均按对应原因拒绝。
- Ubuntu 使用同一提交重新锁定专项副本和构建 Editor，暂禁副本 DDC，`--play-scene /Game/Scenes/origin.scene` 冷启动返回 0，随后按原字节恢复副本策略，保持桌面锁定。仅为无窗口复验，Ubuntu 实窗单列。

#### 任务 13　第二轮重跑隔离

- Ubuntu `9df3b824` 的真实重跑中，旧 Graph/Game/Deploy/Stage/.pangu-support 属于项目 85dcafff…，新副本为 0f1f44d1…，部署保护正确拒绝。保留旧图及原标记不动，Game 消费图和随图生成的部署目标改在受管 Run/Game，继续复用两个 Engine Producer。临时 CMake 验证按正式 _pangu_begin_test_run 先放入中断标记再重进，修复前命中 Graph/Game，修复后 Run/Game 无上轮标记且旧图字节不变。
- Linux 原生 PPM 保留二进制换行的回读用例通过，私有键盘用例先因未启用 input_tools 失败。沿用原生观察器的私有键盘和 1 倍嵌套输出，按受测窗口 PID 及容器号确认客户区，Editor 1120×720，Game 640×480。Ubuntu `ctest --preset linux-full --no-tests=error --output-on-failure -R '^SceneGraph[.]InteractiveEditorProcessOwnership$'` 通过 1/1（0.97 秒），内层 WaylandObserverTests.py 24/24，资产证据自测十二项通过。Windows 指定计划临时目录后新增两例通过，完整 Wayland 组依赖 Linux 的 os.memfd_create。父任务补记 macOS 9df3b824 补建 Renderer 等目标后定向 28/28。保留 Ubuntu 原现场供父任务正式复跑。

#### 任务 13　Ubuntu 实窗验收与恢复宿主接线

- 父任务在干净提交 `863fc7bf` 以 CMake 4.4.2、Clang 23.1.0、GTX 1050 Ti（580.196.07）、seat0 的 GNOME Wayland 会话内嵌套 Sway 1.10.1 执行三项正式脚本。均使用 `-DPANGU_TEST_BUILD_JOBS=3`，结束后恢复原锁屏。升级副本取得 8 会话、25 张场景图和 2 张白帧图，设备 Fence 93、105，修订 1、1、1、1、1、2、2、3、3。E 和 FaceSouth 各回放 12 步。原项目 InteractiveEditor 通过失焦与 Escape、保存后的开关位置及停靠验收。OriginAssetTests 的 verifyGraphics=ON 四份移动部署包均通过。实体手柄未验，macOS 既有限制保留，阶段 16 退役门槛不豁免。
- 单独的 WaylandRecovery 在该提交首次构建 PanguEditorRecoveryTests 时失败。该目标排除在默认构建外，ProjectLaunch.cpp 第 1146、1158 行找不到 StageQueries。恢复宿主沿用正式桌面 Editor 的 _pangu_attach_stage_startup、EditorStage.cpp 和 GameInputAssets.cpp，只替换帧循环。Ubuntu 执行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguEditorRecoveryTests --parallel 3` 成功，编译数据库中两个桌面 Editor 入口的 12 个 ProjectHost 翻译单元和 8 个 PG_PROJECT 定义相同，ldd -r 未发现丢失的库或符号。
- 同预设再构建 PanguProjectHost、PanguEditorStageTests、PanguSceneEditorFrontendTests，`ctest --preset linux-full --parallel 3 --no-tests=error --output-on-failure -R 'PreviewQueue[.]|EditorAssetFlow[.]|EditorStage[.]|PlaySnapshot[.]|DoorParity[.]|EditorHost[.]|EditorRouting[.]|^SceneGraph[.]InteractiveEditorProcessOwnership$'` 通过 40/40（3.08 秒）。本轮仅无窗口构建与回归，50 轮实窗恢复另行验收。

#### 任务 13.7　分平台收尾

- Windows、Ubuntu 的升级副本、原项目和独立 Game 结果见上文。Ubuntu 在干净提交 `a142dbb7` 以 `dbus-run-session -- cmake -DPANGU_TEST_BUILD_JOBS=3 -P Tests/SceneGraph/WaylandRecovery.cmake` 复验恢复宿主，50 轮通过。设备创建与销毁 52 对、WaylandSurfaceKHR 241 对、SwapchainKHR 63 对，vkQueuePresentKHR 返回 287 次 SUCCESS 和 3 次 SUBOPTIMAL，重挂后输入恢复。退出时有总线提示，命令返回 0，已恢复 `LockedHint=yes`。
- macOS 保留上文的实测失败和预检限制，未通过图形验收。13.7 的勾选仅表示分平台结果已归档，正式迁移后的退役门槛不变。

#### 任务 14　正式构建入口选择资产策略

- 基线 `a142dbb7`。运行 `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 6` 和 `ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R '^BuildTools[.]PanguBuildTool[.]AssetStage$'`，外层 0/1，内层 68/69。唯一失败项 `ProjectAssetMode.Selection` 通过真实 projects 子命令重现清单同级存在策略却缺少 assetPolicy，单独执行同一新二进制也得到相同断言。
- C++ 共用清单解析路径，优先接受显式请求，自动选择仅在本轮消费图中使用。校验平台、项目身份与挂载、迁移标记和混合登记，发布时重新检查策略绑定。Editor 只读作者策略，Game 沿用现有部署图。Ninja 分派器仍由 RunProjectBuild 在查询依赖前先刷新 build.ninja，保留 help 的只读契约。配置依赖覆盖新增和移除，脚本在同一构建目录直接执行构建测试切换。
- Android 在 Gradle 变体配置前引导宿主工具并调用 projects，按项目、策略、请求来源、链接模式、目标与变体隔离输入，原生图仅缓存显式请求并复核 Gradle 选择。三端脚本对照实际 Catalog 产品并保留原有链接和部署检查。迁移保留显式窗口，原始默认与迁移样本分开断言。未改正式 OriginGame。
- 定向 `cmake --build Build/Windows/Tests/PanguBuildTool --target PanguAssetStageTests --parallel 2` 后运行 `ctest --test-dir Build/Windows/Tests/PanguBuildTool --parallel 2 --no-tests=error --output-on-failure -R 'ProjectAssetMode[.]|AssetMigration[.]ExplicitWindow'`，首次 1/2，重复执行已有同名夹具。改用每轮独立目录后 2/2。
- 绿灯复用上述 Windows 配置与同一 Stage 筛选，构建并发降为 2，外层 1/1（83.30 秒），内层 70/70，含 `ProjectAssetMode.Selection` 和 `AssetMigration.ExplicitWindow`。Android 配置期 `project_cache.py --describe` 对无版本锁夹具返回正确绝对路径与缓存键。`clang-format --dry-run --Werror` 通过，`clang-tidy -p Build/Windows/Tests/PanguBuildTool` 检查 7 个翻译单元，修正新行诊断后剩余 4 条 MSVC STL 与 12 条既有测试代码警告。14.5 的干净提交集成矩阵待实测。

#### 任务 14　首轮干净提交与评审修复

- `3d72a984` 关闭本地版本覆盖执行 `cmake -DPANGU_TEST_BUILD_JOBS=<并发数> -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake`。Windows 和 Ubuntu 并发 3，macOS 并发 2。Windows 实际部署搬移后八次启动退出 0，Modular 与 Monolithic 均核对自动与显式产品一致、失败保留、无策略空壳、Editor 无 DeployGame。Ubuntu 03:08–03:39 在原会话通过并已复锁。macOS 03:09–04:59 两模式各四次项目启动和输入回放通过，没有 Metal 呈现。
- 同一提交的 Windows `cmake -DPANGU_TEST_BUILD_JOBS=2 -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake` 通过。ARM64 两模式共五份 APK 校验成功，含自动与显式产品一致、跨域、增量和空资产重试。六个故障负例保留最后可用包。独立 `AndroidPackageTests.cmake` 通过，包含两种 Swappy 与相邻项目。未安装真机。`cmake -Dcase=Manifest -DPANGU_TEST_BUILD_JOBS=2 -P Tests/BuildSystem/ProjectContracts/Run.cmake` 通过。
- 首轮评审指出，空壳项目新增无伴随文件的 PNG 或 glTF 仍能按旧工程构建。执行 `cmake --build Build/Windows/Tests/PanguBuildTool --target PanguAssetStageTests --parallel 4` 和 `ctest --test-dir Build/Windows/Tests/PanguBuildTool --parallel 2 --no-tests=error --output-on-failure -R 'ProjectAssetMode[.]Selection$'`，首次 0/1，lone.png、lone.gltf 和混合大小写文件均得到错误的返回码 0。项目发现与 AssetScan 共用文件角色分类，旧登记字段先验证，只有非空有效登记才保留外部源过渡。消费图监测大小写混合的外部源、原生文档和伴随文件。补充同一空壳构建图直接新增和移除外部源的回归。`RunProjectBuild.cmake` 已在分派前刷新图，保留 `ProjectBuildLauncher.cpp` 的只读 help 行为。
- 同一命令复验 `ProjectAssetMode.Selection` 1/1（0.77 秒）。实际 `projects --engine-root .` 读到 OriginGame 两个网格与两份纹理登记，X1Game、X2Game 均无登记，三者均无策略。`clang-format --dry-run --Werror` 通过，`clang-tidy -p Build/Windows/Tests/PanguBuildTool` 检查三个翻译单元，只有未改动的 BuiltinCookFixture.h:99 一条末尾逗号警告。修复后的 Stage 组、Manifest、Desktop 及 iOS 脚本留待干净提交复验。

#### 任务 14.5　干净提交验收矩阵

- `3d72a984` 关闭本地覆盖，Desktop/AssetStageTests.cmake 在 Windows、Ubuntu（并发 3）、macOS（并发 2）通过。两种链接模式分别完成四次断开源码后的启动及输入验证。Ubuntu 验收后复锁，macOS 无 Metal 呈现。Windows 宿主另通过 Android/AssetStageTests.cmake（五轮 APK 与六组失败保护）、AndroidPackageTests.cmake（两种 Swappy 与相邻项目）和 Manifest 专项。
- `0d78c84a` 修复空壳图外部源探测，Windows 运行 `cmake --preset windows-tests`、`cmake --build --preset windows-full --parallel 3` 和 `ctest --preset windows-full --parallel 3 --no-tests=error --output-on-failure -R '^BuildTools[.]PanguBuildTool[.](AssetStage|AssetTools)$'`，外层 2/2，内层 70/70 和 42/42。Manifest 在 Windows 复验通过。Windows、Ubuntu 的 `cmake -DPANGU_TEST_BUILD_JOBS=3 -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake` 通过，含同图新增和移除混合大小写 PNG 与 glTF，Ubuntu 已复锁。Mac 运行 `cmake -DPANGU_TEST_BUILD_JOBS=2 -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake`，Clang 23.1.2，arm64 Release 两模式 verified，旧包与错回执负例通过。未做 Android 或 iOS 真机验收。

#### 任务 15　正式夹具与输入对照

- 基线 `0d78c84a`。Windows 运行 `cmake --preset windows-tests` 与 `cmake --build --preset windows-full --parallel 3`，使用 `ctest --preset windows-full --parallel 2 --no-tests=error --output-on-failure -R`。红灯筛选 `^BuildTools[.]PanguBuildTool[.]AssetStage$` 首轮 Renderer 发现超时。重试外层 0/1，内层 70/71，唯一失败 `ProjectAssetMode.FormalFixtures`，四份旧登记均被检出，stageCount 为 0、registrationCount 为 4。
- 正式项目清单及生成器改用 Stage 策略和 v2 作者文档，保留四个场景产品引用、输入身份及初始顺序，核查本轮回执、目录、块摘要和独立搬移。原 v1 场景 CLI、旧 Play 编辑对照、输入索引及扁平目录清退与用户文件保护独立使用 LegacyDocking 和 LegacyDeployment。历史图与 Stage 分开，未变更正式 OriginGame。首次单独重试发现夹具目录已存在，改用独立子目录。Stage 每次只报告首个阻断错误，使用同一节点替换，第二轮隔离覆盖以触发必需引用错误，再按工作区两条诊断逐字段核对。
- 配置补充 `-DPANGU_TEST_BUILD_JOBS=3`。绿灯筛选 `^BuildTools[.]PanguBuildTool[.]AssetStage$|InputParity[.]|PanguSceneEditorCoreTests[.]` 初次 79/80，已有 DesktopPublish.ReplacedVersionDirectory 等待子进程超时。停止并发静态检查后同筛选重跑 80/80（98.01 秒），内层 71/71，含新增夹具 0.85 秒、原超时项 8.84 秒。额外 `StageStartup[.]|MobileInput[.]|InputCodec[.]|^Input[.]Cook$|^SceneCook[.]WorkspaceParity$` 两轮各 42/42。无窗口对照改为直接实例化由部署封套恢复的 Recipe 后，再构建并运行 SceneCook.WorkspaceParity 和 Input.Cook，2/2。
- `clang-format --dry-run --Werror` 通过。Windows 用 Engine 和 PanguBuildTool 编译数据库执行 `clang-tidy -p`，两个项目夹具翻译单元沿用其 Windows 旧构建图并重定向到本轮源文件。修正新增诊断，保留 MSVC、Flecs 与未改动行的既有警告。macOS LLVM 23 基于正式 Engine 编译数据库检查 ObserveMacWindow.mm，通过，按仓库规则仅对 Objective-C++ 关闭指定成员检查。15.5 的干净树四项集成留待提交后运行。

#### 任务 15　首轮干净树验证与修复

- `74da51f3` 在 Windows 使用 `cmake --build --preset windows-full --parallel 3` 和 `ctest --preset windows-full --parallel 2 --no-tests=error --output-on-failure -R '^(SceneCook[.]WorkspaceParity|SceneGraph[.]ProjectScene|Input[.]IndependentProject|Window[.]IndependentProject)$'`，关闭本地覆盖。四项均列出，Input.IndependentProject（679.82 秒）与 SceneCook.WorkspaceParity（7.45 秒）通过，其余两项失败。
- Window.IndependentProject 在缺索引负例结束后通过文本写回复原，Windows 把 LF 转为 CRLF，文件从 476 增至 497 字节，后续缺映射控制先碰到索引长度错误。改成文件改名和复原，临时部署副本逐项核对七种拒绝结果，缺索引、缺必需映射及未激活产品损坏均为 code=4，索引内错误摘要为 code=1，版本、初始值及路径各自命中对应解析诊断。
- SceneGraph.ProjectScene 完成两个 World 的四次 Busy 等待后，持续 Busy 子进程首轮超过 5 秒。单独运行同一 Editor 命令分别耗时 11.36、2.09、2.67 秒，均正确报告 code=15 并由宿主完成两次退休。维持原 5 秒上限。后续临时验证确认启动循环两条边一致，真实 Game 写出快照，但旧单帧同步收到 Renderer Scene/kBusy（2049）。改用生产 DocumentSceneFrame 等待 GPU 资源，仍要求呈现成功。真实快照与无窗口、预览、试玩对照 1/1，手写场景与坏块、缺块负例命中。`clang-format --dry-run --Werror` 和基于实际夹具命令的 `clang-tidy -p` 通过，只剩先前的四条未改动行警告。四项原筛选及 Input.Deployment 待干净提交复测。

#### 任务 15　干净树复测与第一轮评审修复

- `eb567ef6` 关闭本地覆盖、嵌套构建并发 3。在 Windows 执行 `cmake --build --preset windows-full --parallel 3` 和 `ctest --preset windows-full --parallel 2 --no-tests=error --output-on-failure -V -R '^(SceneCook[.]WorkspaceParity|SceneGraph[.]ProjectScene|Input[.]IndependentProject|Window[.]IndependentProject)$'`，4/4 通过（2560.54 秒）。Window 两种链接模式都通过了搬移、默认与配置窗口、输入故障和恢复，四份后台实窗日志中 capture 与 relative 均按原有失焦断言被拒绝。Docking 保留 5 秒持续 Busy 上限并正确交给宿主收尾，双边启动循环诊断相同，Game 实际呈现，World 和 Editor 快照一致。另用同一测试参数筛选 `^Input[.]Deployment$`，1/1 通过（868.80 秒），包括六轮 Stage 和独立旧图的用户文件保护。
- DockingProject.h 仅在 World 安装项目组件、绑定跨实例引用并注入重复和未知组故障，读取的是解码后的 SceneRecipe，不依赖旧登记。ProjectBehavior/cmake/PanguProject/Project.cmake 负责插件、模块、诊断和移动宿主的依赖与部署接线，不声明这四个夹具的资产。Input.Deployment 只借用 ProjectBehavior 的 Source 与项目模板，无内容图保留，两处无需改动。
- 首轮评审指出增量测试只比字节、映射来源与 ID 没有逐项关联、入口可与 Catalog 和块一同被替换。新增测试在 `eb567ef6` 上用 `ctest --preset windows-full --parallel 2 --no-tests=error --output-on-failure -R '^Input[.]Cook$'` 得到 0/1。相同批次的入口、Catalog、块一起被替换及虚拟键互换均错误退出 0，原回执缺少 `inputEncodings`。
- 仅当 `PANGU_TEST_STAGE_COOK_REPORT=1` 时，stage-assets 从本轮 CookReport.TaskKeys 和实际进入编码回调的 Encoded 集合返回输入任务，标准回执不变。增量观察先构建 DeployGame，再在同一缓存构建 Development 与 WindowContract，核对两份新回执、产品目录和实际块字节。保留 Linux 既有三个摘要断言，两种链接模式都检查 Gameplay 命中和 Inactive 重做。核对各输入产品的 ID、Kind、虚拟键及成员，按回执单独检查发布 revision，其余入口字段及 Catalog 摘要与本轮 deployment.json 对照。反例还覆盖项目、目标和独立 Catalog 摘要错误。
- Windows `cmake --preset windows-tests -DPANGU_TEST_BUILD_JOBS=3`、`cmake --build --preset windows-full --parallel 3`，以相同 CTest 并发运行 Input.Cook、SceneCook.WorkspaceParity，2/2，通过无改动时两份映射都命中与编辑后仅第二份重做的对照。AssetStage、InputParity、PanguSceneEditorCoreTests、StageStartup、MobileInput 和 InputCodec 合计 120/120，AssetStage 内层 71/71。修正 Windows 读取观测开关的头文件诊断后，`clang-format --dry-run --Werror` 和 `clang-tidy -p Build/Windows/Tests/PanguBuildTool` 检查 StageCommand.cpp 通过，未报告自有代码警告。 重建后合并筛选复验 122/122（106.34 秒），内层 71/71。Windows 版本锁专项和 Ubuntu 复验待干净提交后执行。

#### 任务 15　第一轮修复验收与输入部署拆分

- `4288cc77` 关闭本地覆盖。在 Windows 运行 `cmake --build --preset windows-full --parallel 3` 与 `ctest --preset windows-full --parallel 2 --no-tests=error --output-on-failure -V -R '^(SceneCook[.]WorkspaceParity|SceneGraph[.]ProjectScene|Input[.]Deployment|Window[.]IndependentProject)$'`，4/4 通过（2563.81 秒）。两种链接模式的 Deploy 均记录 Gameplay 命中和 Inactive 重做，随后 Development 使用同一缓存，产品目录和实际块字节一致。另以并发 1 运行 `^Window[.]GameAcceptance$`，1/1（1012.20 秒）。两种链接模式均完成默认、配置、覆盖宽度、重复启动以及画面取色，捕获按失焦拒绝分支通过，未观察到成功捕获。
- Ubuntu 同一提交首轮 3/5，`Input.IndependentProject`、`SceneCook.WorkspaceParity`、`SceneGraph.ProjectScene` 通过。`Window.IndependentProject` 在 Monolithic 默认窗口的捕获失败后缺少关闭记录。`Input.Deployment` 已完成六轮 Stage，刚完成 LegacyBuild 配置时在 1800.18 秒超时。将原脚本末尾串接的 v1 图拆为独立的 `Input.LegacyDeployment`，完整保留旧断言。两个 Full 用例各用自己的工作目录和 Producer，标签与并发预算不变，各自时限仍为 1800 秒，macOS 仍为 2700 秒。保留原生窗口捕获逻辑，Ubuntu 相关失败另行复验。拆分后的两平台运行留待干净提交。
- Windows 在工作树运行 `cmake --preset windows-tests -DPANGU_TEST_BUILD_JOBS=3`、`cmake --build --preset windows-full --parallel 3`，用 `ctest --preset windows-full --show-only=json-v1 -R '^Input[.](Deployment|LegacyDeployment)$'` 确认两项同为 run.full、requires.nested-build 和 requires.subprocess，各自 PROCESSORS=3、TIMEOUT=1800，工作目录分别对应测试名。未加入 fast 或 precommit。

#### 任务 15　输入部署复验与 Linux 窗口验收拆分

- `040c1074` 按上述 Full 构建后筛选 `^Input[.](Deployment|LegacyDeployment)$`，Windows 两项分别 586.68 秒、439.34 秒，Ubuntu 分别 946.94 秒、1303.31 秒。各平台均 2/2 通过，两个用例分别完成全部 Stage 和旧部署检查。
- Ubuntu 首轮 `4288cc77` 的 Monolithic 默认包在呈现后出现捕获异常，缺少关闭记录。原时限重跑 `040c1074` 的 Window.IndependentProject，Modular 与 Monolithic 各两个包都打印 Verified，两种链接模式均核对仅未激活输入和索引有变化，错误宽度、坏块与缺块均拒收。上次指针异常未复现，但 Editor 刚配置完即触发 2400.05 秒超时。
- Linux 新增 Full 用例 `Window.HeadlessProject`，独立运行头、链接、导入和短暂加载反例，Game、Editor 无窗口消费者与搬移，Cook、Input、ECS 依赖和 Editor Overlay Shader 检查。原 `Window.IndependentProject` 保留双模式真实窗口、独立搬移和增量验收，两种模式各自创建 Producer。两项均 RUN_SERIAL，各自 2400 秒、独立工作目录，实窗保留 window 和 gpu 标签。未改变 Windows、macOS 用例集合或指针行为。
- 在 Ubuntu 共享源码根执行 `cmake --preset linux-tests -DPANGU_TEST_BUILD_JOBS=3 -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF`、`cmake --build --preset linux-full --parallel 3` 通过。`ctest --preset linux-full --show-only=json-v1 -R '^Window[.](IndependentProject|HeadlessProject)$'` 确认两项均为 run.full、boundary.system、requires.subprocess、requires.nested-build，PROCESSORS=3，分别使用同名目录。运行结果待干净提交后按实窗、无窗口顺序复验。

#### 任务 15　Ubuntu 原时限复验

- 拆分提交 `cb7c9f75` 的 Ubuntu 正式图先跑原生桌面 `Window.IndependentProject`，1/1 通过（1452.56 秒）。无显示变量再跑 `Window.HeadlessProject`，1/1 通过（1135.21 秒）。两项均在原 2400 秒时限内完成，桌面已恢复锁屏。两个默认窗口捕获失败，两个配置窗口捕获与四个相对模式成功，未改动指针逻辑，不将通过解读成已修复此前的捕获异常。

#### 任务 16　正式切换 OriginGame

- 从干净的 `cb7c9f754b2caf98f5ad5165946223559c1f0b43` 开始，tree `e88718b6d4aba883d02c4638baa798fac4da9e5a`。正式子树 `a7ec7175e6ac6cb018d2f0b798a23fb6730e0a48` 与 `eaa44e5a` 相同。锁定 26 份工作区 SHA-256，确认无项目写入会话。Windows 常规 Modular Game 的 `OriginGameDeployGame -Jobs 3` 首轮嵌套工具未继承并行上限，LLVM 分配内存失败。设置 `CMAKE_BUILD_PARALLEL_LEVEL=3` 后重建成功。保留匹配旧部署 `Build/Windows/Tests/OriginFallback-cb7c9f75`，50 个文件逐项复核。整体回退使用上述提交和该版完整部署。
- `cmake --preset windows-tests -DPANGU_TEST_BUILD_JOBS=3 -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF`、`cmake --build --preset windows-full --parallel 3`，随后 `ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -V -R '^BuildTools[.]PanguBuildTool[.]AssetStage$'`。红灯 71/72，只有 `FormalOrigin.IdentityAndClosure` 报 `/Project.toml Stage 不允许逐项登记`。
- `cmake -P Tests/BuildSystem/ProjectIntegration/ExportOriginUpgrade.cmake` 从正式项目的跟踪文件生成 `Build/Windows/Tests/OriginUpgrade/Copy`，仅对该副本 inspect、export、apply。确认四处调用、三条资源字段、右面板根和原始映射顺序。方案 SHA-256 `0aef1aa2adc055c366a6845bd41c86b48c9c3c4892b86addd91e9d85af95fdf6`，ProjectId `adc9a8327b88da2f49bb1f599b939e06`。独立 Shipping 请求绑定 640×480 的 OriginGame 窗口，批次 `76d7b7f41ff724e5beb69f8b885261c9`。保留原策略后只调整窗口为 Pangu Application、720×480，再次 Cook 并 verify-stage。首次导出检查拒绝额外的事务标记，改成显式核对标记中的输入指纹、ID 及 17 项事务结果，再用同一方案复验，无二次 apply。正式对照批次 `26601b60cfba74688ac397ab282661f9` 的 Catalog 与 640 对照均为 `40fe3e8ef98c63712f0fae85398293efaeeb6b7a2cd8ab40e6184c193fa65cc0`。
- `changes.json` SHA-256 `bc7e085952e5a0d5d2b73ef4c5b1fa8e8f4ead407d8c945d763a012edef731fe`，10 增、3 删、3 改。独立评审后逐项复核旧摘要、新增目标空闲、常规文件和父路径，独占重命名并保留旧字节，最后切换 Project.toml。没有导入 Build、备份、事务标记、回执、版本锁或日志。正式项目 33 项摘要均符合预期，包括未变化的 PNG、glTF、缓冲、Schema 和其他 14 份支持文件。隔离数据库的冷写、热读与清缓存重建均得到 8 个项目域主产品以及相同 ID 和依赖，正式回归单跑 1/1。生产 `projects` 自动选用正式 AssetStage.json，不输出旧登记。
- 桌面、Android、iOS 的正式对照只复制当前项目。独立 Stage Bundle 保留错误布局与过期回执反例，iOS 旧包另用 OriginV1，升级入口仍明确从历史输入开始。Editor 和 Game 启动用虚拟键，输入与门轨迹使用 v2 作者源及经回执核对的 Stage 块。保留旧转换专项和移动旧设置解码。分离预览更新与独立包的纹理缺失检查。控制 Windows 实窗时只跟踪所属 Job，预览子进程逐个核对工具绝对路径和历史进程总数，独立 Game 保留原有子进程限制。
- 组合验证首次构建的共用 StageRecipe.h 缺少 SceneBuiltinSchema.h，补齐直接依赖后按上文正式构建和 CTest 命令筛选 `$stage|$cook|AuthorScene[.]|PlaySnapshot[.]|EditorPosition[.]|AssetOrigin[.]|MobileInput[.]|^SceneCook[.]WorkspaceParity$`。外层 39/40（703.83 秒），计划要求的项目全部通过，内层 BuiltinCook 22/22、AssetStage 72/72、Forge Cook 23/23。唯一失败的附加 EditorPosition.UndoSaveReopen 在 v2 保存前检测到源目录移走且重开前索引未刷新。改为明确断言 kVersionChanged，并在保存后重开前 RefreshAuthor。相同构建和串行筛选去掉未改的两组 Cook、加入 `^SceneGraph[.]InteractiveEditorProcessOwnership$`，复验 39/39（97.77 秒），含全部 72 项 AssetStage，无跳过。额外用 Windows 正式 v2 项目运行 OriginDoorStage，三个对照块均由本轮回执提取。
- clang-format 和实际目标编译数据库 clang-tidy 覆盖 Windows 上的 FormalOrigin、Editing、OriginInput、两个共用解码头消费者和业务模块。DoorTrajectory 过渡版按原消费图切换源路径检查，项目测试接线另行提交后再按正式图实测。修正新增直接头和可选值诊断，未改的 BuiltinCookFixture.h、SceneDocumentSession.h 仍有尾逗号与冗余初始化提示。PowerShell 语法与 Job 负例通过。Windows 运行 WaylandObserverTests.py 23/24，os.memfd_create 依赖 Linux，随 Ubuntu 验收复核。DoorParity 与 Objective-C++ 对应平台待验。git diff --check 通过。实窗、双模式和移动门槛尚待 16.7，保留旧入口。

#### 任务 16　项目自有门轨迹与历史支持文件

- 正式迁移提交 `71ae0d16abe9cc9860a3b977c8f6746ce4377051`，tree `9869bb8efcd57b2e2feac12b2bd7e8da41edb29f`。该提交的正式项目严格限于审核过的 16 项。另行复核发现自有测试原先只在旧 RenderAssets 目标存在时生成，并读取旧设置。因而独立更新项目测试接线，保留 PanguDoorTests、PanguDoorTrajectoryTests 和八个原始用例。
- 正式 Game 测试按 OriginGameDeployGame 本轮 LatestReceipt 校验项目、启动项、窗口、Catalog 和块摘要后提取场景及输入。校验完整 Stage 封套与四个场景资源身份，再由 GameEntry 加载。作者侧通过 ReadAuthorProject、Register 与 LoadSources，对照包内 LoadCookedMappings 和逐步变换。
- OriginV1 从 12 份冻结、14 份复用改为 14 份冻结、12 份复用。新增冻结的 Tests/CMakeLists.txt、Tests/DoorInput.h 从 eaa44e5a 直接提取，CMake 与 C++ 复原入口均同步。重建清单 26 项逐一比对 Git 文件名和规范字节，集合完整且无重复。Windows 执行 `cmake --build --preset windows-full --parallel 3`，再按内层真实 CTest 图串行筛选 `AssetMigration[.]FrozenOrigin|FormalOrigin[.]IdentityAndClosure` 2/2 和 `OriginMigrationCook[.]RealDoor` 1/1（11.03 秒）。项目真实八项按版本锁规则在下个干净提交上执行。更新的 C++ 通过 clang-format，正式项目编译数据库静态检查将在构建后补记。

#### 任务 16　正式版本锁首轮与验收脚本修复

- 接线提交 `1d159160b51c8db9a122a6936f6fdbdd2ac23d10`，tree `d50826bdecc813415d948eeb638f2cdb6bcd10a8`。以下 Windows 检查均为 Stage 自动选择，关闭本地覆盖，串行运行，构建并行度 3。SceneGraph.OriginGameDoor 1/1（666.69 秒，CTest 共 668.94 秒），项目内原八项均有成功 XML。已用本次实际编译数据库运行 clang-tidy，改动文件无诊断；未改的 DoorTests.cpp 有既有 Flecs 直接头及尾逗号提示，工具图还有 MSVC 文件系统枚举及既有夹具尾逗号提示。
- `Scripts/build.ps1 build -Project .\Projects\OriginGame -Jobs 3` 默认 Editor 通过，附加 `-Kind Game -LinkMode Modular -Target OriginGameDeployGame` 及将模式替换为 Monolithic 均通过。三次常规构建分别 277.52、52.30、381.67 秒，CMakeCache 显式策略均为空。两份 Deploy/Stage 回执批次分别 `d3e76cdca59b1450c08040391921e7c8`、`34c8c08852e0942dca166b2e49c6a067`，检查 Manifest、Catalog、9 个成员大小与 SHA-256、相同 8 项主产品、两张 DDS、720×480 和唯一 Gameplay 映射。Desktop/AssetStageTests.cmake 通过（2035.62 秒）。
- `cmake -DoriginSource=project -DPANGU_TEST_BUILD_JOBS=3 -P Tests/SceneGraph/EditorAssetFlow.cmake` Windows 通过（1492.69 秒），两次校验均有 8 个会话、25 张图、2 个独立 Game 屏障，E/FaceSouth 各 12 步为受控重放。移动前后及热替换转换位依次 false、false、true。Ubuntu 观察到相同像素变化，但固定热替换 PNG 命中历史 DDC，最后一次转换位为 false，离线检查失败。只为本轮热替换写入唯一 PNG tEXt 块，保持原像素、恢复组和恰好一次转换断言。Windows 隔离实测相同输入重复两次键相同，两次新标记任务键均不同，四次 DDS 字节相同。
- Windows InteractiveEditor 首轮（917.42 秒）在空场景诊断文字处无法定位视口。隔离观察修正取样行、完整虚拟键 OCR、工具栏裁切和保存时短暂的 Windows 文件锁，Windows Job 轮询未能保留所有短命进程的映像。改为只接收受测 Job 的新进程通知，核验映像绝对路径及历史总数。非正式诊断版 Edit 通过时核对 130 个进程，含 42 次 PanguBuildTool、22 次网格校验、65 个系统控制台和 Editor。持续故障每次重试间隔约 2.6 秒，11 个已发布批次共用同一组纹理任务键。Dock、Missing 与 Reopen 分项均通过。前台指针捕获仍未验证。
- Windows Desktop/OriginAssetTests.cmake 非图形首轮（646.41 秒）双模式构建搬移后，测试错误地从已隐藏的 Control 读取错误布局反例。改成在隔离前单独留下反例入口，保留所有生产者隐藏与拒收判据。用现有产物在隔离目录重放两种模式的 Development、Deploy 四组错误包、空选择、unselected 及场景启动均通过。
- Windows Desktop/OriginAssetTests.cmake -DverifyGraphics=ON 首轮（739.40 秒）首次检查 retained-scene 时观察器仍要求旧标题 OriginGame。按正式窗口改为 Pangu Application，Mac 对应正式采样改用 720×480 客户区比例。其他 Mac 采样仍验证原 Pangu Application 标题。重放同批次包首次误用后续增量回执作为原部署版本，按各自搬移后入口修正临时脚本后，四组图形观察通过。该诊断不代替下一次干净提交的专项验证，暂不移除旧入口。

#### 任务 16　验收脚本修正后的 Windows 复验

- 提交 `450fa147de9e2a4aa83080027d0c9a70524df7b7`，tree `fb7587ac956d0665056245c74c7942526e01cde3`。三个控制分别为预览进程归属、热替换输入与旧布局入口，未改变生产逻辑。Windows 在干净树串行运行下列脚本，均用 `cmake -DPANGU_TEST_BUILD_JOBS=3 -P`，需要的开关在 -P 前传入。
- `Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake` 非图形 177.40 秒，`-DverifyGraphics=ON` 366.35 秒，均通过。双模式各 Development、Deploy 四组搬移，拒绝错误布局，检查未选、空、正式场景和 retained-scene，覆盖正式包更新、拒收、重开、重包、回滚、Fence 与排空。
- `-DoriginSource=project` 执行 `Tests/SceneGraph/EditorAssetFlow.cmake` 通过（784.11 秒）。双重核验 8 会话、25 张场景图和 2 个独立 Game 屏障，E、FaceSouth 分别 12 步为重放。热替换真实转换位为 true，只有这一张纹理重新转码，生成的 DDS 与先前同色样本 SHA-256 相同。
- `Tests/SceneGraph/InteractiveEditor.cmake` 用时 1234.12 秒，最终项目完整性断言失败。已通过 Edit、Dock、缺纹理、恢复重开、PIE 和独立 Game 的位姿与关闭核验。Job 分别验证 126、16、16、10 个所属进程。后台 PIE 按预期拒绝捕获，前台原生捕获获取和释放未验证。定位到纹理摘要变量 before 覆盖了原项目源列表。按基线 26 项、迁移清单和后续独立的三份测试接线复原 33 份源摘要，逐一比对均一致。用本轮真实纹理与源快照重现失败，改成独立 textureBefore、textureAfter 后通过，故意破坏预期快照的反例仍拒收。保留两项完整性断言，等待干净提交正式复验。

#### 任务 16　各平台实测与仍缺证据

- `1d159160` 的 Ubuntu 和 macOS 定向回归各 26/26，Ubuntu 的 WaylandObserverTests 24/24。两端 DoorParityTests.cpp 与 Mac ObserveMacEditor.mm 的 clang-tidy 均退出 0。常规 Editor、Modular Game、Monolithic Game 均构建通过。Ubuntu、Mac 的 Monolithic 首轮因旧构建根不兼容中止，核实归属与锁后各自将原 Release 保存在同级 `Release.backup-stage6-20261231-1311` 和 `Release.backup-stage6-20261231-1408`，重新构建成功。Windows、Ubuntu、Mac 的 Modular / Monolithic 包分别核对 45/32、37/24、27/14 个成员，均为同一组 8 个项目产品和两张 DDS。Mac 缺少 metal、metallib，未验证 Metal 呈现。
- `1d159160` 的 Ubuntu 原生 InteractiveEditor 通过门运动、焦点和停靠检查，桌面 AssetStage 通过。首次 EditorAssetFlow 热替换命中旧缓存，非图形 OriginAssetTests 首次在隐藏生产者后读错 Control 路径，均保留失败记录。Android AssetStageTests 通过。Android OriginAssetTests 的 Monolithic、Modular 两个 APK 分别 26、39 个成员，各含两张 KTX、两个网格、10 份 FSL；iOS OriginAssetTests 两模式分别 15、28 个成员，各含两张 KTX 和两个网格，无 Metal 字节码。两移动平台都拒绝重复成员、错误目标、损坏纹理和旧回执。此处为宿主链接与包检查，未验证移动设备运行。
- `450fa147` 的 Ubuntu 正式 EditorAssetFlow 再验通过，8 个会话、25 张图和两道独立 Game 帧屏障。恢复组 118 次呈现，Fence 分别 92、105，纹理修订 1/1/1/1/1/2/2/3/3，E、FaceSouth 各 12 步回放，未实测实体控制器。OriginAssetTests 普通、图形版各四包启动通过。WaylandRecovery 50 轮，设备 52、Surface 241、Swapchain 63 对，Present 309 次 SUCCESS、3 次 SUBOPTIMAL，均复锁。
- `450fa147` 的 Mac 非图形 OriginAssets.RelocatedGame 四包通过。实机图形版首包激活 retained-scene 后报 `No renderer device available`（domain 70672e72656e64，code=261），不计为图形通过。AppKit 预检 observer=77、Metal 工具不可用。SampleMacWindow.mm 编译与格式检查通过，clang-tidy 退出 0，保留三条既有提示。Mac 桌面 AssetStage 在本次补丁前已启动，使用独立 FixtureEngine 的 Git 锁，未消费本次改动的两个脚本和计划；该轮结果按启动时的版本另记。Android 在 16:18 未发现 ADB 设备。
- 同一提交在 macOS 执行 `Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake`，Monolithic、Modular 均输出 Stage verified，随后 Legacy 配置阶段报告 Configuration root owner conflict。原 AssetStage/Legacy 归属正式 Projects/OriginGame，冻结副本不能复用。新图固定在 AssetStage/OriginV1/Monolithic，以同级受管目录 Run/OriginGame 为源，每轮只重置 Run。旧图和任何归属校验均保留。Windows 隔离调用正式 CMake 归属和目录管理函数，先复现旧冲突，再对新图连续运行两次。注入旧策略、错误源文件和过期头后，复跑完整恢复原 26 项和本轮 Engine.commit，两个图的标记及哨兵文件均保留。错误归属、未受管非空目录仍拒绝。iOS 完整脚本将在修正提交后由 Mac 复验。
- 各轮结果按实际提交分列。Windows 项目快照和 iOS 冻结副本改动仅限测试脚本，均须在新提交复验。跨端退役门槛仍未满足，保留旧入口，16.7 暂不勾选。

#### 任务 16　最终复验与暂停点（2026-12-31）

`46806015`（tree `3e8c91214e4b65051d39520dbf3333b43ab74892`）修正两处验收脚本并补记前序结果。正式项目内容自 `1d159160` 后未再修改。实施与迁移清单已通过独立评审，以下记录按实际运行版本区分。

| 平台和版本 | 验收范围 | 实测结果 |
| --- | --- | --- |
| Windows x64，`46806015` | `cmake -DPANGU_TEST_BUILD_JOBS=3 -P Tests/SceneGraph/InteractiveEditor.cmake` | 1435.50 秒，退出 0。编辑、停靠、缺失和恢复重开四阶段分别核对 146、16、16、10 个 Job 成员。独立 Game 与 PIE 的开关位置、途中反向和最小化恢复通过。两份纹理 SHA-256 一致，33 份项目源文件摘要未变。后台失焦拒绝捕获，未验证前台捕获成功。 |
| macOS 14.8.9 x86_64，桌面专项启动于 `450fa147` | `cmake -DPANGU_TEST_BUILD_JOBS=2 -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake` | 独立夹具锁定其自身提交。Modular、Monolithic 各四次搬移后启动及输入回放通过，退出 0。未验证 Metal 呈现。 |
| iOS arm64 Release，Mac 宿主，`46806015` | `cmake -DPANGU_TEST_BUILD_JOBS=1 -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake` | 两种模式均通过 Stage 验证。OriginV1 独立构建图绑定到本轮冻结副本，旧 App 原生链接和错误回执拒收通过，退出 0。未安装或在设备运行。 |

**16.7 待验。** 18:49 复查，Mac 观察器预检仍返回 77，缺少当前用户的 AppKit 图形会话、辅助功能与屏幕录制权限、Metal 设备及 `metal`、`metallib`。需在具备条件的 Mac 上补验正式项目实窗、图形重开和 Apple Shader 字节码。Windows 的 `adb devices -l` 仍为空，Android 实机安装、触摸、后台恢复与呈现待验。固定步输入回放不计入实体手柄验收。

继续时先核对本分支与上述版本的差异，按平台矩阵补齐缺失证据。保留旧入口、升级样本和任务现场。尚未执行任务 17 的退役、任务 18 的全量验收与整分支评审，未合并分支。

#### 任务 16.7　Android 真机补验（2026-12-31）

Windows 宿主，Xiaomi 23127PN0CC（Android 16、arm64、Adreno 750）。复核 `1d159160` 两份已验 APK 的回执及摘要后，两种链接模式均在首帧前 SIGSEGV。Monolithic 符号化结果与 Modular 栈均显示 `IoDispatcher::BeginClose` 销毁读取订阅时进入 `ModuleCodePin::Release`。同一编译单元包含 `BlockRead.h` 与 `UpdateGroup.h` 直接复现 `pg::asset::detail::Subscription` 重定义。两者布局不同，违反单一定义规则。将更新订阅改名为 `UpdateSubscription` 后复查通过。

- 在 `a302ed7f` 工作区应用上述修复，复用正式 OriginGame 输入，重新构建 agdkDebug。集成脚本在 Monolithic 验包后因子进程无法加载 `Get-FileHash` 中断，分步执行验收。设备拒绝 ADB 注入触摸，使用 `Observe.ps1 -UseInstalledApk -ManualTouch` 核对已安装 base.apk 与回执的完整 SHA-256，并采集真实触摸。
- Windows Release 定向构建通过。顶层 CTest 在 `PanguSceneEditorFrontendTests` 发现用例时中断，改从 Asset 测试目录执行 `PanguAssetTests`、`PanguAssetLoaderTests`，79/79 通过。clang-format 通过，clang-tidy 退出 0，测试文件中有一条 BlockLease 直接包含提示。
- Monolithic 批次 `8a3238f2470a48f6895ca596cdbbe6dd`，26 个成员，真机运行 `eb46ee65cfbf4598b929e518` 通过。
- Modular 从同一夹具续跑 Gradle、verify-stage、Ninja 展开链接命令和 VerifyMobileOrigin.py。批次 `42e03f7eda0443ff986c6730449116f0`，39 个成员，真机运行 `07ddf40c28ff4b3db6d3a1b2` 通过。

两种模式均完成最终链接和验包，各含两张 KTX、两个网格、10 份 FSL 字节码，拒绝重复成员、错误目标、损坏纹理和旧回执。真机各通过五次 SurfaceFlinger 呈现采样，覆盖首帧、手动按下和抬起后呈现、后台恢复（窗口 1 → 2，渲染设备保持 1）、同窗口重开渲染设备（1 → 2）。资源提供者各释放一次，Activity 销毁、宿主关闭。Android 本项通过。16.7 仍保留 Mac 图形与 Apple Shader 等待验项，未退役旧入口，未执行整分支全量回归。

#### 任务 17　生产路径退役

- Android 修复与真机记录提交 `358f201a`。此前 macOS 与 iOS 已有编译及链接记录。按调整后的验收范围继续退役。实体手柄与 Windows 前台捕获未补实测，不把合成输入计为实机手柄证据。
- 旧版 `ProjectAssetMode.RetiredRegistration` 首次复现生产选择接受 `assets.meshes` 以及空项目合成资产表。修正后清单契约、Selection、FormalFixtures、RetiredRegistration 通过。Windows 工具定向 21/22，EffectiveFields 首轮超时 60.32 秒，一次重试在插件测试发现阶段超时，单项复验 1/1 通过（50.86 秒），未放宽超时。
- 逐项登记与路径的历史验证迁入 LegacyManifestTests，InputCook 和 SceneCook 通过仅测试构建的清单工具验证。旧 Mesh、PNG 转换及冲突恢复保留在 Renderer.ConvertAssets、SceneAssetDeployment 的隔离工具图，正式 Game 的移包启动交给 OriginAssets.RelocatedGame。输入归属和损坏样本保留在 Input.LegacyDeployment。AndroidPackage 覆盖无资产工程普通文件和大小写变动，Android/iOS 的 Stage 与 OriginAsset 专项核对输入索引及 KTX。iOS 冻结项目改验配置拒收，原生链接由正式项目和空项目覆盖。
- Windows 初次构建命中移动映射旧清单断言、旧测试目录下的作者源和测试依赖顺序问题，改用正式策略及独立的窗口夹具。Linux 新反例直接对 std::byte 反序列化未通过 libc++ 编译，改用指定长度的字符串视图。Linux 全图构建后首次定向 32/34，两个悬空链接断言待复验。

- 悬空链接失败来自旧测试目录残留，改用独立 AssetWorkspace，双击回滚夹具补齐纹理伴随文件。Linux 编辑器 148/148，Windows 编辑器 146/148 后相关复验 6/6。Windows 定向 Input 18/19，Input.Cook 超时后独立复验 1/1（47.65 秒），包含丢失 Current.json 零旧文件读取的 StageStartup 反例已通过。Renderer.SceneAssetDeployment 与 Renderer.ConvertAssets 两个正式脚本都通过。Linux 三组工具与启动、索引、输入检查中仅上述两项旧夹具首次失败。Windows 工具和输入均未放宽超时。
- 检索生产路径后，旧字段仅在拒收诊断、迁移格式与隔离测试中保留。正式 Project.toml 删除重复的场景 Schema 与输入初始表，统一由 AssetStage.json 提供。macOS Editor、iOS Monolithic 引擎编译通过。项目最终链接与签名、设备运行分列。

#### 任务 18　发布边界与集成复验

- 退役提交 `b89d7db2`。边界脚本最初不存在，新增后自测 2/2。既有双模式 APK 和 Windows Deploy 初验均通过，后者从两个实际 Ninja 图提取最终链接。评审后改为从宿主独立确定桌面目标，扩大工具拒收范围，覆盖项目和引擎交付动态库，并加入同目标反序 Cook 根的第二轮发布。此前 APK 与部署仅用于验证检查器，不计作退役后发布。后续在干净提交执行项目集成。
- macOS Editor 及 Game、iOS Game 引擎图编译通过，Game 覆盖 Modular、Monolithic。未运行 Apple 应用。

#### 首轮全量与定向回修（2026-12-31 至 2027-01-01）

`b73e7990`，tree `1662ecb3311146f62ddc1738f6459fcc7b3bf401`，未启用引擎版本覆盖。Windows / Ubuntu 执行全量 preset 构建、CTest 列表与 `ctest --preset <host>-full --no-tests=error --output-on-failure`。以下按初测和复验分别记录。

- Windows 1021/1033，8476.50 秒。ProjectScene、PreviewQueue.DeliveryInputs、LogInitializationFailures、LogRuntimeNoAllocation、PanguMetaProjectSwitch 因等待超时，原超时限制下串行复验 5/5，1473.64 秒。压力组 62 项各 50 轮，3100 次全部通过，290.06 秒。Desktop/AssetStageTests.cmake 双模式、空项目、伪造旧表和缺入口通过。
- Ubuntu 999/1007，13627.55 秒。DiagnosticsConfig.ConsumerMatrix 在 Release Assert ON 配置阶段超时。seat0 恢复锁屏。两桌面均通过正式项目搬移、反序重包和图形刷新与重开。
- 两端另有相同的 7 个失败。5 个宿主用例的共用脚本仍从 TOML 读初始映射，两个渲染脚本复制正式项目时漏掉策略。改用 AssetStage.json 与本轮回执。Windows 用隔离探针先验过 5 个宿主和 Shader 切换。正式脚本仍需复验。
- Android 先后重打包四轮，Monolithic 26、Modular 39 个成员，各含两张 KTX、两个网格、10 份 FSL，同模式逆序发布摘要一致。Xiaomi 23127PN0CC Android 16 真机手动触屏复验，运行标记 `2b0db210fd8d4947b2d875b7`、`a78c2d0ddce54314b2830921` 均通过触摸、呈现、后台恢复、渲染设备重开及关闭。Android 独立 Stage 专项拒绝了旧表，但 Gradle 未转述字段诊断。已补传标准错误，保留非零退出检查。
- Apple 采用原 Mac 共享源码。macOS Editor 和双模式 OriginGame、iOS arm64 两种模式完成原生编译与链接。iOS 首次因子模块 CRLF 识别差异被版本锁拒绝，仅在 Mac 构建进程按 Windows 使用 `core.autocrlf=true` 后通过，未改写第三方文件。Ninja 同名 phony 别名误计为第二条归档命令，过滤空命令后原包验证 15/28 个成员通过。缺少 Metal 编译器，未验证字节码、签名、设备运行或呈现，按用户要求不设运行门槛。
- 独立评审抽查 347 个变更文件涉及的五项重点、升级与生产路径、最终部署。扩大工具拒收和实际链接覆盖，独立推导桌面目标。另保留并发保存风险：句柄身份复核与替换之间，如果第三方恰好替换同名目录项，仍有竞争窗口。已测试同长更改和还原时间戳的保存保护，未专门复现实例化该竞态。

#### 定向复验（2027-01-01）

- `c5da5265`，tree `0d4cb710f635de262f42111059024083a162a0ac`。Windows 顶层和子目录 CTest 先后在 Task、Asset 非目标 GoogleTest 发现阶段超时，按正式启动器执行 5 个 AssetHost 用例，5/5 通过。Renderer 子目录执行 ProjectShaders 与 ScenePresentation，2/2 通过（1551.29 秒）。Linux 同组 CTest 7/7 通过（1628.46 秒）。Linux 配置矩阵单独复跑三路编译仍在 120 秒超时，仅工具构建耗时 116.44 秒。沿用同一脚本、构建上下文和时限，四路编译后 Release、Debug 的 Assert ON/OFF 全部通过。
- Windows 和 Linux 的常规脚本均构建 Editor 和两种 Game Deploy。两端正式 EditorAssetFlow 各 8 个会话、25 张场景图和两次独立 Game 屏障通过，恢复组呈现分别 107、178 帧，纹理修订均为 1/1/1/1/1/2/2/3/3，E 和 FaceSouth 回放均为 12 步。InteractiveEditor 通过。Windows 前台捕获和实体手柄未实测。Ubuntu 50 轮 Wayland 恢复通过，设备 52、Surface 232、Swapchain 60 对，758 次成功呈现，已复锁。iOS 正式校验器复查此前两包通过。Android/AssetStageTests.cmake 通过。
- 补验 AndroidPackageTests 时 FixtureGameB 在 NTFS 上仅改普通资源大小写后触发 AGP 合并索引重复。无策略分支增加稳定排序的磁盘相对路径输入，并在改动其他文件之前单测大小写。直接改已锁定夹具会被 dirty 校验拒绝，需从干净提交重新生成夹具。

## 阶段六交接

2027-01-01。按用户调整后的平台范围完成任务 16–18。前文暂停点和首次失败记录保留作时间线，以下为最终判断。

| 范围 | 结果和证据 |
| --- | --- |
| Windows x64，Clang 23.1.5 | 首轮 1021/1033，5 项同提交串行复验通过，7 项修正后通过。正式部署、反序重包、实窗重开、交互编辑与独立 Game 均通过。 |
| Ubuntu x64，Clang 23.1.0 | 首轮 999/1007。修正后 7 项通过，配置矩阵以 4 路构建通过。独立 Stage 专项复验通过，Wayland 已复锁。 |
| Android arm64 | 正式项目双模式均完成最终链接、验包和手动真机交互。后续 `f462ba03`（tree `01fe9eadf8a6b75b35606054ea0bcfc63ba1f3f4`）修正无策略项目路径输入，AndroidPackageTests 复验通过，包括只改拼写、再改内容、跨项目隔离、双模式和 Swappy 变体。未重新安装无策略测试夹具。 |
| Apple | macOS 两种 Game 和 Editor、iOS 两种 Game 编译通过。iOS 校验脚本修正后验证原 App 与链接清单。只报告编译、链接及宿主检查。 |
| 最后测试源码 | `93da4fb3`（tree `0150c0b33ae3ca2fdbf86a206819348e437d1f80`）仅调整反序列化测试，Windows 和 Linux 各 13/13 通过。clang-format、目标编译数据库 clang-tidy 通过，保留条件编译下的未使用头文件及既有初始化提示。 |

首轮全量与后续复验分列。所有已发现失败都有通过的复验证据，没有在最后一棵树上重复执行全量。各项耗时、重试和未测范围见上文。收尾前对比 `main...HEAD`，评审重点与残余风险见首轮全量记录。任务 17 由 `b89d7db2` 实施，任务 18 的检查器和规范分别为 `ff7802d7` 与 `b73e7990`。

**合并与交接**　2027-01-01，阶段六已完成（Completed）。分支末次提交 `0aae4417` 与合入 `main` 的 `b806e281` 具有相同的 Git tree。阶段 0–6 构成首版基线。合并前已删除旧登记、v1 升级工具及专属夹具，统一场景定义和发布文件命名，补回 Forge 混合图元的数值断言。上表保留原验收时的提交与平台范围。

**后续扩展**　阶段 7、8 暂缓（Deferred），[阶段路线图](../specs/2026-12-25-asset-system-design.md#后续扩展的启动条件)记录重新评审的条件。接入真实 DLC 挂载时，按 [T09 回归要求](../../../Tests/README.md#平台验证与验收记录)复验第二来源、跨域身份、更新分组、预算、释放和关闭。可先运行 `ctest --preset windows-full --no-tests=error -R 'AssetUpdate[.]|RenderUpdate[.]|EditorStage[.]|PreviewQueue[.]|PlaySnapshot[.]'`。现有模拟来源和重复测试不覆盖真实 DLC 挂载。

**收尾**　验收摘要已在 `e4429578` 归档。全部构建和验收进程退出后核对本计划 SDD 目录，4330 个条目中无目录链接、受跟踪文件或运行依赖。仅清理了 `.superpowers/sdd/2026-12-30-asset-stage-six/` 并复核目录不存在，正式测试与构建产物保留。
