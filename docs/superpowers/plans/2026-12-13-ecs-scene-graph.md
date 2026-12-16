# SceneGraph Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use `superpowers:subagent-driven-development` or `superpowers:executing-plans` to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 从场景文档得到可独立保存、Cook、编辑预览和试玩的场景，在 World 安全点以完整实例加载和卸载，并经现有渲染桥接提取已提交状态。

**Architecture:** 内容解析、Prefab 合成和诊断使用同一份纯 C++ 源码，在目标 ECS Module 与宿主构建工具中分别编译。每个 pg::ecs::World 持有自己的 SceneGraph，编辑器管理文档、事务与独立试玩 World，Application 桥接逻辑资源与 RenderScene。内容、编辑、运行时共用稳定身份和同一组验收输入，按下面一个依赖顺序实施。

**Tech Stack:** C++23、Clang、CMake 4.0+、flecs v4.2.0、现有 nlohmann/json、GoogleTest、CTest、现有 The Forge Renderer。

**Spec:** [SceneGraph 定稿规格](../specs/2026-12-12-ecs-scene-graph-design.md)，基线 `87b0b68`。[ADR-0025](../../../wiki/decisions/0025-ecs-scene-graph.md) · [ADR-0026](../../../wiki/decisions/0026-prefab-instance-overrides.md)

## Global Constraints

- `World::Native()` 保持可写，普通 flecs 查询直接看见所有已发布场景实体。托管实体的归属、挂接、转移和销毁经结构变更入口，场景外实体仍由原生 API 管理。
- 对外提交单位是**一个 Scene 实例**。同 World 按接纳顺序逐条提交，各请求恰有一个可关联结果。回调提出的新请求最早在下一安全点执行。World 退休取消尚未执行的请求。
- `ChildOf` 是所有权树。普通引用和空间挂接允许目标卸载，只有显式驻留请求阻止单实例卸载。对外报告含 World、放置、节点、字段或占用方等足以定位失败的信息。
- 已提交的内存文档可以尚未存盘。Play 入队不固定版本。发布前验证实际读取和合成的内容。撤销恢复一笔作者编辑事务实际写入的全部持久化数据，预览重算不占用撤销步骤。
- 保留原有 Scope/Borrow、Module 代码寿命、无异常值错误、Modular/Monolithic 两种链接方式及既有项目资产入口。构建产物不带平台名。新建和修改的 CMakeLists.txt 均用 `cmake_minimum_required(VERSION 4.0)`，遵守仓库的平台校验和命名规范。
- 本计划实现可调用的编辑与试玩接口、宿主 Cook、可部署输入和游戏入口。完整编辑器 UI、通用资产数据库、长期磁盘/网络 ABI、运行中资产热更新和帧调度器仍属独立专题。[C++ 规范](../../../wiki/foundation/cpp-guidelines.md) · [测试维护](../../../Tests/README.md)

## Review Focus

| 容易漏掉的输入或时序 | 验收点 |
| --- | --- |
| 已发布 World 中有一个无过滤原生查询，准备的最后一个组件才失败 | 查询、通知、既有组件值和资源计数均与加载前一致，重试只产生一份完整实例。任务 5。 |
| 原放置被删并用同名对象替换，迁移目的字段已有覆盖 | 重开可取回两份值。选择前不覆盖任一记录。只修覆盖后仍报告独立的失效引用。任务 2、3。 |
| 旧 World 或旧 Scene 的槽位被重用，外部绑定传入已失效的可空目标 | 与主动留空分开处理。发布前再次校验，已转移的存活实体仍可通过原运行时引用找到。任务 5、6。 |
| 零缩放、非均匀缩放结合旋转，或撤销显式参照会闭合依赖环 | 保留完整仿射变换。临时 World 参照下移动十米后，从当前姿态恢复。主动操作失败不写入。任务 6。 |
| 回调提交销毁、后续订阅者读取同一实体，World 随后开始退休 | 后续订阅者仍看到该实体。排队请求只得到一次最终结果，退休后读结果无需重新借用 World。任务 4、5。 |

---

## 文件与依赖

下列新文件与签名是本计划的实现选择。首个纵向交付是 **可往返保存并诊断的 Prefab 文档**，第二个是 **无窗口、无 GPU 的 World 场景**，最后把两者接到真实 Editor、Cook 和 Game 入口。任务 1→2→3 是编辑路径。4→5→6 是 World 路径，其中 5 消费 2 的产物。7 消费 2。8、9 汇合各路径。整个规格维持一份计划和同一套用例。

| 归属 | 文件及职责 |
| --- | --- |
| 内容值、算法 | 在 `Source/Runtime/ECS/Public/` 新建 `SceneContentTypes.h`（纯标准库值类型）、`SceneContent.h`（导出入口）。在 `Source/Runtime/ECS/Private/Content/` 新建 `SceneDocumentCodec.{h,cpp}`、`PrefabComposition.{h,cpp}`、`SceneRecipeCodec.{h,cpp}`。`Private/SceneContent.cpp` 仅承接 Module 导出。三个算法单元也作为源文件编入宿主工具私有目标。 |
| 运行中的图 | 同一 Public 目录新建 `SceneGraph.h`、`SceneTransform.h`、`SceneComponentBinding.h`。在 `Source/Runtime/ECS/Private/` 新建 `SceneGraph.cpp`、`SceneLoad.cpp`、`SceneHierarchy.cpp`、`SceneTransform.cpp`，内部共享数据放 `SceneGraphState.h`。扩展现有 `World.h`、`World.cpp`、`EcsModule.cpp`、`CMakeLists.txt`。 |
| 编辑事务、试玩 | 新建 `Source/Editor/SceneEditor/Core/CMakeLists.txt`、`SceneWorkspace.{h,cpp}`、`ScenePlaySession.{h,cpp}`。普通桌面静态目标 `PanguSceneEditorCore`，供桌面编辑宿主和其验收使用。 |
| Cook、部署、Game | 扩展 `BuildTools/PanguBuildTool` 的 `Private/Main.cpp`、`Private/ProjectManifest.cpp`、`CMakeLists.txt`，新增 `Private/SceneCook.{h,cpp}`。项目构建、客户端与测试文件在任务 7–9 列出。 |
| 正式测试 | 新建 `Tests/SceneGraph/` 存放无 GPU 测试与共享内容夹具。修改 `Tests/CMakeLists.txt` 接线。图形桥接回归沿用 `Tests/ECS/WorldRenderSceneTests.cpp`。宿主工具在独立 BuildTools 测试图注册。 |

**构建边界。** 复用 `Pangu::ECS` 及已有 Module Query、World 工厂和 SDK 发布路径。内容值头只使用标准库，纯算法只使用该值头与私有 JSON 依赖。独立宿主目标 `PanguSceneCookCore` 在 BuildTools 图中编译同一组算法，不导入目标平台的 ECS、flecs、Renderer 或 Runtime 编译选项。编辑目标通过导出的 `Pangu::ECS` 接口调用算法。公共接口中的拥有型结果遵守[受控 C++ ABI](../../../wiki/foundation/abi.md)，回调和销毁代码必须有有效的 Module 持有。

