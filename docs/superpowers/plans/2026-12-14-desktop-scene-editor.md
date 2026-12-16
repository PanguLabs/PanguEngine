# 桌面场景编辑器首版 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用 Windows Modular Editor 打开 OriginGame，找到并编辑滑动门，保存重开，再在同进程中试玩同一份项目玩法。

**Architecture:** 编辑器持有窗口、作者工作区和试玩会话。项目资源发现与作者文档打开共用一条路径；构建期提供已转换的资源和映射。场景与 UI 共用 Renderer 的取图、提交和呈现路径；独立 Game 与 PIE 共用项目登记的 ECS 系统。

**Tech Stack:** C++23、Clang、Win32、The Forge D3D12、flecs、Dear ImGui `v1.93.1-docking`、CMake、GoogleTest、CTest。

**Spec:** [桌面场景编辑器首版](../specs/2026-12-14-desktop-scene-editor-design.md)，设计基线 `229ff89`。实施和验收记录见文末。

## Global Constraints

- Dear ImGui 取自上游 `ocornut/imgui`，gitlink 固定为 `144727fad6ded3055d388dadc4072c9c25ee1891`。Win32 输入后端和核心来自同一提交；Dear ImGui 仅由 Windows Editor 私有消费。[同标签官方 Win32 + DX12 示例](https://github.com/ocornut/imgui/blob/v1.93.1-docking/examples/example_win32_directx12/main.cpp)
- 首版使用一个 HWND 和一个交换链。工具面板在主窗口内停靠，中央直接绘制场景。独立可停靠的 3D 视口、Gizmo 和跨窗口停靠另行设计。
- 支持原有 `--project`、`--play-scene` 和 Game 入口。新增 `--edit-scene [<逻辑路径>]`。打开与浏览源文档只读项目清单；`[assets]` 的转换、Cook 与部署职责沿用现行契约。
- Windows 是图形交付平台。Ubuntu、macOS 保持原有 Modular Editor 构建及无窗口运行。Game 和移动构建图保持对 Editor、ImGui 的隔离。
- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[第三方接入](../../../wiki/foundation/third-party.md)与[测试维护规范](../../../Tests/README.md)。测试在所属 BuildRoot 使用可写实体副本；实施日志放入 `.superpowers/sdd/2026-12-14-desktop-scene-editor/`。每项提交注明实测结果。

## Review Focus

| 条件 | 应观察到的行为 | 任务 |
| --- | --- | --- |
| 扫描重复 ID、有冲突的无关场景、越出项目的路径 | 定位涉及的路径，有效独立场景仍能打开 | 1、4 |
| 丢弃旧编辑后候选场景读取失败，或已打开场景缺编译资源 | 前者保留整个旧会话，后者正常进入新文档并能编辑保存 | 4、5 |
| 交换链缩放、字体图集增量更新、设备重开、仅有 UI 的帧 | 图集、裁剪和点击坐标正确，每个可呈现帧只呈现一次 | 2、3 |
| 首次点击取回焦点、按住 E 失焦、关闭确认框停留数秒 | 吞掉成对输入、无残留按键，恢复同一个 World 并排除弹框时长 | 6、7 |
| 双放置共享 Prefab、同一节点被改名、Stop 后再次 Play | 覆盖仅作用于所选实例，玩法依组件运行，第二次从作者位置起步 | 5、6、7 |

---

## 文件与验证入口

下表中“新增”指执行本计划时创建。Editor 工具使用普通目标名，现有 Runtime Module 提供已有的 `Pangu::` 接口。

| 工作单元 | 实现位置与职责 |
| --- | --- |
| 发现与编辑 | 在 `Source/Editor/SceneEditor/Core/` 新增 `EditorAssetIndex.{h,cpp}`、`SceneDocumentSession.{h,cpp}`；沿用 `SceneWorkspace`、`ScenePlaySession` 的作者文档、事务和 World。 |
| 显示与交互 | 新增 `Source/Editor/SceneEditor/Frontend/{CMakeLists.txt,SceneEditorWindow.cpp,EditorPanels.cpp,EditorInput.cpp,EditorOverlay.cpp,SceneEditor.h}`，分别承担窗口循环、面板、焦点路由、ImGui 绘制转换与宿主入口。`Source/ThirdParty/ImGui/{CMakeLists.txt,README.md,Repo/}` 管理依赖。面板、输入路由与渲染适配各使用本目录同名私有头。 |
| 渲染与资源 | `Source/Runtime/Renderer/{Public/RendererSession.h,Private/RendererSession.cpp,Private/FrameBackend.h,Private/Backends/ForgeBackend.cpp}`，新增 `Public/OverlayDraw.h`、`Private/Backends/ForgeOverlay.{h,cpp}`，在 Renderer 的 CMakeLists 和 `cmake/PanguTriangleShaders.cmake` 接入相关 TU 与 shader。Application 复用 `WorldRenderScene` 和 `GraphicsApplication`。 |
| 宿主与项目 | `Source/Runtime/ProjectHost/{Main.cpp,ProjectLaunch.h,ProjectLaunch.cpp,CMakeLists.txt}`；`cmake/{PanguProjects.cmake,PanguApplication.cmake,PanguProjectRun.cmake,PanguProject/CMakeLists.txt}` 接线。OriginGame 提供独立玩法、schema 及作者场景。 |
| 验证 | Editor 逻辑测试与产品驱动归 `Tests/SceneGraph/`，门逻辑测试在 OriginGame 消费图执行，帧提交契约归 `Tests/Renderer/`。Windows Engine 测试图按测试开关构建所需 Editor 测试库，真实 Game 宿主只链接 Game 依赖。改动的测试通过各自 `CMakeLists.txt` 注册并进入合适集合。 |

以下命令在仓库根执行。配置 `cmake --preset windows-tests -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`；若需运行产品专项，先按该专项的 BUILD_TARGETS 构建。用下列命令运行计划中新注册的 GoogleTest 组，分别把目标和套件名作为参数。红灯可以是明确的缺失接口编译错误或预期断言失败；空测试选择不能作为红灯或绿灯。

```powershell
function Test-DesktopEditorGroup($target, $suite) {
    cmake --build Build/Windows/Tests/Engine --target $target
    if ($LASTEXITCODE -ne 0) { throw "构建失败 $target" }
    $pattern = '^' + [regex]::Escape($target) + '[.]' + [regex]::Escape($suite) + '[.]'
    ctest --preset windows-full -R $pattern --no-tests=error --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "测试失败 $target.$suite" }
}
```

各项“断言”是相应用例的核心断言；变量由该用例的临时项目、Fake 后端或真实窗口观察器提供。正式脚本使用版本化夹具。三个里程碑依次为可见场景（任务 1–4）、可持久化的编辑（任务 5）、同进程试玩与产品验收（任务 6–8）。

### 任务 1　建立作者资源索引

**文件与接口**　在 `SceneEditor/Core/EditorAssetIndex.{h,cpp}` 及其 CMake 中实现 `EditorAssetIndex::Refresh(const std::filesystem::path& assetRoot, std::span<const DeclaredAsset> declared) -> pg::Status`、`FindScene(std::string_view key) const -> std::expected<scene::AssetId, AssetIssue>`。`DeclaredAsset` 含逻辑路径与种类；索引结果含种类、路径、文件存在状态以及作者文档 ID；`AssetIssue` 拥有原因、相关 ID 和路径列表。资源清单只补充缺失项。测试加入 `Tests/SceneGraph/AssetIndexTests.cpp` 和现有 `PanguSceneEditorCoreTests`。

- [x] 写 `AssetIndex.DiscoverSearchAndRefresh` 和 `AssetIndex.DuplicateIdentity`。两个目录有同名纹理，一个未登记 Scene 引用未登记 Prefab；另两个文件共享 ID。断言 `EXPECT_EQ(issue.Paths.size(), 2U)`，独立场景仍可解析。测试缺失声明、损坏文档及离开资产根的链接。
- [x] 运行 `Test-DesktopEditorGroup PanguSceneEditorCoreTests AssetIndex`，确认失败点对应资源发现。
- [x] 使用 `PortableAssetPath.h`、`scene::DecodeDocument` 及文档内 ID 建立索引。只纳入 `.scene.json`、`.prefab.json`、`.gltf`、`.png`；使用规范化项目相对路径，从磁盘枚举与清单合并，区分缺失、损坏与重复身份。单个坏文件保留诊断；根目录扫描失败时保留最后一次完整结果。刷新索引不覆盖工作区中的未保存文档。
- [x] 重跑上述测试。断言启动扫描和手动刷新均发现新增资源，按名称或路径的跨目录搜索能列出两个同名结果，操作前后 `Project.toml` 内容一致。
- [x] 提交 `feat: 在编辑器中发现项目作者资源`。

### 任务 2　让场景和 UI 共用一条 GPU 帧路径

**文件与接口**　修改上表 Renderer 文件、`Tests/Renderer/{FakeFrameBackend.h,SessionTests.cpp,CMakeLists.txt}`；在 `Shaders/FSL/Editor/` 新增 UI 顶点、片元、资源绑定声明及 FSL 列表。新增 `RendererSession::PresentOverlay(std::optional<SceneId> scene, const RenderView& view, LinearColor clear, const OverlayDraw& overlay) -> Result<FrameResult>`。`OverlayDraw` 借用顶点、索引、带偏移和像素裁剪区的绘制范围及字体图集更新；引擎侧用带代次的纹理标识。现有 `PresentScene` 和其他呈现路径可继续不带 UI。

- [x] 写 `OverlayFrame.DrawOrder`、`OverlayFrame.AtlasUpdateAndReopen`。记录 Fake 后端的取图、提交和呈现次数；覆盖无场景、场景同步不完整但仍有 UI、索引和顶点偏移、空裁剪、旧纹理 ID、复用在途缓冲。断言 `EXPECT_EQ(presentCount, 1U)`，且跳过取图的帧提交数为零。
- [x] 运行 `Test-DesktopEditorGroup PanguRendererTests OverlayFrame` 观察红灯。
- [x] 扩展 `FrameDraw` 和 Forge 提交，从场景最后一个颜色输出进入 UI 画通道，设置正交投影、裁剪、透明混合，最后统一切换到 present。UI-only 路径也遵循 fence 等待。建立图集创建、脏区域更新和延迟销毁，转换 `ImTextureData` 请求时按行间距拷贝更新区域，区分设备代次；重开设备恢复逻辑资源或触发图集重传。对失效输入返回明确错误；回收前等待对应的 GPU 帧完成，成功前不确认 ImGui 纹理请求。既有 Game 路径在第一次使用 UI 之前不依赖 UI shader 或纹理。
- [x] 重跑 OverlayFrame 和现有 `PanguRendererTests`；在任务 3 的真实窗口中补验颜色、纹理与边界裁剪。输出应同时满足原场景绘制测试和新单次提交测试。
- [x] 提交 `feat: 支持场景与编辑器界面的同帧呈现`。

### 任务 3　接入固定版本 ImGui、Windows 窗口和项目渲染资源

**文件与接口**　修改根 `CMakeLists.txt`、`.gitmodules`、上表 ThirdParty、宿主及 cmake 文件，新增普通静态目标 `PanguSceneEditorFrontend`。在 `ProjectLaunch.h` 给原 `Launch(manifest, scene)` 增加 `LaunchEditor(const std::filesystem::path& manifest, std::optional<std::filesystem::path> initialScene) -> int`，仅 Windows Editor 构建启用，通过共享内部启动逻辑区分缺省场景和普通项目激活。`SceneEditor.h` 提供 `RunSceneEditor(engine::EngineHost&, const EditorProject&, std::optional<std::string_view> initialScene) -> pg::Status`。`EditorProject` 拥有所选项目目录、游戏 ModuleId、字段 schema、已声明资产、RendererOpenDesc。新增 `Tests/SceneGraph/EditorHostTests.cpp`，Windows 专用套件使用 `PanguSceneEditorFrontendTests`。

- [x] 写 `EditorHost.LaunchModes`、`EditorHost.OneWindowDockLayout`。覆盖独立 `--project`、原 `--play-scene`、带/不带路径的 `--edit-scene`、互斥参数及缺项目。ImGui 头部断言 `static_assert(IMGUI_VERSION_NUM == 19310);` 并检查 `IMGUI_HAS_DOCK`。
- [x] 运行 `Test-DesktopEditorGroup PanguSceneEditorFrontendTests EditorHost` 记录红灯。
- [x] 接入精确 gitlink、许可证和核心源码及 `backends/imgui_impl_win32.cpp`。对照标签官方示例的 WndProc、NewFrame、Render、Shutdown 顺序，用 `EditorOverlay.cpp` 对接任务 2。实现字体纹理请求、DisplayPos/FramebufferScale 坐标换算、索引宽度和 reset-render-state 语义。平台多视口关闭，默认左树、右属性、下资源浏览器和中央透明区域；停靠或合并标签后按用户配置保存，测试重定向布局路径到所属 BuildRoot。
- [x] 在根 `CMakeLists.txt` 参照 `PanguSceneEditorCore` 接入新目标，扩展 `Source/Runtime/ProjectHost/CMakeLists.txt` 的 Editor 分支以及 `cmake/PanguProject/CMakeLists.txt` 的 Project consumer 接线。`cmake/PanguProject/CMakeLists.txt` 当前只在 Game 下准备渲染资源；为 Windows 交互 Editor 构建接入已声明网格、纹理与 TVB 项目 shader，添加可独立定位的引擎 UI shader，输出本项目 Editor 开发清单相对路径与实际 `assetRoot/assetFiles/shaderRoot/shaders`。复用现有转换与 Stage helper，保证空项目也能显示 UI、同一共享宿主正确选择不同项目。构建工具在显式构建阶段运行；打开或刷新场景不调用构建工具。普通 Game、其他桌面和移动配置沿原开关。为真实 Windows 宿主带上所需 Renderer/Application/ECS 登记、Agility 导出及运行库。
- [x] 主线程使用一个 HWND 和 RendererSession。复用 Win32 DPI 处理、原生 Surface 与现有 attach/retire 顺序，应用层传递逻辑窗口尺寸及 framebuffer 像素尺寸。显式处理 WM_CLOSE、失焦、最小化、resize；释放设备对 Surface 的借用后销毁窗口。先交付空项目也可用的窗口和面板，命名的场景选择交给任务 4。
- [x] 重跑 Host 套件，构建 `.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Editor`。用 `.\Build\Windows\Editor\Modular\Release\Bin\PanguEditor.exe --project Projects/OriginGame/Project.toml --edit-scene` 验证 HWND 持续运行、UI 实际可见、缩放后命中正确、最小化恢复及重开时布局一致；核对独立 Game 的链接图。
- [x] 提交 `feat: 接入可停靠的 Windows 编辑器窗口`。

### 任务 4　从浏览器安全切换文档并显示真实预览

**文件与接口**　在 `SceneDocumentSession.{h,cpp}` 定义 `OpenScene(std::string_view key, DirtyChoice choice) -> EditorOpenResult`，`DirtyChoice` 为询问、保存、放弃、取消，结果区分已打开、需决策、保留原会话和诊断。`EditorPanels.cpp` 同时服务启动路径和双击路径；项目注册、读取 schema 复用 `ProjectLaunch.cpp` 中已有加载代码。修改 `Source/Runtime/Application/Private/{SceneResourceBinding.cpp,WorldRenderScene.cpp}` 以提供可定位的预览同步错误，保留已有调用契约。新增 `Tests/SceneGraph/SceneSwitchTests.cpp`。

- [x] 写 `SceneSwitch.DiscardIntoBrokenScene`、`SceneSwitch.OpenUnlistedWithMissingTexture`。在 A 内提交未存盘的位置，尝试打开重复 ID、损坏及失踪的 B，核对原值、原选择、旧撤销记录和脏标记。有效 B 内只有纹理产物缺失时断言 `EXPECT_EQ(missingKey, "Textures/door.png");`，B 的文档打开成功。
- [x] 运行 `Test-DesktopEditorGroup PanguSceneEditorCoreTests SceneSwitch`，核对失败与上述区分一致。
- [x] 对不同根创建可回滚的候选工作区与预览会话。在每个工作区用索引登记相关 Scene/Prefab，复用 `SceneWorkspace::Register`、`ScenePlaySession::OpenPreview` 和项目准备器。在成功发布候选前保留旧文档；用户选择保存时，先使保存结果及后续候选所读依赖一致。若目标就是当前场景，普通双击只聚焦；构建后可重新启动 Editor，并从相同作者路径重新打开。丢弃只在切换成功时生效。区分根文档致命失败、既有规则允许部分预览的内容诊断，以及渲染资源缺失。PIE 时另开场景提示先 Stop。旧预览需要重试关闭时保有旧会话至退休完成。
- [x] 为 Editor 建立通用的 World–RenderScene 桥接登记和稳定 declaration ID，由 Windows 交互宿主专用的 `Source/Editor/SceneEditor/Frontend/SceneEditorModule.cpp` 提供。启动交互模式时把其显式 query 与 Renderer、ECS、Application 一并放入宿主启动列表，复用 `WorldRenderScene::Declare/Acquire/Bind/Sync/Detach`。绑定持有自己的 Scope 与 SceneId，无需知道 OriginGame 的私有 `kBridgeDeclaration`。从当前 Editor 运行清单读取编译资源；在已有解析/同步失败位置带回资源种类及逻辑键，显示原始错误与受影响资源。部分同步失败时遵守场景绘制门控，仍提供 UI-only 帧；再次打开项目/场景按新构建的映射和产物恢复。
- [x] 重跑 SceneSwitch。在真实 Editor 手动刷新新增源文件，验证缺失声明、全目录搜索及恢复原目录，单击资产只显示只读类型和路径。双击未登记且依赖齐备的 OriginGame 变体，验证呈现；对缺编译纹理的变体核对提示，保存后按 `[assets]` 构建该纹理，保持该场景未登记，重开验证画面。提交 `feat: 从资源浏览器打开场景并诊断预览资源`。

### 任务 5　层级树、位置编辑、撤销与保存

**文件与接口**　`EditorPanels.cpp` 持有资源路径或“根 AssetId + ResolvedTarget”的选择及待提交文字。`SceneDocumentSession::SetLocalPosition(const scene::ResolvedTarget&, std::array<double, 3>) -> pg::editor::Status` 从合成的局部字段构造属于当前根文档的 `FieldKey`。扩充 `Tests/SceneGraph/{EditingTests.cpp,EditorHostTests.cpp}`。

- [x] 写 `EditorPosition.RightPlacementOnly`、`EditorPosition.UndoSaveReopen`。使用同一 Prefab 的两个放置，另测带旋转、非均匀缩放的矩阵。断言 `EXPECT_EQ(after.Elements[12], newX);` 并逐项比较其余未编辑分量、兄弟放置值及源 Prefab 字节。首轮使用尚未改名的节点或节点键，验收以任务 6 的最终场景为准。
- [x] 运行 `Test-DesktopEditorGroup PanguSceneEditorCoreTests EditorPosition` 确认红灯。
- [x] 树从作者文档和合成的放置路径生成。读取局部矩阵，单笔提交 XYZ，仅替换列主序平移元素 12–14。Enter 确认有限数值，Escape 或失焦取消，等值不入历史。没有局部字段时只读；选资源切到只读资源信息。调用 `SceneWorkspace::Apply/Undo/IsDirty/Save`，接入既有预览通知，维持目标仍存在时的选择。用实例覆盖处理 Prefab 子节点。
- [x] 重跑 EditorPosition、既有 `PanguSceneEditorCoreTests`，验证单步撤销、非法值、保存失败、重开后文档位置与实际画面一致；手动停靠面板后编辑同一字段。
- [x] 提交 `feat: 通过属性面板编辑和保存场景位置`。

### 任务 6　让 OriginGame 的门在两个宿主共享同一份模拟

**文件与接口**　新增 `Projects/OriginGame/Source/OriginGame/Door.{h,cpp}` 和 `Projects/OriginGame/Assets/Scenes/origin.schema.json`，修改 `Projects/OriginGame/{Project.toml,Assets/Scenes/origin.scene.json}`、`OriginGameModule.cpp`。在 `Source/Runtime/Application/Public/WorldInput.h` 与 `Private/WorldInput.cpp` 增加 `AdvanceSimulation(ecs::World&, double deltaSeconds, std::span<const KeyTransition>) -> pg::Result<bool>`。`KeyTransition` 表达逻辑键及按下/释放；宿主提供输入与时长，项目解释业务键。新增 `Projects/OriginGame/Tests/{DoorTests.cpp,CMakeLists.txt}`，由 `Tests/SceneGraph/OriginGameDoor.cmake` 的项目专项在可写的 OriginGame 副本内配置独立消费图并建立 `PanguDoorTests`，与游戏项目构建同一份 `Door.cpp`。参照 `Tests/BuildSystem/Fixtures/ProjectBehavior/CMakeLists.txt` 初始化项目、测试归属及依赖。Engine 根图注册脚本型 `SceneGraph.OriginGameDoor`，不得直接编译 `Projects/` 中的源文件。

- [x] 写 `DoorSimulation.ReverseFromCurrentPose`、`DoorSimulation.RenameAndRestart` 和 `DoorSimulation.DrawTwice`。用同一初值、固定步长依次按 E、松开、半途再按，断言反向瞬间连续、到端点后夹紧、Left 不动，按键自动重复只切换一次。以 `EXPECT_EQ(firstPlayBegin, secondPlayBegin);` 核对新 World 的初始姿态，加入非单位缩放和旋转输入以区分局部轴与世界轴。
- [x] 运行 `ctest --preset windows-full -R '^SceneGraph[.]OriginGameDoor$' --no-tests=error --output-on-failure`（驱动构建并运行 `PanguDoorTests`，逐项检查当次 XML），确认当前缺少项目适配器或输入推进。
- [x] 使用 `DeclareSceneWorldPreparation` 和 `SceneGraph::RegisterComponent` 为每个 World 注册同一 Door 类型及字段适配器；在项目 schema 和场景中显式分配持久组件、字段及值类型 ID。场景原 `Right` 只改显示名为 `SlidingDoor`，保留 ID、父级、初始矩阵和子放置，给它挂 Door。将行程、速度作为作者参数，取有限正数；闭门基准、开关目标和当前进度属于各自 World。可写测试输入自行指定行程、速度，正式场景的参数应使运动在窗口中央清晰可见。
- [x] `AdvanceSimulation` 设置本 World 的输入快照后只调用一次 `World::Progress(deltaSeconds)`。为本步新增每个 World 独占的姿态写入队列，以 `QueueLocalTransform(ecs::World&, scene::EntityRef, const scene::AffineTransform&) -> pg::Status` 在系统遍历中收集值，由 `AdvanceSimulation` 在 `Progress` 返回后按次序调用已有 `SetLocalTransform` 并清空队列，包括失败和退休路径。门系统用初始化时的局部矩阵和当前进度计算姿态。遵守 `SceneGraph::SetLocalTransform` 的安全点约束：使用上述队列，在场景同步前完成写入。在 `Source/Runtime/ECS/{Public/SceneGraph.h,Private/SceneTransform.cpp}` 增加 `SceneGraph::Reference(flecs::entity) const -> Result<EntityRef>`，查询场景图登记的实体代次，复用 `WorldTransform(flecs::entity)` 已有的 World / 实体代次校验。退休或失效实体的排队结果不得作用于新实体。
- [x] 将 Windows Game 的真实按键接入 `Source/Runtime/Application/Private/Platform/Win32.cpp`；在 `GameEntry.{h,cpp}` 对文档场景保有受 Scope 保护的 World 访问，在外层游戏循环绘制前推进。对一个步内的按下/释放保留顺序与次数，Win32 长按产生的重复 keydown 过滤掉；模拟步结束后消耗这批事件。保留已有无 World、手工驱动 World 的项目入口及其他平台兼容路径，避免重复推进。PIE 在任务 7 调同一函数，编辑预览的刷新保持编辑语义。
- [x] 重跑 `SceneGraph.OriginGameDoor` 和既有 SceneGraph 加载与 GameEntry/Renderer 回归。执行 `.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game -LinkMode Modular`，用正式 Game `--project Projects/OriginGame/Project.toml --scene Scenes/origin.scene.json` 验证 E 开关。
- [x] 提交 `feat: 以项目组件驱动滑动门玩法`。

### 任务 7　PIE 切换、输入归属与可取消关闭

**文件与接口**　`SceneEditorWindow.cpp` 持有预览与 Play 的渲染绑定、模拟时钟及关闭状态；`EditorInput.cpp` 实现 `Route(const WindowInputEvent&, InputFocus, UiHit) -> InputRoute`。输入事件区分按下、释放、自动重复、失焦；结果分别表示编辑器消费、仅取得游戏焦点、交付本帧游戏输入。`EditorPanels.cpp` 负责 Play、Stop 与关闭确认，场景操作复用 `ScenePlaySession`。扩充 `Tests/SceneGraph/{EditorHostTests.cpp,PlayTests.cpp}`。

- [x] 写 `EditorInput.FocusClickConsumesRelease`、`EditorInput.EscapeAndToolbar` 与 `EditorPlay.CloseCancelPreservesWorld`。给“门开到一半，申请关闭，等待 10 秒再取消”使用可控时钟，断言 `EXPECT_EQ(worldAfterCancel, worldBeforePrompt);`，第一次恢复帧不补算这 10 秒。另覆盖按住 E 时失焦、捕获时 Esc、Stop 后立即 Play。
- [x] 运行 `Test-DesktopEditorGroup PanguSceneEditorFrontendTests EditorInput` 和 `Test-DesktopEditorGroup PanguSceneEditorFrontendTests EditorPlay`，分别记录路由和生命周期失败。
- [x] 编辑线程调用 `RequestPlay()`，在安全点调用 `PumpPlay(report)`，成功才把输入、时钟和当前视图切到 Play。逐步借用 `PlayWorld()` 调任务 6 的推进，仍用项目准备器和当前未存盘内容；项目玩法与独立 Game 同源。资源浏览器仍可操作，双击另一个场景提示先 Stop。输入先喂 Win32/ImGui 后端维护设备状态，然后只向一个业务目标交付。PIE 成功默认场景焦点；工具栏和面板消耗点击；已释放焦点时第一次场景按下及配对释放均不交付玩法。Esc 释放鼠标捕获并还焦 Editor，模拟继续；失焦清除所有按键和按钮的持有状态。
- [x] 关闭请求先看作者文档脏状态。需要确认则暂停模拟、释放捕获，只保存作者文档；取消或保存失败后保有原 World、原时间进度，重置下一步采样基准并还焦 Editor。明确放弃或保存成功才进入关闭。先结束帧内借用、解除 Play 渲染绑定并 `StopPlay(report)`；Busy 保持停止中并按既有约定重试，随后释放预览绑定、预览 World、渲染会话与 HWND。布局变更或单纯试玩不触发保存提示。
- [x] 重跑以上两组及既有 PlayTests。核对运行中只读属性、Play 启动冲突可定位且预览仍可用、取消关闭后原撤销可用、干净文档直接关闭。
- [x] 提交 `feat: 支持同进程试玩与可取消的编辑器关闭`。

### 任务 8　通过正式项目入口完成验收

**文件与接口**　新增 `Tests/SceneGraph/InteractiveEditor.cmake` 与 `Tests/SceneGraph/ObserveInteractiveEditor.ps1`，修改该目录 CMake 注册和测试说明。注册 Windows `SceneGraph.InteractiveEditor`，声明窗口/GPU/子进程和实际构建依赖；与已有 GPU 窗口观察器互斥。复用 `ProjectScene.cmake` 的版本锁与项目准备、`Tests/Renderer/Acceptance/ScenePresentation.cmake` 的实际窗口识别与采样方法。测试注入键鼠、读取画面、文档和运行结果；生产界面的保存、焦点和呈现链路必须真正执行。

- [x] 先让观察器对错误窗口、无目标像素和提前退出分别给出失败；再用 BuildRoot 下可写的完整 OriginGame 输入、私有用户布局目录和严格 Engine.commit 跑正式产品。冷建项目是准备步骤，记录显式构建结束时刻，独立观察启动、刷新、打开的行为。
- [x] **打开与画面。** 从空选择启动，扫描/搜索并打开未登记场景，另用命名参数直接打开同一场景。核对两块几何与字体 UI 都可见，一次窗口缩放后仍能准确点击。将属性面板与层级树合成标签页，重开后检查用户布局和作者文档字节。最小化恢复；受控重开后核对场景与图集。保留原窗口恢复和一帧冒烟用例。
- [x] **数据与容错。** 先补充丢失的声明文件、手动刷新，核对缺失标记消失；增删复制场景造出同 ID，核对两条路径。实际单击资产只看信息，双击才换场景。在带未保存修改的 A 上逐一走保存/放弃/取消、保存失败、放弃后 B 损坏；回 A 核对历史。去掉测试纹理的编译映射或产物，保留 PNG；按设计打开、改值、保存，核对资源诊断、运行清单及产物哈希、写入时间，检查没有启动 Cook。退出后显式构建纹理，重开仍未登记的场景并核对新画面。
- [x] **门与试玩。** 在同一可写场景上改 X，拍摄门与对照节点，撤销，再修改、保存并重开。另带未保存值进入 Play，测试按 E 途中反向、Esc、首次点击只取焦点、再次输入、关闭取消与 Stop；第二次 Play 从同一作者值开始。用独立 Game 在相同内容与受控步长下比对门的位置；视觉实测与固定步长逻辑测试各自归档。核对退出无遗留窗口、借用或构建任务。
- [x] **回归与归档。** Windows 构建受影响用例后执行 `ctest --preset windows-full -R '^(SceneGraph[.](InteractiveEditor|ProjectScene)|Renderer[.]ScenePresentation)$' --no-tests=error --output-on-failure`；三个专项逐项核对注册及结果。运行前面列出的单元组。Ubuntu 和 macOS 使用各自正式测试图定向执行既有 `SceneGraph.ProjectScene` 及桌面 Modular Editor 无窗口冒烟。用实际生成目标核对移动/Game 的依赖；变更若进入公共 Runtime，还需用受影响平台的正式目标验证编译和最终链接，分别记录实测层级。跨平台具体入口见 [SceneGraph 平台验收](2026-12-13-ecs-scene-graph.md#收尾验证与归档)及 [移动最终链接说明](../../../Tests/BuildSystem/README.md)。对改动自有 C++ 执行 `clang-format --dry-run --Werror`，按真实目标编译数据库运行定向 clang-tidy，执行 `git diff --check`。
- [x] 将实际命令、计数、关键提交和遗留项写回本计划，同步测试入口与相关长期规范。仅在验收及评审通过、必要证据已归档且无运行任务依赖时清理本计划临时目录。提交 `test: 验收桌面场景编辑与试玩流程`。

#### 任务 8 验收记录

任务起点为 `317c9634c8424e76a5e1d1f28bf0ea86452dfe5a`。

| 入口 | 结果与证据 |
| --- | --- |
| Windows Engine 定向回归 | `windows-tests` 启用 `PANGU_BUILD_TRIANGLE_SHADER_CHECK=ON` 后构建 SceneGraph、SceneEditing、DesktopEditor、EcsWorld、Renderer 及 ProjectScene 对照目标。用 `windows-full` 执行五组 174/174，分别为 52、34、22、10（WorldRenderScene）、56。Renderer 含 4 个 OverlayFrame 用例。日志 `Build/Windows/Tests/task8-windows-{config,units-build,units}.log`。 |
| Windows 新实窗观察器 | `SceneGraph.InteractiveEditor` 使用严格版本锁、可写 OriginGame 副本及 Windows OCR。保存 HWND、客户区截图和独立进程日志于 `Build/Windows/Tests/IE/Observe`。开发轮次分别确认错误 HWND、无场景像素和提前退出被拒绝。 |
| Ubuntu、macOS Modular Editor 无窗口 | 直接使用共享源码挂载。旧生产缓存分别因 Linux 内核版本和 macOS 隐式头文件路径变化被拒绝。按各平台正式 preset fresh 配置，通过 `bash Scripts/build.sh build --project Projects/OriginGame --kind Editor --link-mode Modular --fresh` 构建，再运行 `PanguEditor --project Projects/OriginGame/Project.toml --play-scene Scenes/origin.scene.json`，两端均退出 0 并打印 `Editor scene play completed`。日志 `Build/Windows/Tests/task8-{ubuntu,macos}-headless-fresh.log`。 |
| Android ARM64 | 使用正式 Android Monolithic、Modular Game 生产图和 `CrossCompileTests.cmake` 的严格 `android-arm64` 专项，两模式退出 0。检查 ARM64 ELF、Module Query、最终 Runtime 和业务链接，并检查 OriginGame、X1Game 四个 GameHost 动态库及链接清单的 Editor/ImGui 隔离。日志 `Build/Android/Tests/EditorDesktopFinalLink/{Monolithic,Modular}.log`。设备运行未执行。 |
| iOS ARM64 | 从 macOS 的 SMB 挂载直接使用正式 `ios-arm64` preset，分别构建 Monolithic、Modular Game 生产图及 `PanguMetaToolHost`。两模式的严格 `CrossCompileTests.cmake` 均退出 0。验证 arm64 Mach-O、iOS 平台标记 2、Runtime 与 Gameplay/ECS 最终链接、Module Query 和 Modular Frameworks RPATH。核查 OriginGame、X1Game 四个实际应用宿主与链接清单中的 Editor/ImGui 隔离。日志 `$HOME/PanguEngineBuild/iOS/Tests/EditorDesktopFinalLink/{Monolithic,Modular}.log`。设备运行未执行。 |

两个移动平台以任务起点构建，检查了四个模式专项和八个实际项目宿主。任务 8 的观察器与归档更新只涉及桌面测试和文档。

各 Unix 命令临时设置 `GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=true`，用于按 Windows 的行尾解释读取 SMB 工作区。

| 严格专项 | 实际结果 |
| --- | --- |
| Windows 三专项 | `windows-full` 注册并实际运行三个匹配项。提交 `652c3cd`（tree `40a11b4536b95dfb344d7a64cfa57074109512a0`）通过 Renderer.ScenePresentation（287.81 秒）和 SceneGraph.ProjectScene（237.74 秒）。更新独立的 InteractiveEditor 驱动后，以提交 `a619672`（tree `bc31e9ef4da19bba64e86ceed90b19638bdd9228`）重跑该项，1/1（361.89 秒）。两次日志为 `task8-windows-special-strict.log` 和 `task8-windows-interactive-utf8.log`。 |
| Windows 试玩对照 | 实窗显示未保存的作者位置进入 PIE，E 在端点前反向，Esc、回焦、关闭取消、Stop 和再次 Play 均有截图。独立 Game 用同一场景内容比对两端位置。固定步长另由 `SceneGraph.OriginGameDoor` 验证，严格专项 1/1，内层 5/5（`task8-windows-door-strict.log`）。 |
| Ubuntu / macOS ProjectScene | 使用各自正式测试图和严格版本锁，分别通过 1/1。Ubuntu 在 `d21988b` 用时 210.59 秒，macOS 在 `652c3cd` 用时 792.92 秒。两轮的 ProjectScene 脚本和被测生产源码一致。日志 `task8-ubuntu-projectscene-strict.log` 和 `task8-macos-projectscene-final.log`。 |
| 静态检查 | `git diff --check` 与观察器 PowerShell 解析通过。控制者对分支改动的 63 个自有 C++/Objective-C++ 文件执行 `clang-format --dry-run --Werror`，通过。各实现任务按实际目标编译数据库执行定向 clang-tidy，任务 8 未改 C++。 |

Windows 实窗证据位于 `Build/Windows/Tests/IE/Observe`，显式构建时间在 `IE/build-times.log`。实际验证了错误 HWND、缺目标像素与提前退出的三个负对照。生产图和工作区保持隔离。最初严格实窗测试缺少 PowerShell 的 `Get-FileHash`，改用 .NET SHA256。随后以画面位移等待推进和反向，修正固定等待受帧率影响的问题。Windows PowerShell 5.1 需要保留脚本的 UTF-8 BOM，确保内嵌 C# 中文注释后的 Win32 位置消息可执行。停靠操作以新实例重开同一作者场景，在实际合并后编辑保存。下一次重开核对同一 DockId、作者字节、纹理和字体。

与前一被测 tree 相比，后续代码变更仅涉及 `Tests/SceneGraph/ObserveInteractiveEditor.ps1` 与 `Tests/SceneGraph/InteractiveEditor.cmake`。归档提交只变更本计划和对应设计规格。

#### 任务 8 第 1 轮评审复验

- `49da160664948f7675b7cf9ee7918894846ac96c`（tree `0302e0b49b0790107ef5d0e4c0bcc7611d31c830`）在 `windows-full` 严格执行 `-R '^(SceneGraph[.](InteractiveEditor|InteractiveEditorProcessOwnership|OriginGameDoor)|Renderer[.]ScenePresentation)$'`，4/4。实窗 Game 和 PIE 都经 E 前移、反向回到闭门、再开门。独立 Game 121 次呈现、0 跳过、0 失败，正常退出。日志 `Build/Windows/Tests/task8-r1-windows-strict{,-detail}.log`。
- 同一提交的 `SceneGraph.OriginGameDoor` 在 Windows、Ubuntu、macOS 各通过 1/1，项目内层各 6/6 并核对本轮 XML。新增对照在项目消费图运行，GameEntry 从正式 Cook Recipe 创建文档 World，编辑器通过 ScenePlaySession 创建 Play World。两个 World 按同一 E 序列执行 12 个 0.25 秒步进，逐步比完整变换、门的反向和端点并检查左侧参照不动。Ubuntu 和 macOS 使用各自官方测试预置和 SMB 原源码，日志 `task8-r1-ubuntu-door-strict.log`、`task8-r1-macos-door-strict.log`。测试开启时，已生成的 Game 链接命令仍未引用 Editor 或 ImGui。
- 启动负对照证实，若先执行再绑定 Job，启动即退出的子进程会漏计。证据写入负对照证实，若在回收前尝试写入坏路径，根进程和子进程仍存活。日志 `task8-r1-ownership-late-red.log`、`task8-r1-ownership-cleanup-red.log`。正式观察器在恢复主线程前绑定带关闭回收的私有 Win32 Job，关闭 Job 后才写证据。启动只能包含确切根 PID 和系统目录中的 conhost，累计数可识别已经退出的额外进程。
- `933e4d6d6e2bbb1c462f94d8c7a654aefd47675b`（tree `6cf5a901b94e20d521190da8f03c65eb731340af`）收紧启动 PID 与系统进程检查。以 `ctest --preset windows-full -R '^SceneGraph[.]InteractiveEditor(ProcessOwnership)?$' --no-tests=error --output-on-failure` 复验两项直接受影响的专项，2/2。日志 `Build/Windows/Tests/task8-r1-exact-root-strict{,-detail}.log`。门固定步长项目代码和 Renderer 的兼容调用未变，复用上一提交的实测结果。
- 新增 C++ 测试文件通过 `clang-format --dry-run --Werror`，按实际 OriginGame 消费图数据库运行的 `clang-tidy` 未报告自有源码诊断。Git 差异检查通过。本轮只改验收代码与文档。

#### 分支最终评审修订

- 图形错误后，在同一编辑窗口中关闭旧 Renderer、退还预览与 Play 的渲染绑定，再打开新设备，重建交换链、场景与 ImGui 图集。Renderer 暂时不可用时保留作者文档、撤销与 Play World，暂停累计模拟时长。此时请求关闭有未保存编辑的文档，使用 Win32 原生保存确认。取消或保存失败会保留当前会话。
- Asset Browser 双击打开保留第一击前的属性选择，取消、保存失败或候选读取失败后仍显示该选择。刷新发现当前根身份冲突时，当前路径的双击和 Play 均显示冲突 ID 与路径。
- PIE 在原有 World 输入快照中按序交付左键、右键、中键及两个侧键的转换，取焦首击与配对释放由编辑器消耗，失焦或还焦释放已交付的输入。独立 Windows Game 识别 E 的系统键释放，之后的 E 可正常反向。
- 确认属性编辑或撤销后的预览在该帧同步，继续由 Renderer 在同一交换链提交一次呈现。
- Fake Renderer 覆盖 sticky device-lost、重开失败后再次尝试、同一作者和 Play World、撤销历史及新代次图集。Windows 独立 Game 观察器检查系统释放后的第二次 E。设备丢失使用可控 Fake 注入，Windows 实窗覆盖正常图形路径。
- 生产修订 `b3bf2b180a502ccd9c674ab66f43233e162774be`（tree `f0c024a60bdefbef8f40a960b150c7e5304b9134`）的 Windows `PanguSceneEditorFrontendTests` 与 `PanguSceneEditorCoreTests` 定向测试 59/59。Ubuntu 与 macOS 从原 SMB 目录通过正式预置重链 `PanguEditor`，SceneSwitch 和 WorldRenderScene 两组各 16/16。Android 和 iOS 各从现有正式生产图重编 `PanguApplication`，双模式 OriginGame、X1Game 各自重链成功，产物分别为 ARM64 ELF、ARM64 Mach-O，链接命令无 Editor 或 ImGui。移动结果仅覆盖编译与链接。
- 最终生产与测试提交 `0a0195a81ecfd73e040ee15ef5160f73d26e2f7e`（tree `5adabd7f2680fb2fd1cb427bc1ba9d16e20f585a`）从干净 Windows 版本锁重新构建并运行两个定向组，60/60。定帧双击用例检查 Cancel、Save 失败及候选损坏后 Inspector 的实际绘制内容，负对照故意保留候选选择时三项均失败。Fake 恢复用例连续三次成功。后续生产加固仅修改 Windows Editor 私有面板，不影响已验收的其他平台链接。
- 同一最终 tree 执行 `ctest --preset windows-full -R '^SceneGraph[.]InteractiveEditor(ProcessOwnership)?$' --no-tests=error --output-on-failure`，2/2。正式实窗使用真实双击打开有效资产，通过 Open scene 与 Play 核对当前根冲突，另有真实冲突双击及三种事务属性回滚的暖验记录。Edit、Dock、Missing、Reopen、Game 五阶段全部通过。独立 Game 检出 E 系统释放后的反向，累计 122 次呈现、0 跳过、0 失败，正常退出。摘要、完整日志、定向结果、红绿及暖验证据归档至 `Build/Windows/Tests/EditorFinalReview/`。

#### 前七项实施提交

| 任务 | 实施及复审修订 |
| --- | --- |
| 1　作者资源索引 | `82928e6`、`6d53608`、`cae9e51` |
| 2　场景与 UI 呈现 | `8572931`、`ac0b023`、`fb46ec4` |
| 3　Windows Editor 宿主 | `0a37a0b`、`0e19037` |
| 4　场景打开与预览 | `abdc563`、`6036a19` |
| 5　位置编辑与保存 | `299fb97`、`15c393a` |
| 6　OriginGame 滑动门 | `b2cd33b`、`3693b4c`、`9a5cc9b` |
| 7　同进程试玩与关闭 | `a2ad59f`、`2f380ea`、`317c963` |

#### 宿主与验收边界

- 默认 Windows Editor 输出的 `PanguECS.dll` 被早期验收窗口占用。Windows 交互产品用同一正式 preset 在独立 `Build/Windows/Tests/IEE` 构建并验收，Game 使用 `IEG` 生产图。两者是与 `IE` 用例夹具分开的可复用生产构建目录。
- 已核验的早期测试进程为 `3788`、`8140`、`57252` 和 `57664`。宿主拒绝终止。正式实窗和进程所有权专项中的新窗口均按预期结束，异常路径由私有 Win32 Job 回收。
- 实窗验收覆盖本机的缩放、停靠和重开，未跨显示器切换 DPI。Windows 混合 GPU 呈现过滤通过可控调试队列及单 GPU 原生探针检查。移动验收截至最终链接，未在设备运行。
- 正式输入单测检查取焦首击及配对释放未交给 Play，并检查取消关闭后的继续推进。实窗以停靠、焦点、输入后画面和关闭前后门位置作为证据。

#### 分支终审

分支总评审提出的五项问题和同帧预览同步已通过限定差异复审。`0a0195a` 是最终实窗和 Windows 定向测试的受测提交。`73f1cca` 及其后的归档仅更新本计划。完整修订报告、严格测试日志和对照截图已归档至 `Build/Windows/Tests/EditorFinalReview/`。

- 已显示编辑器关闭确认后，如果恰遇到图形故障且设备持续重开失败，再次请求关闭才会显示原生保存确认。窗口、作者文档和未保存编辑在此期间保留。
- 资产根变成普通文件后的快照保留、正式 GameEntry World 穿插重复绘制的专项，以及材质创建失败的诊断文案继续留账。现有测试验证了资产根缺失时的快照、同输入同步长的 Game 与 PIE 门轨迹和编译资源缺失诊断。