**接口说明。** `SceneDocument` 区分 Scene/Prefab，保存节点、组件字段、嵌套放置、独立 Scene 放置、引用和显式覆盖。`ComponentRecipe` 保存组件身份及合成后的字段，`InstanceRecipe` 保存单次放置的节点图，`SceneRecipe` 还保存实例间的启动依赖与放置顺序。`FieldSchema` 由组件定义方声明字段身份、值类型和引用可空性。内置描述符供宿主、Editor 和 ECS 共用，项目自定义描述符作为内容依赖提供给 Cook，运行时适配器验证相同的 ID/类型。`SceneReport` 为拥有型 `ContentIssue` 列表加当前 World、请求和驻留方上下文。对可独立提交的实例按必需依赖拓扑顺序逐条加载，每个实例保留自己的请求结果。

**运行约定。** 在正式执行工作区从根目录运行 `cmake --preset windows-tests`。任务 1 新增 `PanguSceneGraphTests`，任务 3 新增 `PanguSceneEditorCoreTests`，使用 `pangu_register_gtest` 注册。名字为 `目标.套件.用例`。下文 **验证(T,S)** 调用下列 PowerShell 函数，例如 `Test-SceneSuite PanguSceneGraphTests Document`。构建或 CTest 返回非零时停止该步。

```powershell
function Test-SceneSuite([string]$testTarget, [string]$testSuite) {
    cmake --build --preset windows-fast --target $testTarget
    if ($LASTEXITCODE -ne 0) { throw "Build failed for $testTarget" }
    $pattern = '^' + [regex]::Escape($testTarget) + '[.]' + [regex]::Escape($testSuite) + '[.]'
    ctest --preset windows -R $pattern --no-tests=error --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "CTest failed for $testSuite" }
}
```

每项先创建测试、最小类型声明和必要接线，再运行红灯。缺少新 API 导致的编译失败须具体命中本项符号。否则应由本项的行为断言失败。配置错误、未发现用例和环境错误均不计红灯。代码块是测试主体的关键断言，变量由该步骤点名的输入或生产调用取得。每项的“提交”仅暂存该项文件，记录 `git rev-parse --short HEAD`。按实际编译数据库运行 clang-tidy，对修改的 C++ 文件执行仓库配置的 clang-format。

### 任务 1　可持久化的文档身份与无损往返

**文件**　内容值头、内容导出入口、`SceneDocumentCodec.{h,cpp}`、ECS CMake、`Tests/CMakeLists.txt`。新增 `Tests/SceneGraph/CMakeLists.txt`、`DocumentTests.cpp`、`SceneContentFixture.h`，本任务首次声明新测试目标。

**接口**　`pg::scene` 内以不同强类型表达 `AssetId、NodeId、PlacementId、ComponentId、FieldId、ValueTypeId`，首版用显式分配的 128 位值，保留零值为无效。`ObjectKey` 含本次顶层放置以下的放置序列和节点身份。`FieldKey` 含对象、组件和字段身份。`FieldValue` 持有值类型和可无损保存的值。引用值另存目标路径，区分可空、必需、外部绑定。`SceneDocument` 持有资产身份、种类、节点、放置、覆盖。`OverrideRecord` 持有顶层放置、FieldKey、原类型与原值。导出 `std::expected<SceneDocument, ContentIssue> DecodeDocument(std::string_view bytes)`、`std::expected<std::string, ContentIssue> EncodeDocument(const SceneDocument& doc)`。`ContentIssue` 是含原因、文档、源资产、放置链、节点、字段、引用目标的拥有型记录。

- [x] **红测。** `Document.RoundTripsOrphanAndIdentity` 构造并往返两次放置、同名节点、一个已经失去目标字段的红色覆盖和一个未解析的引用。覆盖原类型和目标路径完全可恢复。重复声明身份、非法根种类和损坏的类型数据报告确切位置。
  ```cpp
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->Overrides, original.Overrides);
  EXPECT_NE(leftKey, rightKey);
  ```
- [x] **验证红灯。** 验证(PanguSceneGraphTests,Document)。
- [x] **实现。** 用仓库现有 nlohmann/json 的无异常解析，先校验键、范围、重复身份和结构，再读值。首版内部 JSON 带格式版本、显式 ID 与字段类型，保留失效覆盖的键和值。语法错误和“已解析但有内容冲突”分开，后者仍可编码保存。节点名、C++ 类型名、字段偏移、flecs ID 均不生成持久身份。此编码用于可运行载体及回归，长期格式和自动 Meta 迁移仍由后续专题定义。
- [x] **验证绿灯。** 验证(PanguSceneGraphTests,Document)，确认重命名、同范围换父沿用原 ID，新建同名对象有新 ID。
- [x] **提交。** `feat: 建立场景文档身份与可往返覆盖记录`。

### 任务 2　按放置合成 Prefab，统一引用诊断

**文件**　新增 `PrefabComposition.{h,cpp}`、`Tests/SceneGraph/CompositionTests.cpp`，扩展任务 1 的类型、导出入口及测试接线。

**接口**　`ContentSource::Read(AssetId) -> std::expected<SceneDocument, ContentIssue>` 按需读取单份文档。`Composition Compose(AssetId root, ContentSource& source, const FieldSchema& schema)` 返回可预览的 `SceneRecipe` 与有序 `std::vector<ContentIssue>`。`SceneRecipe` 按独立实例放置组织节点、归属、参照、已解析的字段与逻辑资源键，保留动态绑定声明。`FieldSchema` 显式映射稳定组件/字段 ID 到值类型和引用约束。编译工具与编辑入口共用同一合成函数。

- [x] **红测。** `Composition.NestedOverrides` 以灰→蓝→红验证去掉外层后为蓝，另一舱仍为灰。两船的推力同时从 100 到 120，A 显式红在源先红后绿时继续有效。`Composition.ReferencePaths` 比较失去写入目标的覆盖、最终必需引用和可空引用。`Composition.Cycles` 分别构造 Prefab 源环、独立 Scene 启动必需环及同一 Scene 普通双向引用。
  ```cpp
  EXPECT_EQ(thrustA, 120);
  EXPECT_EQ(thrustB, 120);
  EXPECT_EQ(previewAfterOuterReset, blue);
  EXPECT_EQ(reportedPlacements, expectedPlacements);
  ```
- [x] **验证红灯。** 验证(PanguSceneGraphTests,Composition)。
- [x] **实现。** 深度优先展开放置，活动递归栈查环，独立分支可重复引用同一源。在本次组成的 `SceneRecipe` 内，以放置身份解析静态跨实例引用，实例化方逐个记录放置到本 World 已发布实例的映射，动态目标仍由调用方提供。以放置路径为键从内到外应用字段覆盖。集合整字段替换。同值覆盖照样保留。对每层所有显式写入诊断缺目标或不兼容。对最终生效字段校验必需引用，可空目标缺席取空。先建本实例全节点表再连普通引用。对独立 Scene 的静态启动依赖另作有向环检查，报告完整放置和字段链。阻塞问题按来源和路径稳定排序，仅遍历请求根可达内容。对失效字段呈现有效下层值，对删除节点不输出实体。
- [x] **验证绿灯。** 验证(PanguSceneGraphTests,Composition)，加入源增删、改名/换父、字段改类型、外层有效覆盖不能吞掉下层无效记录、另一个无关关卡仍通过。
- [x] **提交。** `feat: 合成嵌套场景放置并定位覆盖和引用冲突`。

### 任务 3　编辑事务、冲突修复与按需读取

**文件**　新建 `SceneWorkspace.{h,cpp}`、SceneEditor/Core CMake、`Tests/SceneGraph/EditingTests.cpp`。在根 `CMakeLists.txt` 对桌面 Editor 或桌面测试构建接入普通目标，链接 `Pangu::ECS`。编辑目标与夹具共用同一个生产 Workspace。

**接口**　`SceneWorkspace` 实现 `ContentSource`，具有 `Status Open(AssetId id, const std::filesystem::path& path)`、`Status Save(AssetId id)`、`Status Apply(const EditTransaction& edit)`、`Status Undo()`、`Composition Preview(AssetId root)`。`EditTransaction` 持有有序编辑操作及其文档 ID。操作至少含设置字段、恢复继承、删除/恢复节点、丢弃或重新绑定覆盖、改写引用。重绑以原文档和顶层放置为界。`CollisionChoice` 分为报告冲突、保留目标、采用迁入值。为测试和可调用编辑接口定义 `RebindOverride(EditTransaction& edit, const FieldKey& from, const FieldKey& to, CollisionChoice choice) -> Status`，放置归属由事务的目标文档和字段键校验。

- [x] **红测。** `Editing.RebindCollisionAndUndo` 在源删除整舱后保存、关闭、重开，验证原键与原值。同名新舱保持默认。A 的覆盖重绑到 A 新舱、目标已有值时保持两值供选择。B 和共享源不变。`Editing.MultiDocumentTransaction` 连续提交 A 源删除、B 迁移及一次显式跨文档编辑。
  ```cpp
  EXPECT_EQ(restoredOverride, orphanBeforeMigration);
  EXPECT_EQ(issuesAfterUndo, issuesAfterSourceDelete);
  EXPECT_EQ(otherShipValue, sourceDefault);
  ```
- [x] **验证红灯。** 验证(PanguSceneEditorCoreTests,Editing)。
- [x] **实现。** 一条命令先验证所有持久写入，在内存统一提交，保存写前值与脏状态供逆向恢复。重新合成预览不另占 Undo。修复覆盖只改选定记录，失效必需引用分别修。恢复原 ID 可重新解析。提交后内存文档优先于磁盘，磁盘保存对单文件先写同目录临时文件再替换，发生 I/O 失败保留可修复的内存内容和上一完整文件。
- [x] **验证绿灯。** 验证(PanguSceneEditorCoreTests,Editing)。补验丢弃覆盖、撤销源删除、重绑定类型不符或跨顶层放置，以及撤销一次跨文档操作同时恢复两个文档。
- [x] **提交。** `feat: 实现场景编辑事务和实例覆盖修复`。

### 任务 4　将结构请求接入 World 的安全点与退休

**文件**　新增 `SceneGraph.h`、`SceneGraph.cpp`、`SceneGraphState.h`、`Tests/SceneGraph/RequestTests.cpp`。修改 `Source/Runtime/ECS/Public/World.h`、`Private/World.cpp`、`Private/EcsModule.cpp` 和 ECS CMake。测试复用 `Tests/ECS/EcsHostFixture.h` 启动真实 Host。

**接口**　`pg::ecs::World::Scenes() -> pg::scene::SceneGraph&`。`SceneGraph::Submit(SceneCommand command) -> Result<RequestReceipt>`、`SceneGraph::Flush() -> Status`。`RequestReceipt::Poll() const -> std::optional<CommandOutcome>`，未完成为空，最终值可重复读取。一次请求只产生一次完成记录。`CommandOutcome` 持有结果种类、关联 ID、可选新实例身份和报告。`SceneCommand` 是拥有值的 variant，依次接入 Load、Unload、Reparent、Attach、Detach、Transfer、Destroy、Retain、Release。监听入口 `Subscribe(SceneListener listener) -> Result<Subscription>`，监听者持有 `void(const SceneChange&) noexcept` 回调和其代码寿命保护。`SceneChange` 携带请求、实例及受影响实体身份。订阅生命期由返回值管理。

- [x] **红测。** `Requests.FifoAndNextSafePoint` 从不含业务组件的空 Scene 开始。第一个加入通知请求卸载，第二个读取该根，以两个监听者验证回调提交的请求在下轮才完成。`Requests.RetirePending` 释放借用、关闭 World，随后读取票据。
  ```cpp
  EXPECT_FALSE(fromListener.Poll().has_value());
  EXPECT_EQ(seenByBoth, expectedStructure);
  EXPECT_EQ(pending.Poll()->Kind, OutcomeKind::kCanceled);
  ```
- [x] **验证红灯。** 验证(PanguSceneGraphTests,Requests)。利用无目标的 Unload 验证“成功入队、最终失败”。
- [x] **实现。** World 工厂传入 `ScopeBuildContext::Scope()`。World 拥有图，先退休图再销毁原生 world。`World::Progress` 保留原有步长、stop、quit 和返回值语义，在合法的 flecs 推进返回、本次遍历结束后执行安全点。暂停/无模拟宿主在迭代外显式 Flush。本项先贯通空 Scene 的 Load/Unload（独立根、代次、加入/退休通知），任务 5 在同一条 Load 路径增加有内容的准备与校验。处理本轮起始队列，先提交当前请求、派完全部通知再处理下一条，拒绝嵌套 Flush。RequestStop 关闭接纳并完成取消。队列深拷贝借用输入。票据控制块、结果和错误数据独立于 World，业务回调及其析构在 Module 驻留保护有效时移除。禁止票据反向持有 World Borrow。开发配置对已登记托管实体的 `ChildOf` 变更做可检测的违规诊断，受控写入期间免报，场景树外节点保留原生行为。
- [x] **验证绿灯。** 验证(PanguSceneGraphTests,Requests)，并执行 `Test-SceneSuite PanguEcsWorldTests EcsWorld`，覆盖原有步长、quit、World 隔离与退休。
- [x] **提交。** `feat: 为 World 接入可追踪的场景请求与安全点`。

### 任务 5　准备、校验、发布完整实例

**文件**　新增 `SceneComponentBinding.h`、`SceneLoad.cpp`、`Tests/SceneGraph/LoadTests.cpp`，扩展任务 4 的状态及命令。

**接口**　`SceneInstanceId` 由 World 的 `module::ScopeHandle` 与实例槽、代次组成。`EntityRef` 保留 World 身份、完整 flecs 实体 ID（含代次）以及该 World 签发的非零 `Serial`。原生代次回绕后，旧引用仍失效；转移存活节点时保留该序号。`LoadScene{InstanceRecipe Recipe, std::vector<ExternalBinding> Bindings}` 为单实例请求。`ExternalBinding` 将声明键与具体实例及目标节点相连。`SceneGraph::Find(SceneInstanceId instance, const ObjectKey& key) const -> Result<EntityRef>`、`Resolve(EntityRef ref) const -> Result<flecs::entity>` 仅在所属 World 借用期内使用。`SceneReadView` 只向准备器暴露已发布组件的只读值，`PublishedEntities` 为本次提交提供本地节点键到实体的只读映射。`SceneGraph::RegisterComponent(ComponentId id, SceneComponentAdapter adapter) -> Status`。适配器的 `Prepare(const ComponentRecipe&, const SceneReadView&, SceneReport&) -> Result<std::unique_ptr<PreparedComponent>>` 可失败，`PreparedComponent::Install(flecs::entity target, const PublishedEntities& entities) noexcept` 只装入已准备值、解析本实例句柄，成功通知后才激活外部副作用。`InstanceRecipe` 是 `SceneRecipe` 中某次放置的内容，组件/字段及引用来自任务 2。

- [x] **红测。** `Load.NoPartialVisibility` 在前面组件已准备、末组件故意失败时检查未加过滤的 `Native().each`、既有单例、资源析构计数及通知。`Load.Bindings` 验证同源 A/B、同 Scene 普通双向引用、必需/可空 × 留空、错类型、异 World、准备后失效。
  ```cpp
  EXPECT_EQ(visibleAfterFailure, visibleBefore);
  EXPECT_EQ(resourcesAfterFailure, resourcesBefore);
  EXPECT_EQ(addedNotifications, 0u);
  EXPECT_EQ(firstNotificationTargets, allTargetsInInstance);
  ```
- [x] **验证红灯。** 验证(PanguSceneGraphTests,Load)。
- [x] **实现。** 准备存储使用拥有型 C++ 值，完全置于已发布的 flecs 图之外，不能靠给读者追加查询过滤实现隔离。先建完整本地键表，再准备字段与组件，外部必需目标在提交时须已发布。允许主线程在安全点之前准备后序请求，发布仍依接纳顺序。验收先接纳目标卸载、再接纳并准备引用它的加载，待安全点执行前一条后复核后一条的绑定。可空允许缺席，显式传入的任一无效目标都失败。提交前做最后一次 World/代次、类型、容量和资源校验。安全点内分配根与所有本地实体、连接引用和 ChildOf、装入已准备组件、登记身份映射，随后才发业务通知。原生安装/清理 hook 限组件内部工作，禁止在该阶段调用读图业务。准备失败逆序释放全部临时资源。组件登记持有 provider 代码直至最后一个有关 World/准备值清理完成。用内置空间、可渲染和引用组件及一个第三方风格失败适配器跑同一生产路径。
- [x] **验证绿灯。** 验证(PanguSceneGraphTests,Load)，并用相同输入重试，恰好一个新实例。准备期间让外部目标被先前请求退休，提交失败不能使旧引用命中复用槽。
- [x] **提交。** `feat: 校验场景绑定并原子发布 World 实例`。

### 任务 6　层级、变换、转移与卸载

**文件**　新增 `SceneTransform.h`、`SceneTransform.cpp`、`SceneHierarchy.cpp`、`Tests/SceneGraph/HierarchyTests.cpp`。扩展 `SceneGraphState.h`、结构命令及其通知。

**接口**　`AffineTransform` 保存有限的完整列主序仿射变换，作用于列向量。`Reparent{EntityRef Node, EntityRef Parent}` 为同实例换父，`Transfer{EntityRef Root, EntityRef NewParent}` 明确转移整子树。`Attach{EntityRef Node, EntityRef Origin, std::optional<AffineTransform> Local}` 与 `Detach{EntityRef Node, std::optional<AffineTransform> Local}` 缺省保持世界姿态。`Retain{SceneInstanceId Instance, std::string Owner}` 成功结果带独立 `ResidencyId`，`Release{ResidencyId Id}` 只释放该请求。`Unload{SceneInstanceId Instance}`、`Destroy{EntityRef Node}` 统一走任务 4 的入口。

- [x] **红测。** `Hierarchy.TransferAndUnload` 使用同资产双实例、转移后运行时引用以及原放置查找。`Hierarchy.FollowerContinuity` 检查旋转、非均匀缩放、零缩放、显式指定插槽局部变换与恢复会成环。`Hierarchy.Residency` 两个独立持有者仅释放一个仍报告另一持有者，最后释放后显式重试。
  ```cpp
  EXPECT_EQ(resolvedAfterTransfer, originalEntity);
  EXPECT_FALSE(foundInOriginalInstance);
  EXPECT_EQ(remainingOwners, expectedOwners);
  EXPECT_NEAR(restoredWorldX, detachedWorldX + 10.0, 1e-8);
  ```
- [x] **验证红灯。** 验证(PanguSceneGraphTests,Hierarchy)。
- [x] **实现。** 唯一归属记录是 flecs `ChildOf`，索引仅用于从内容键定位实体。场景外实体允许存在。先验证归属树与实际空间依赖（显式 Origin 优先，再沿包含链找最近空间祖先），拒绝跨 World、自环、混合间接环和直接跨实例换父。转移保留实体 ID、移除旧放置索引，后续原 Scene 卸载不影响该子树。主动换参照解 `ParentWorld × Local = CurrentWorld`，可表示时保持完整矩阵。秩亏时检查是否有解，无法表达则保持原状态。释放前记录**全部存活跟随者**的完整世界矩阵，预检转移/解挂/删除集。有驻留者或准备失败时零写入。被动解挂无法回算或成环时保留归属、临时使用 World 空间并报告节点。每次安全点检查能否恢复，以当时完整姿态回算，再恢复继承。单节点销毁与卸载共用该流程。删除后按 World、实例/实体代次拒绝旧引用。
- [x] **验证绿灯。** 验证(PanguSceneGraphTests,Hierarchy)，补测两个跟随者互有关联、无变换中间父、可解的奇异矩阵、主动失败时所有旧值不变、挂接目标单独销毁、World 退休时仍有驻留令牌。回到任务 4 的 Requests 套件，在同一安全点先卸载后修改：成功卸载时后者失败，被占用时后者可成功，各得一个最终结果。
- [x] **提交。** `feat: 实现场景归属转移和保姿态卸载`。

### 任务 7　把同一套合成规则接入宿主 Cook 与项目部署

**文件**　任务 1 的文档算法与任务 2 的合成算法加入 `BuildTools/PanguBuildTool/CMakeLists.txt` 的宿主私有目标，新增上表的 `SceneRecipeCodec.{h,cpp}`、`SceneCook.{h,cpp}`。修改 `BuildTools/PanguBuildTool/Private/{Main.cpp,ProjectManifest.cpp,RenderAssetPayload.cpp,RenderAssetDeployment.cpp}`、`cmake/{PanguRenderAssets.cmake,StageRenderAssets.cmake.in}`、`cmake/PanguProject/CMakeLists.txt`。新增 `Tests/BuildTools/PanguBuildTool/SceneCookTests.cmake`，在其 `CMakeLists.txt` 与 `Tests/CMakeLists.txt` 注册宿主组 `SceneCook`。新增 `Tests/SceneGraph/Fixtures/Docking/Project.toml`、`Assets/Scenes/dock.scene.json`、`Assets/Prefabs/ship.prefab.json` 和 `Assets/Prefabs/engine.prefab.json`（后两者均在该夹具目录内），供任务 7、8、9 共用。

**接口**　Project.toml 的 `[assets]` 增加可选 `scenes`、`prefabs` 两组 `{id, path}` 表项，路径相对 Project 的 `Assets/`，清单 ID 与目标文档 ID 必须一致。`PanguBuildTool scene-cook --project <Project.toml> --scene <逻辑路径> --output <产物路径> --depfile <依赖文件>`。`EncodeRecipe(const SceneRecipe&) -> std::expected<std::string, ContentIssue>` 与 `DecodeRecipe(std::string_view) -> std::expected<SceneRecipe, ContentIssue>` 共用私有、带版本的有界记录格式，使用同一无异常 JSON 库实现。Cook 只写运行所需的实例、字段、引用、动态绑定声明和逻辑资源键。

- [x] **红测。** 宿主 `SceneCook` 在正式测试工作目录组装夹具，把版本化的 `Projects/OriginGame/Source/OriginGame` 复制为夹具的 `Source/OriginGame`，与夹具清单的 `[modules].game = "OriginGame"` 匹配，沿用实际项目清单校验。用进程运行真实 CLI，好场景可交付，带覆盖冲突的根返回非零并报告文档与字段。未请求的坏源独立存在。覆盖两个同源实例、嵌套依赖变更、跨 Scene 必需环、动态绑定声明有效但尚无运行时对象。破坏产物头或引用索引后 Reader 拒绝。
  ```cmake
  if(status EQUAL 0 OR NOT diagnostic MATCHES "MissingOverrideTarget")
      message(FATAL_ERROR "Expected the removed override target to block cook")
  endif()
  ```
- [x] **验证红灯。** 配置 `cmake --preset windows-tests`，运行 `ctest --preset windows -R '^BuildTools[.]PanguBuildTool[.]SceneCook$' --no-tests=error --output-on-failure`。根组用现有 `pangu_add_build_tools_tests` 驱动独立工具配置/编译并运行其内部 CTest。
- [x] **实现。** 用清单索引按 ID 查找文件，合成时只打开所选根的依赖。输入字节通过共同的 `DecodeDocument/Compose`，输出附带确定顺序的诊断。按实际依赖写 Ninja depfile，清单本身也是依赖。仅成功后将同目录临时产物发布到 `CompiledAssets/Scenes/`，失败退出且阻止本次 staging，保留上次成功文件。将各输出加入 `PANGU_COMPILED_ASSET_FILES` 和逻辑键映射。StageRenderAssets 按 Scenes 分支调用 recipe 校验，复用现有目的地所有权、原子复制、退役及 APK/bundle staging。为 `scene` kind 扩展现有 `render-asset-destination` 的有效载荷分派，避免 Scenes 成员被当作 DDS/KTX。空声明维持现有目标和输出。跨平台路径验证、大小写/Unicode 冲突和项目根边界复用清单既有规则。
- [x] **验证绿灯。** 重跑同一 CLI 组及 `cmake -Dcase=Manifest -P Tests/BuildSystem/ProjectContracts/Run.cmake`。CLI 临时目录含空格，修改嵌套源触发重建，无关源变动不会改变成功根的内容。损坏输入后重跑可恢复。对比 Workspace 与 CLI 给定相同实际输入时的键、字段与原因列表。
- [x] **提交。** `feat: 通过宿主工具构建和部署场景产物`。

### 任务 8　编辑预览、Play 入队与 World 隔离

**文件**　新建 `Source/Editor/SceneEditor/Core/ScenePlaySession.{h,cpp}`、`Tests/SceneGraph/PlayTests.cpp`。扩展 `SceneWorkspace`、SceneEditor/Core 和测试 CMake。桌面入口接线在 `Source/Runtime/ProjectHost/{Main.cpp,ProjectLaunch.h,ProjectLaunch.cpp,CMakeLists.txt}`。

**接口**　`ScenePlaySession::OpenPreview(engine::EngineHost&, SceneWorkspace&, AssetId root, SceneReport&) -> Status`、`RequestPlay() -> Status`、`PumpPlay(SceneReport&) -> Status`、`StopPlay(engine::HostOperationReport&) -> Status`。会话持有编辑和试玩各自的 Context/World Scope 与访问令牌。`SceneWorkspace::Apply/Undo` 成功后让预览消费新合成值，原文档保留失败记录。借用截止后再 `BeginCloseScope/TryFinishCloseScope`，Busy 保留待关闭 Scope 供重试。把可调用会话接到桌面 Modular Editor 宿主（本计划选用可选的 `--play-scene <逻辑键>` 无窗口入口，用于实际打开、推进及退休）。原有无场景的编辑宿主激活流程继续可用。

- [x] **红测。** `Play.UnsavedWallAndUndo` 用真实 EngineHost 打开编辑 World，移动墙只提交内存，开始试玩，修改试玩实体后停止，再撤销。`Play.ReadAtUse` 在 Play 入队与首次读取 Prefab 间提交 V2，分别设置为有效与冲突。验证无关场景仍能试玩。
  ```cpp
  EXPECT_NE(editScope, playScope);
  EXPECT_EQ(playAtStart, committedDoorPosition);
  EXPECT_EQ(editAfterStop, committedDoorPosition);
  EXPECT_EQ(editAfterUndo, beforeMove);
  ```
- [x] **验证红灯。** 验证(PanguSceneEditorCoreTests,Play)。
- [x] **实现。** 编辑器按可合成结果建立预览并报告问题。`ScenePlaySession::RefreshPreview(SceneReport&) -> Status` 以稳定放置/节点键对比上一合成结果，新增/移除经结构入口，字段、材质引用、变换更新保留仍存活节点身份。Apply/Undo 后在编辑安全点调用它，冲突时只刷新可合成部分。Play 接纳只保存请求根和必要调用上下文。真正读取时通过 Workspace 获取已提交内容，对实际输入作联合校验。无冲突后调用 `CreateContext/CreateWorld/AcquireWorld`，给任务 5 的加载入口提供配套绑定。分步失败完整清理临时 World 和借用，保持编辑历史与文档脏状态。Play 中变更只写该 World。Editor 宿主构建条件中接入 `PanguSceneEditorCore`、使带场景的启动路径登记既有 ECS Module，按路径解析 manifest 并选择对应根。打开、推进、停止的生产 API 可独立用于后续 UI。
- [x] **验证绿灯。** 验证(PanguSceneEditorCoreTests,Play)。补验停止时外部仍有 Borrow 导致 Busy→释放后重试、首次读取 V2 才出现冲突时没有已发布试玩实例、失效引用与跨文档撤销后能重新试玩。
- [x] **提交。** `feat: 通过独立 World 驱动编辑预览与试玩`。

### 任务 9　真实 Game 入口、RenderScene 提取与交付

**文件**　修改 `Source/Runtime/Application/{Public/GameEntry.h,Private/GameEntry.cpp,Private/GraphicsApplication.h,Private/GraphicsApplication.cpp,Public/WorldRenderScene.h,Private/WorldRenderScene.cpp,CMakeLists.txt}`、`Source/Runtime/ProjectHost/{ProjectLaunch.cpp,AndroidGame.cpp,IOSApplication.mm,LinkedGame.cpp.in}`。新增 `Source/Runtime/Application/Private/SceneResourceBinding.{h,cpp}` 并接入 Application CMake。扩展 `Projects/OriginGame/Project.toml` 与 `Projects/OriginGame/Source/OriginGame/OriginGameModule.cpp`，新增 `Projects/OriginGame/Assets/{Scenes/origin.scene.json,Prefabs/panel.prefab.json}`。扩展 `Tests/ECS/WorldRenderSceneTests.cpp`，新增 `Tests/SceneGraph/ProjectScene.cmake` 并注册 `SceneGraph.ProjectScene`。更新 `Tests/ECS/README.md` 的入口及 `Tests/README.md` 的验收范围。

**接口**　新增 `GameEntry::StartWorld(engine::EngineHost&, const scene::SceneRecipe&) -> Status`，与已有 `StartWorld(host)` 共用 World 创建/关闭过程，保留原调用方的行为。独立游戏宿主按逻辑键读取产物并调用 `DecodeRecipe`。Play 消费 `Compose` 的内存结果，两条路径共用任务 5 的 `LoadScene`。`RunGame`、`WithGameEntry`、Android 的 `RunActivityEntry` 将可选 recipe 交给对应 `StartWorld` 重载。旧签名转发空输入。iOS 直接调用 `StartWorld`，从 bundle 的选定场景输入走同一重载。场景资源交给 Application，与 `RendererOpenDesc` 的 GPU 配置分开。在 Application 的 `WorldRenderScene::Sync(ecs::World&, renderer::RendererSession&)` 中把已提交实体的逻辑网格/材质键和最终变换转换为本 RenderScene 的 `renderer::InstanceDesc`。继续兼容现有手工提供的 `app::WorldMeshInstance`，同一实体只产生一个实例。

- [x] **红测。** `WorldRenderScene.ManagedScene` 用已有替身 Renderer：首次同步两个共享资源实体、跨视图只同步一次、部分同步失败暂停、卸载和受控设备重开。`SceneGraph.ProjectScene` 在正式 Project 图 Cook、部署并移开源内容（只移动夹具副本），从部署包加载。比较同输入的独立游戏、无 GPU World 和编辑器 API 的稳定节点路径、最终字段、引用对应与变换。
  ```cpp
  EXPECT_EQ(firstVisibleCount, 2u);
  EXPECT_EQ(meshRegistrationsInScene, 1u);
  EXPECT_EQ(headlessWorldValues, cookedGameValues);
  ```
- [x] **验证红灯。** 验证(PanguEcsWorldTests,WorldRenderScene)。运行 `ctest --preset windows -R '^SceneGraph[.]ProjectScene$' --no-tests=error --output-on-failure`。
- [x] **实现。** 让已声明的场景逻辑键（如 `Scenes/origin.scene.json`）通过正常 `--scene` / 已有移动启动参数选择，其余枚举式示例照旧。用宿主已解析的项目资源根读取 cooked 字节：桌面用部署根，Android 用随 Activity 提供的 `AAssetManager`，iOS 用 bundle 内资源。显式场景输入即请求创建 World。先登记组件并调项目可选的 `BindWorld`，再加载到同一 World。成功后才进入原 game loop。在 OriginGameModule 的 Start/UsesWorld/BindWorld/Frame 中增设文档场景分支，创建 RenderScene、绑定已存在的 `WorldRenderScene`、调用 `SyncWorldScene` 和 `PresentScene`。内容中的实体和材质不再由该分支手工构造。场景创建不依赖图形设备。World 就绪后再由绑定的 RenderScene 解析 `LoadMesh/LoadTexture/CreateMaterial`，共享缓存归该 RenderScene 持有。失败时保持同步门控、按最新 World 重试。先撤销消失实例，再释放最后一次引用的资源。释放失败保留清理责任。受控设备重开沿用 Renderer 的逻辑身份。已有 retained-scene 的直接渲染、两种暂停与关闭顺序使用原接口回归。
- [x] **验证绿灯。** 重跑本项两组。对需要窗口呈现的既有用例先执行 `cmake --preset windows-tests -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`，再运行 `ctest --preset windows -R '^Renderer[.]ScenePresentation$' --no-tests=error --output-on-failure`（当前仅在 Windows 和 Linux 注册）。运行 `powershell -File Scripts/build.ps1 build -Project Projects/OriginGame -Kind Game -LinkMode Modular`，正常 Game 宿主打开 `--project Projects/OriginGame/Project.toml --scene Scenes/origin.scene.json`。检查实际包启动和 headless 契约，记录各平台达到的证据层级。
- [x] **提交。** `feat: 将部署场景接入游戏宿主与渲染提取`。

## 规格验收对照

| 规格中的行为 | 负责验证的任务 |
| --- | --- |
| 内容归属、稳定身份、显式同值覆盖、嵌套放置、失效覆盖可保存和修复 | 1–3，7 对比编辑器/CLI 诊断 |
| 静态与显式动态引用、两类环、可空留空与显式坏目标 | 2、5、7 |
| 准备可回收、普通原生查询不可见半成品、通知时整实例就绪 | 4、5、9 |
| FIFO 请求、通知内延迟、退休取消、独立驻留、槽位重用 | 4–6 |
| 子树转移、空间参照、主动失败与被动解挂的姿态连续 | 6 |
| 按事务撤销、Play 读取时取值、独立试玩 World、无 GPU 与部署游戏使用相同内容 | 3、7–9 |

## 收尾验证与归档

- [x] Windows、Ubuntu、macOS 运行新增桌面测试及受影响的 ECS/EngineHost/Renderer 回归。起始命令见上。Ubuntu 使用 `ssh -o BatchMode=yes moozen-ubuntu` 在 `/home/moozen/WindowsGit/PanguEngine`，macOS 使用 `ssh -o BatchMode=yes moozen-macos` 在 `/Users/moozen/WindowsGit/PanguEngine`，对应替换 `windows` 为 `linux` 或 `macos`。专门验证 Game 的 Modular 和 Monolithic。Editor 产品按已有桌面 Modular 边界验收。
- [x] 在引擎测试图构建 `PanguSceneGraphTests`、`PanguSceneEditorCoreTests`、`PanguEcsWorldTests` 后分别执行 `ctest --preset windows -R '^(PanguSceneGraphTests|PanguSceneEditorCoreTests|PanguEcsWorldTests)[.]' --no-tests=error --output-on-failure`。宿主构建组/真实项目专项分别执行并检查非空。按 [移动最终链接说明](../../../Tests/BuildSystem/README.md#移动端最终链接专项) 在 Windows 为 Android、在 Mac 为 iOS 用两种模式验证受影响的最终链接和打包读取路径。最终链接、包内容检查与设备运行分别记录。
- [x] `clang-format --dry-run --Werror` 检查触及的 C++ 源和头，`clang-tidy -p Build/Windows/Tests/Engine` 用实际目标编译数据库检查改动 TU（BuildTools 使用宿主图自己的数据库）。文档只记录真实执行的命令、结果、关键提交与遗留问题。需要全量时三桌面使用正式 full 入口。基线未变且合并 tree 与已测 tree 完全一致时复用结果。
**归档约定**　实施期间临时输入和日志置于 `.superpowers/sdd/2026-12-13-ecs-scene-graph/`。正式验收只依赖版本化夹具。评审及验收完成后，把必要结论同步本计划、Runtime 规范及 ADR 的实施状态，确认无运行任务依赖后清理对应临时目录。[测试维护](../../../Tests/README.md)

**交付状态**　实施基线为 `7c85513`，分支为 `feat/scene-graph`。运行时场景由现有 `Pangu::ECS` 承载，使用 `World::Scenes()` 访问该 World 的 `SceneGraph`。编辑器和宿主 Cook 共用同一份内容合成实现。九项均已实施并完成独立评审，整分支复核与最终验证记录见下文。

- 任务 1　实施 `67de952`，评审修复 `ea688b0`、`912ce1b`，独立复评通过。Windows、Ubuntu、macOS 的 Document 套件各 7/7。Android 与 iOS 的 Monolithic `PanguECS` 编译通过。

- 任务 2　实施 `50907ca`、评审修复 `71c39ed`，独立复评通过。Windows、Ubuntu、macOS 的 Document 与 Composition 共各 17/17。独立放置声明初始空间挂点时，合成按该挂点的目标确定启动顺序，并在成环时区分挂点边和引用字段边。

- 任务 3　实施 `722bb33`、修复 `56a6db1` 和 `39ea2e0`，独立复评通过。修复 macOS 独占临时文件创建、碰撞处理顺序与归属环回滚。Windows、Ubuntu、macOS 的 12 项编辑和 17 项内容用例各 29/29 通过，Windows 独立 Editor 静态库构建通过。

- 任务 4　实施 `39c6898`、评审修复 `99c40d0`。`BeginCloseScope` 后停止接纳并取消待执行票据，观察器覆盖 disabled 和启用 prefab 的表。Windows 129/129，Ubuntu、macOS 的关闭、World、Module、EngineHost 定向回归各 54/54。独立复评通过。固定 flecs 的两处 builder 静态分析警告仍有记录。

- 任务 5　实施 `0a330f5`，评审修复 `9d476af`，三桌面各 53/53。Android 和 iOS 均重新编译并链接 `PanguECS` 动态库。图签发的实体序号防止原生代次回绕后旧引用复活，独立复评通过。

- 任务 6　实施 `1e840f8`、评审修复 `0f5480e` 和 `7aa4b74`。首轮修复后三桌面各 72/72。最终 Windows 73/73，Ubuntu、macOS 的层级定向用例各 19/19。独立复评确认精确可表示的姿态在主动挂接和被动恢复中均优先保留。

- 任务 7　实施 `2731884`、评审修复 `95ce2dc` 与 `ae60291`。Windows 正式 65/65，Manifest 与 Incremental 通过。Ubuntu 和 macOS 最终各通过真实宿主与编辑对照 2/2。已验证初次构建、缺失缓存重建、文件与目录的路径迁移，以及发布失败回滚。独立复评通过。

- 任务 8　实施 `0659b60`、评审修复 `7232913` 和 `d8902ea`。Windows 定向 86/86，Ubuntu、macOS 最终定向各 25/25。Windows 正式 Modular Editor 在严格 `Engine.commit` 下以 `--play-scene Scenes/dock.scene.json` 完成打开、推进和关闭，原项目激活也退出 0。独立复评通过。

- 任务 9　实施 `0aeb70b`，评审修复 `96a8e68` 和 `4eefb29`。已接入真实桌面、Android、iOS Game。Windows、Ubuntu 的文档场景均在两种链接模式通过实际呈现。iOS 宿主校验可空字符串，包对照测试在排除作者源文件后运行。相关修复均通过独立复评，平台细目见下表。

## 产品与平台验收

定向结果按实际运行的提交与目标记录。Windows、Ubuntu 与 macOS 的 World、Editor、Game 和宿主 Cook 使用同一套版本化场景夹具。桌面渲染、移动最终链接、包内容和设备运行分别计入对应平台。

| 平台 | 验证内容 | 结果 |
| --- | --- | --- |
| Windows | `96a8e68` 的 ECS、场景、编辑、Renderer 与宿主定向；严格 `SceneGraph.ProjectScene`、`Renderer.ScenePresentation` | 141/141，两个产品专项 2/2。实际 OriginGame Modular 与搬移后的 Monolithic 包各呈现 120 次，重开成功，跳过和失败均为 0。加强隔离的 `4eefb29` 正式 ProjectScene 再次 1/1。 |
| Ubuntu | `96a8e68` 的定向用例，含 Renderer.Headless、ProjectScene 与 ScenePresentation | 168/168。Modular 和 Monolithic 的独立部署包在 Wayland/Vulkan 上各呈现 120 次，受控重开后正常退出。原有 Monolithic 构建根保留，使用独立 ext4 产品根验收。 |
| macOS | 原生 ECS、Editor、Renderer、EngineHost、宿主 Cook 和真实游戏消费图 | `96a8e68` 定向 160/160、Cook 2/2、严格 ProjectScene 1/1。两种链接模式的真实包均读取部署场景并进入设备初始化。此宿主返回 `kNoDevice`，因此呈现仅在 Windows 和 Ubuntu 完成。对照用例还验证了无 GPU 的 World 快照、源场景隔离以及损坏产物拒绝。 |
| Android | 正式 MobileLink 两种模式及实际 Gradle ARM64 APK | 两种模式均完成 Runtime/业务最终链接、架构、Query 和动态依赖检查。两份 APK 的 `assets/CompiledAssets/Scenes/origin.scene.recipe` 均为 2459 字节，SHA-256 与桌面 Cook 一致。后续已在 Android 真机验收，见最终验证记录。 |
| iOS | `4eefb29` 下使用 iPhoneOS 18.2 SDK 构建真实 OriginGame 与 X1Game，运行正式 MobileLink | Modular 的 91 条和 Monolithic 的 32 条检查命令均退出 0。两份 arm64 OriginGame App 中的 Recipe 逐字节一致，且与桌面、Android 的 SHA-256 相同。当次未运行 iOS 设备。 |

Windows、Ubuntu 的图形回归覆盖设备重开、资源释放和暂停后的下一帧恢复。macOS 的独立 `SceneGraph.ProjectScene` 记录了 World 已加载且没有 Metal 设备。在 `4eefb29` 的运行包副本中，Game 只保留 Cooked 场景，作者文档供 Editor 和无 GPU 对照读取。

79 个改动的 C++ 与 Objective-C++ 源文件及头文件通过仓库 `clang-format --dry-run --Werror`，提交差异通过 `git diff --check`。任务记录中的 clang-tidy 使用相应的 Engine、BuildTools、项目或移动消费图编译数据库。第三方 flecs 的 builder 和 MSVC 标准库有已记录的诊断。iOS 的 Clang 23 在既有 Objective-C ivar 上运行 `cppcoreguidelines-avoid-const-or-ref-data-members` 时崩溃。两种模式仅在命令行排除该项后复验 `IOSApplication.mm`，项目源码诊断为 0。

完整回归使用根项目正式的 `windows-full`、`linux-full` 和 `macos-full` 入口。合并时可用 Git tree 核对已测试的文件内容。

### 整分支复核

整分支复核补齐了编辑器、宿主 Cook 和 Game 之间的接线。项目可通过 `DeclareSceneWorldPreparation` 为每个 World 登记项目组件，并针对当前 Recipe 提供动态目标。Editor 与 Cook 共用资产路径规范和内容诊断格式。未登记为部署场景的旧选择字符串仍交给项目处理。严格 Docking 产品用例覆盖真实 Modular Editor 与 Monolithic Game，并检查项目组件、动态目标、跨文档编辑与撤销、可重试关闭和移除源文档后的加载。[生产准备接口](../../../Source/Runtime/ECS/Public/SceneWorldPreparation.h) · [产品用例](../../../Tests/SceneGraph/ProjectScene.cmake)

实现及集成修正见 `f6c37b6`、`a82dc5b`、`ef897ae`、`54b3a06` 和 `17c12c3`。最终定向复核已关闭 3 项重要问题和 3 项次要问题。Editor 在 100 ms 默认预算内以 1 ms 间隔重试关闭，超时报告 Busy，剩余 Scope 由 Host 排空。三种高层入口和低层组合加载均拒绝重复或未知的绑定组，失败时保留已发布的预览。

Windows 定向 CTest 89/89。严格版本锁下，正式夹具在真正的 Editor 和独立 Game 中用同一项目组件和动态目标完成加载，包含短暂 Busy 正常退出、持续 Busy 有限返回、合法相对清单、编辑撤销、Cook 对照及旧项目选择透传。Ubuntu 的标准无窗口 OriginGame Editor 已验证启动、推进和关闭。macOS 也用标准 Modular ProjectConsumer 与独立 APFS producer 完成同一 smoke。macOS 的旧项目 Release 生成目录已备份在 `~/PanguProjectBuild/OriginGame/macOS/Editor/Modular/Release.before-scene-graph-54b3a06`。

Android 在 `ef897ae` 的正式双模式 MobileLink 和 APK 编译通过，包内相同 Recipe 的大小与哈希一致。iOS 在 `4eefb29` 跑完正式双模式后，又用真实项目图增量验证 `ef897ae` 的新 GameEntry 与 ECS 场景准备符号、最终链接、包内容和定向静态分析。Android 随后的设备运行见下节，iOS 验收截至真实 App 的最终链接和包内容。

全量初验中的 `TestInfrastructure.BenchmarkIsolation` 暴露了纯 Engine 构建对 OriginGame 源文件的无条件依赖。`533d4e1` 将文档场景帧恢复逻辑归入 `Pangu::Application`，实际游戏和桥接测试链接同一实现。Windows 正式隔离用例 1/1 通过，没有 `Projects/` 的夹具中桥接测试 9/9 通过，正常 OriginGame 再次完成 120 次呈现与设备重开。[应用帧实现](../../../Source/Runtime/Application/Private/DocumentSceneFrame.cpp)

## 最终验证记录

三桌面 Full 使用提交 `a469795`，Git tree 为 `a6838c1cdd13e2817644bfa0d1ac20f482919492`。原始资源预检和迁移的后续修复为 `9c7a8bf`、`bfd12ff`，定向复验覆盖这些修复涉及的宿主工具与包发布流程。下表把完整运行和后续定向验证按树分别列出。

| 平台 | 完整运行 | 异常与补验 |
| --- | --- | --- |
| Windows | 453/453，2,742.67 秒 | 包括纯 Engine 隔离、真实 Docking 和实际窗口呈现。 |
| Ubuntu | 首次 439/440，2,813.75 秒 | `Renderer.MeshTransformShaders` 因历史目录缺运行所有者标记而未进入驱动。备份旧目录并从原注册 CTest 重试后 1/1，通过耗时 3.07 秒。其余 439 项复用首次结果。 |
| macOS | 434 项通过，1 项按 Metal 条件跳过，3 项触及时限，共 438 项 | `Renderer.SceneAssetDeployment` 和 `PanguMetaProjectSwitch` 分别达到 1,800 秒、900 秒的 CTest 门限。`DiagnosticsConfig.ConsumerMatrix` 的内层配置达到 120 秒门限。 |

macOS 的完整原 `PanguMetaProjectSwitch` 驱动随后在 872.84 秒退出 0。资源部署驱动超时后继续独立运行，发现 APFS 上合法的目录大小写变更会使原始资源、编译产物和运行清单不一致。`bfd12ff` 按实际目录项检查迁移，并保留原始包数据与归属记录直至编译 Stage 成功。修复后，保留严格版本锁、冷启动、原参数和所有断言的完整部署驱动在 2,340.51 秒退出 0。更新后的 Windows 和 Ubuntu 部署专项、宿主 Cook、Workspace 对照均为 3/3。Ubuntu 的正式部署驱动耗时 851.24 秒。macOS 两种链接模式的实际部署包均验证了新发布流程。iOS 两种 App 的场景产物一致，重新 Stage 前后可执行体散列不变。大小写敏感卷可以同时发布不同拼写的两个原始资源目录，Windows 文件锁冲突会恢复已移动成员。[定向包资源回归](../../../Tests/BuildTools/PanguBuildTool/PackageResourceTests.cmake)

`DiagnosticsConfig.ConsumerMatrix` 的正式单项重试仍在内层 120 秒处超时。独立诊断保留冷启动、四种 Release/Debug 与 Assert ON/OFF 的组合及原断言，24/24 条子命令通过，耗时 624.57 秒。这些补验与正式 CTest 结果分别记录。

九项功能及修复均已通过独立评审，产品专项已完成。macOS 正式 Full 仍有三项超时。依仓库对未通过正式验收的记录保留约定，本计划的 `.superpowers/sdd/2026-12-13-ecs-scene-graph/` 保留原始现场。补验结果已归档，便于后续单独核对时限。

Android 真机最终通过 `adb install -r` 依次安装基于 `bfd12ff` 的 Modular 和 Monolithic APK。两者均由 NativeActivity 的 `scene` extra 选择 `Scenes/origin.scene.json`，在 Adreno 750 上观测到网格上传和连续的 SurfaceFlinger 呈现。保留的 Monolithic APK 的 SHA-256 为 `7ccf8c134b6d28b286ce100c2eb05782f349d1e2ca2e139fe365017d126a27e5`，与设备上的 `base.apk` 一致。两种 APK 中的 Recipe 均为 2459 字节，与桌面和 iOS 产物一致。设备验收原始摘要保存在本地 `Build/Android/Tests/SceneGraph.Device/acceptance-bfd12ff.md`。

复验的完整日志保存在各自的 BuildRoot。Windows 和 Ubuntu 的汇总位于 `Tests/SceneGraph.Acceptance/`，Mac 的最终摘要及带 SHA-256 校验的证据位于 `~/PanguEngineBuild/macOS/Tests/AppleValidationResults/bfd12ff-final-evidence/`。Ubuntu 的两份历史目录完整备份在其 `Tests/` 下的 `Renderer.DesktopTriangle-legacy-20261213T102046-5LENcI/` 和 `Renderer.MeshTransformShaders-legacy-20261213T120300-CxeK8K/`。原始资源迁移发生回滚时，已移动的文件和归属记录按原路径恢复。需要重新创建的空生成目录使用宿主默认权限。

### 2026-12-14 macOS 定向补验

本轮使用 `main` 提交 `d02a4b1`，Git tree 为 `410ef8803a518b1d4b31787796efd2089562da05`。在 Mac 的共享源码挂载上执行 `cmake --preset macos-tests` 和 `cmake --build --preset macos-full --target PanguMetaToolHost`。正式单项使用 `ctest --preset macos-full -j 1 -R` 分别筛选，延长时限的单项由正式注册命令生成独立 CTest 入口。每项内部构建并行度为 2，三项串行执行。

| 测试 | 本轮结果 |
| --- | --- |
| `PanguMetaProjectSwitch` | 正式 CTest 在 900 秒限制内通过，用例耗时 885.28 秒，包含两个预期失败的负例。 |
| `DiagnosticsConfig.ConsumerMatrix` | 正式 CTest 在 121.51 秒失败，复现 Release / Assert ON 的 Engine 配置触及 120 秒内层限制。使用独立 APFS 夹具重跑，内层上限为 240 秒，CTest 上限为 960 秒。四种组合的 24 条子命令全部通过，最长 144.02 秒，总耗时 695.49 秒。 |
| `Renderer.SceneAssetDeployment` | 原注册命令和严格 Git 版本锁下完整通过，耗时 1,879.72 秒，超过正式 1,800 秒上限。补验 CTest 上限为 3,000 秒，覆盖冷构建、部署迁移、冲突回滚及旧版清单启动。 |

资源部署首次补验因 The Forge 的 CRLF 工作树被 Mac 上的 Git 判为修改，停在严格版本锁检查。确认子模块提交匹配后，为重试进程设置 `core.autocrlf=true`，并核验主仓库和子模块的归一化状态。诊断矩阵首次补验的临时夹具误用了符号链接，生成文件已移入证据目录。表内结果来自重新复制夹具后的隔离运行。

时限调整仅作用于 Mac BuildRoot 中的补验入口和诊断驱动副本。本轮执行范围为表中三项，适用的正式 Full 结果见上文。注册命令、单项日志、子命令计时及 SHA-256 清单保存在 `~/PanguEngineBuild/macOS/Tests/AppleValidationResults/d02a4b1-timeout-recheck/`。
