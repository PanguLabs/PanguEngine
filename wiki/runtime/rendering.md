# 渲染接入原则

图形与渲染功能以仓库固定的 The Forge v1.63 的公开接口和实现为准。PanguEngine 自定要求超出该版本的公开能力时，直接取消。接入验收依据公开接口可观察的结果和适用的平台契约。[Renderer 接入规格](../../docs/superpowers/specs/2026-11-20-renderer-forge-igraphics-design.md)

接入前先查阅固定版本的 The Forge Samples，核对相关功能的接口用法、资源生命周期和平台处理。接入沿用 The Forge 已有机制，PanguEngine 只添加必要的适配。[The Forge Samples](../../Source/ThirdParty/TheForge/Repo/Examples_3)

## The Forge 的定位与复用边界

> 状态：Partially Frozen。正式场景管线采用 The Forge v1.63 的 Triangle Visibility Buffer 2.0（TVB 2.0）。Renderer 跨帧维护 RenderScene，按实例变化同步，按视图渲染。场景在表面重建、受控设备重开和 Device Lost 时的处理方式已确定。具体接口仍为 Draft，引擎接入与平台验收待完成。[管线选型](../decisions/0023-visibility-buffer-2.md) · [场景同步与设备生命周期决策](../decisions/0024-retained-render-scene.md)

The Forge 是跨平台渲染框架，而不只是 RHI，也不是可直接接管 PanguEngine 游戏场景的完整 Renderer。固定版本的 [README](../../Source/ThirdParty/TheForge/Repo/README.md) 将 Scene 与 Resource Streaming 列为未提供的层，并说明框架提供 Resource Loader、Animation、Graphics 和高级渲染效果等构建块。引入 The Forge 应同时降低图形后端和高层渲染技术的开发成本，而不是仅利用其跨平台 Graphics API 后重新从零编写渲染器。

| 能力 | PanguEngine 的处理方式 |
| --- | --- |
| D3D12 / Vulkan / Metal、Buffer / Texture、Queue / Command、SwapChain、Pipeline State、Descriptor、GPU 内存分配与同步 | 直接复用 Forge Graphics；Pangu 负责所有权、参数转接及必要的生命周期协调，不再自研完整 RHI 或逐个接口重复封装。 |
| 异步 GPU 资源加载（纹理、缓冲、几何）、FSL Shader 工具链 | 复用 Forge 已有机制，并与 Project、构建系统和资产生命周期衔接。资源上传不等于游戏资产管理与流式加载。 |
| 动画、粒子、PBR、光照、阴影等 | 优先评估 Forge 公共组件及样例中的成熟实现，按需求复用或适配，不将样例效果误认为通用生产级接口或五平台已验收功能。 |
| World / ECS、RenderScene、Camera / RenderView、Mesh / Material 实例及资产管理、RenderPipeline、可见性组织、Editor 预览 | Pangu 负责面向游戏世界的语义与系统集成；底层算法和执行机制优先复用 Forge，避免重复实现。 |

建议的逻辑分层如下（名称仅表达职责，不代表已实现类型、独立 Module 或 Service）：

```text
Game / Editor / World (flecs ECS)
    ↓ 实例增删与更新、视图和资源需求
PanguEngine Renderer
    RenderScene / RenderView / RenderResource / Material / RenderPipeline
    ↓ 场景组织、渲染调度与必要适配
The Forge
    Graphics / Resource Loader / FSL / 可复用 Renderer 组件
    ↓
D3D12 / Vulkan / Metal → GPU
```

粗略对标 UE5 与 O3DE：Forge Graphics 对应 UE5 RHI 和 Atom RHI；Forge 的高级组件还覆盖 UE5 Renderer / RenderCore / RDG 与 Atom RPI / Feature Processor / Pass System 的部分技术，但不提供这些系统的完整等价物。Pangu 应补足游戏场景与渲染管线的组织能力，而非照搬这些引擎的全部模块结构。Application 仍负责平台入口、窗口、事件与 EngineHost 生命周期，Renderer 沿用既有宿主和资源所有权边界。

## Forge 渲染能力与复用方向

以下路径均位于仓库固定的 `Source/ThirdParty/TheForge/Repo/`（v1.63）；已确认存在，不表示已接入 PanguEngine 或已经过全部平台验证。

| Forge 源码 / 工具 | 复用方向 |
| --- | --- |
| [Common_3/Graphics](../../Source/ThirdParty/TheForge/Repo/Common_3/Graphics) | 图形抽象与跨平台后端，沿用公开 IGraphics 接口。 |
| [ResourceLoader](../../Source/ThirdParty/TheForge/Repo/Common_3/Resources/ResourceLoader) | GPU 资源异步加载与上传。 |
| [AnimationSystem](../../Source/ThirdParty/TheForge/Repo/Common_3/Resources/AnimationSystem) | 骨骼动画相关能力，按动画系统需求评估。 |
| [AssetPipeline](../../Source/ThirdParty/TheForge/Repo/Common_3/Tools/AssetPipeline)、[ForgeMaterialCompiler](../../Source/ThirdParty/TheForge/Repo/Common_3/Tools/ForgeMaterialCompiler)、[ForgeShadingLanguage](../../Source/ThirdParty/TheForge/Repo/Common_3/Tools/ForgeShadingLanguage) | 资产预处理、材质工具与 Shader 构建；评估和 Pangu Build Tools 的接线。 |
| [Common_3/Renderer](../../Source/ThirdParty/TheForge/Repo/Common_3/Renderer)（含 VisibilityBuffer、VisibilityBuffer2、ParticleSystem） | 优先复用可独立使用的渲染组件与算法。 |
| [01_Transformations](../../Source/ThirdParty/TheForge/Repo/Examples_3/Unit_Tests/src/01_Transformations) | Mesh、Camera 与每帧矩阵资源的传递方式。 |
| [TVB 2.0 数据布局](../../Source/ThirdParty/TheForge/Repo/Common_3/Renderer/VisibilityBuffer2/Shaders/FSL/VisibilityBufferStructs.h.fsl)、[Visibility_Buffer2 样例](../../Source/ThirdParty/TheForge/Repo/Examples_3/Visibility_Buffer2) | 正式场景管线的接入依据。复用批次布局和现有 Shader，Renderer 通过 `IGraphics` 分配批次缓冲并组织过滤与分组、Compute 光栅化、深度转换和着色。 |
| [06_MaterialPlayground](../../Source/ThirdParty/TheForge/Repo/Examples_3/Unit_Tests/src/06_MaterialPlayground)、[09_LightShadowPlayground](../../Source/ThirdParty/TheForge/Repo/Examples_3/Unit_Tests/src/09_LightShadowPlayground) | 提取适用的 PBR、光照、阴影等渲染技术与 Shader。 |

复用前核对固定版本的公开接口、Shader 依赖和资源所有权。TVB 2.0 样例的选卡规则可用于识别待查的 GPU 特性。五个平台的支持范围以 PanguEngine 在目标设备上的正确性与性能实测为准，尤其关注 Android 和 iOS。窗口与事件循环继续由 Application 管理。[上游样例 GPU 配置](../../Source/ThirdParty/TheForge/Repo/Examples_3/Visibility_Buffer2/src/GPUCfg/gpu.cfg)

## Renderer 演进路线：从集成验证转向正式场景

FirstFrame、Triangle、IndexedMesh、MeshTransform 的价值在于验证 PanguEngine 与 The Forge 的真实集成，而不是重新证明 Forge 能绘制这些图形：

| 验证节点 | 集成验收目的 |
| --- | --- |
| FirstFrame | 原生窗口、设备、交换链、帧循环、呈现和关闭。 |
| Triangle | FSL 构建与部署、Pipeline、资源绑定、绘制提交。 |
| IndexedMesh | 顶点/索引上传、跨帧复用、设备重开后的资源恢复。 |
| MeshTransform | 每帧矩阵缓冲、GPU 同步和绑定、变换结果及窗口恢复后的绘制。 |

**Draft。** 上表记录已有接入工作的验收目的。后续开发建议以引擎能否渲染真实场景衡量进展。

1. **补齐平台验收。** 沿用 Application / EngineHost / Renderer 的现有路径，逐平台补齐窗口、设备、呈现与恢复的验收缺口。
2. **定义场景同步和视图渲染契约。** 以 OriginGame 的真实场景确定引擎需要的实例数据。World / ECS 持有实体及其游戏状态，引擎将可渲染实例的加入、世界变换或 Mesh / Material 引用变化、移除同步到 RenderScene。RenderResource 表达实例可共享的资源。
3. **接入 TVB 2.0 场景管线。** 由 PanguEngine Renderer 复用 Forge 的资源加载、FSL 和可见性实现，按场景需求接入材质与光照。用同一场景在目标 GPU 上验证网格、材质、纹理与深度，并记录可见性阶段及完整帧的 GPU 耗时。
4. **让运行时与预览共用渲染路径。** Game Runtime 和后续 Editor 预览可引用同一份已同步的 RenderScene，各自提供 RenderView。移动编辑器相机只需更新该视图。引擎测试通过相同的实例同步与视图渲染入口验证画面，并保留针对平台、资源和呈现契约的最小自动化回归集合。

具体类型、材质资产、资源流式加载、GPU 能力分级及各平台验收范围由后续规格确定。Forge 接入沿用已有公开接口与功能补丁约束。

### 常驻场景、视图与数据寿命

实例同步与视图渲染是两个独立操作。实例加入 RenderScene 后跨帧存在，更新只改变对应实例的状态，移除实例或销毁场景时结束其场景寿命。渲染一个视图时，调用方给出 RenderScene 和 RenderView，Renderer 根据该视图确定可见性并组织绘制。同一帧的多个视图可复用同一次场景同步的结果。

首版的网格、纹理和材质在单个场景内共享。Project 显式声明 glTF 和 PNG，由 Forge 转换，部署后以逻辑路径加载与重载。World 部分同步失败时暂停该场景的全部视图，按最新 World 完成同步后恢复。受控设备重开失败时，游戏回调仍可更新逻辑场景并显式重试。文件输入、两种暂停的语义及 Windows、Android、Linux 真机验收见[首版场景渲染规格](../../docs/superpowers/specs/2026-12-11-renderer-retained-scene-tvb2-design.md)。

文档场景由 Game 从部署的 Recipe 创建 World。Application 的 `WorldRenderScene::Sync` 读取已发布的 `SceneRenderable` 和 `World::Scenes().WorldTransform(...)`，把逻辑资源键转换为当前 RenderScene 的网格与材质。原有 `WorldMeshInstance` 仍可提供直接绘制描述，两种组件共存时同一实体只产生一个渲染实例。先移除已消失的实例，再释放最后一个使用者退出后的材质、纹理和网格。OriginGame 通过 Application 的 `DocumentSceneFrame` 在可恢复同步错误后等待下一帧重试。[桥接实现](../../Source/Runtime/Application/Private/WorldRenderScene.cpp) · [文档场景帧](../../Source/Runtime/Application/Private/DocumentSceneFrame.cpp) · [部署示例](../../Projects/OriginGame/Assets/Scenes/origin.scene.json)

| 数据 | 建议的寿命契约（Draft） |
| --- | --- |
| 实例更新 | 在有效的 World 借用期内提取变换值和资源引用。同步返回后，调用方可复用输入存储；Renderer 持有后续绘制需要的实例状态。flecs 查询、迭代器及组件引用仅在相应借用期内有效。[World 借用契约](ecs.md) |
| 单次渲染的视图 | RenderView 描述这次观察场景的相机。调用返回后可复用视图输入存储，已提交的 GPU 工作所需数据由 Renderer 持有。 |
| 跨帧使用的网格和材质 | 多个实例可引用同一份逻辑资源。引擎的资源所有者维护可重新取得的数据来源，Renderer 据此创建新设备所需的 GPU 资源。 |

TVB 2.0 使用的 GPU 实例数据由 Renderer 组织和上传。首版可以从常驻实例状态逐帧重建这些数据，后续根据实测成本决定是否增量上传。Application 继续协调窗口表面和设备重开。窗口呈现请求、跳帧与失败由对应的视图渲染调用报告。

### Stage 场景资源与设备恢复

旧绘制入口保留文件键。Stage 场景由 Application 提供[受保护的内存输入和重开回调](../../Source/Runtime/Renderer/Public/SceneResourceSource.h)。Renderer 校验网格布局、索引和纹理尺寸，先准备设备对象，再发布逻辑槽。一次设备重开对每个已提交槽调用一次来源回调。失败时保留逻辑引用并暂停，修复后可显式重试。同一产品在同场景内换内容保留原 ID，材质改用另一张纹理时更新其目标槽。

[上传和命令记录](../../Source/Runtime/Renderer/Private/SceneTransfers.h) 按设备代次隔离。上传前登记输入保护，读取结束或撤销已确认后由宿主领取通知。旧代次通知只能解除对应的持有。逻辑退役阻止新录制，已录制的命令须撤销或转入提交记录。每份分配等待所有实际使用队列达到各自最后使用值。Forge 同步上传使用队列空闲证据，绘制使用 Fence 或已确认的队列空闲。没有呈现的会话也在释放和销毁场景时回收已完成的分配。

开设备时创建黑白纹理、零缓冲和采样器，随设备退役和重建。Stage 选中的场景含内置渲染组件时要求场景 Shader 就绪。桌面图形与移动验证范围见[阶段 5 验收记录](../../docs/superpowers/plans/2026-12-29-asset-stage-five.md#执行记录)。

### 设备生命周期（首版已确定）

| 触发条件 | 引擎行为 | Game / Editor 可观察的结果 |
| --- | --- | --- |
| 窗口 resize 或表面重新挂接，设备仍有效 | Application 协调表面变化，Renderer 按需重建交换链和依赖尺寸或表面的资源，复用设备上的网格与材质资源。 | 表面就绪后，原 RenderScene、实例与资源引用可继续用于绘制。 |
| 引擎主动关闭并重开正常设备 | 保留逻辑场景和资源引用。Renderer 从有效资产来源在新设备上恢复资源，同一份共享网格在该设备上只重建一次。必需资源恢复失败时暂停绘制，继续处理窗口事件。 | 向调用方报告出错资源与原因。修复后由宿主显式重试，全部必需资源就绪后用原引用继续绘制，无需 World/ECS 重新登记实例。 |
| 后端报告 Device Lost | Renderer 停止向故障设备提交工作，保留可取得的后端错误与 GPU 诊断，将致命渲染故障上报宿主。 | 宿主结束本次渲染运行。首版以该终止结果完成故障处理。 |

### 场景验收与失败路径（Draft）

首个引擎验收建议放在 `Tests/Renderer`，从调用方可观察的画面验证下列行为。

1. 向场景加入两个共享网格、材质颜色不同的不透明实例，使二者部分重叠且深度不同。采样各自独占区域与重叠区域。以相反顺序注册实例时，重叠区域仍显示前方材质。
2. 只更新一个实例的变换与材质引用，再从两个相机位置渲染同一场景。分别核对两个视图中的新位置、材质与遮挡，同时核对另一个实例仍位于原处。
3. 调整窗口大小，沿用原场景及资源引用核对画面。随后移除前方实例，再次渲染两个视图，核对原遮挡区域露出后方实例或背景。
4. 在两个实例均存在时触发受控设备重开。沿用原实例与资源引用核对恢复后的画面，并核对共享网格在新设备上仅重建一次。另行注入资源恢复失败，核对资源诊断、暂停期间的零提交，以及显式重试后使用原引用绘制的画面。
5. 单独注入后端 Device Lost，核对宿主收到致命故障、后续提交停止且本次渲染运行结束。

[FrameBackend](../../Source/Runtime/Renderer/Private/FrameBackend.h) 已有生产实现 `ForgeBackend` 和测试实现 [FakeFrameBackend](../../Tests/Renderer/FakeFrameBackend.h)。建议用后者注入取图、提交和恢复故障，从调用入口验证跳过、错误传播及恢复行为。迁移旧用例时，逐项核对新测试是否能检出同一种故障，再合并重复覆盖。仍有独立价值的设备重开、资源恢复及平台呈现用例继续保留。[Tests 维护规范](../../Tests/README.md)

## Wayland 上的 Vulkan 呈现与图集

Renderer 从宿主取得 Wayland 表面，按设备规则与实际表面的队列族支持选择 GPU。Renderer 调用 Forge 管理 Vulkan 交换链。Wayland 和 Win32 编辑器共用 ImGui 绘制数据结构和 Overlay 资源管理，Vulkan 的 UI Shader 只部署到 Editor。图集支持局部更新，暂存与命令跨帧对象由后端在使用完成后退役。新图集版本随成功呈现发布。交换链过期后退役并重新挂接，设备丢失由宿主处理诊断和恢复。

Linux 的 FIFO 呈现可能在驱动私有 Wayland 队列中等待上一帧。宿主按 [Window 帧回调](window.md#ubuntu-wayland)调度下一次绘制，Renderer 在取图前再次检查，若同一轮重复请求且仍在等帧，返回 `kSkipped`。提交失败时撤销客户端回调和待应用的缩放状态。帧回调只用于调度，图集发布仍取决于呈现结果，资源回收仍以 GPU 同步为准。

暂存、提交与退役已使用故障注入验证。Ubuntu 真机嵌套 Sway 已验证编辑器的受控设备重建、主动撤销和重挂、真实次优呈现后的交换链重建，以及独立 Game 的主动 Reopen。Linux 后端保留 NVIDIA ICD 已载入的 TLS 辅助库，避免重复创建实例时耗尽静态 TLS 空间。GTX 1050 Ti 上 52 次设备创建与销毁配对，Khronos Validation 零错误。驱动实际丢失设备或表面后的自动恢复待验。[真机恢复记录](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#ubuntu-vulkan-设备重建与表面重挂)

## macOS Metal Overlay

macOS Modular Editor 链接 ForgeOverlay 的 Metal 后端。它在场景的同一目标上绘制 UI，按脏矩形更新字体图集。在上传完成并确认 Metal 提交成功后发布图集。遇到无 drawable、提交失败或中途退役时撤销待发布的更新，设备丢失时传播退役错误。单体和 Modular Game 的部署保持项目场景 Shader 集。合成生命周期与原生链接已有记录，真实 Metal 字节码、图集读回、呈现和资源退役待实机验收。[第四阶段验收记录](../../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录)

## 项目场景和着色器

桌面 Game 宿主通过 `--project <Project.toml>` 选择 Modular 项目，通过 `--scene clear|triangle|indexed-mesh|mesh-transform|retained-scene` 选择 OriginGame 场景。省略场景名时，OriginGame 使用逐帧移动的索引四边形。场景共享同一业务模块、游戏入口及部署包。OriginGame 作为引擎功能的增量式演示项目，新增可运行场景继续累积于此，验收观察器与独立契约测试留在 Tests。桌面和 Android 的取色方式见 [Renderer 平台呈现验收](../../Tests/Renderer/README.md)。

Project 的 `Shaders/FSL/` 提供所选片元、顶点源码或列表，缺省输入取自 Engine 的 `Shaders/FSL/`。OriginGame 的 `mesh-transform.list` 选择矩阵变换着色器，`retained-scene.list` 叠加七个 TVB 着色阶段。构建将有效输入编译到该项目的 `CompiledShaders/<Forge平台>/`，开发态 Modular 清单 `Project.run.json` 的 `shaderRoot` 指向该集合，`shaders` 列出平台相对路径。单体桌面 Game 从本程序旁的集合读取。Apple 宿主缺少目标 SDK 的 Metal 编译器时，可独立构建原生目标；显式构建项目的着色器目标会报告缺失工具。iOS 包内布局留待移动模板确定。

Application 打开渲染设备时传入所选集合，设备重开时继续传入同一路径。缺少绘制要求的字节码时，诊断给出项目名、平台与相对文件路径。同一项目缩减编译集合时，部署按路径与内容哈希清退未改写的旧产物。用户修改的文件保留，项目绘制只读取所选集合登记的成员。共享宿主旁的 `gpu.cfg`、`gpu.data` 继续按原有位置加载。独立渲染夹具沿用程序旁的着色器布局。[Project 设计规格](../../docs/superpowers/specs/2026-11-28-pangu-project-design.md)

## 首个三角形

公开的 `GraphicsContext::PresentTriangle` 在同一帧清除颜色附件、使用 Project 提供的三个顶点绘制并请求呈现。顶点使用 X 向右、Y 向上的裁剪空间和线性 RGBA。借用持续到调用返回。位置或颜色包含 NaN 或无穷大时在取图前返回可恢复错误。`Present(LinearColor)` 继续提供清屏入口。图形接口尚未冻结。[设计规格](../../docs/superpowers/specs/2026-11-25-renderer-first-triangle-design.md)

使用三角形的 Project 通过 `pangu_add_application(... TRIANGLE_SHADERS ...)` 显式启用 Forge FSL 资源。桌面独立部署从可执行文件旁的 `CompiledShaders/<平台>/` 加载。Android 的 OriginGame APK 将 `CompiledShaders/ANDROID_VULKAN/` 按 Gradle 变体和链接模式打包，Forge 通过 `PathStatement.txt` 挂载资源。原生链接与字节码生成可独立验收。[测试工具链说明](../../Tests/Toolchain/README.md)

Windows D3D12 和 Linux Wayland Vulkan 使用独立 Project 验证同一交换链代次内的顶点位置及插值变化、窗口调整后的继续绘制和正常退出。Android Vulkan 验证两个链接模式的 APK、窗口撤销及重建、恢复绘制、SurfaceFlinger 实际呈现和 Activity 销毁。macOS Metal 与 iOS Metal 已完成真实绘制链路的原生编译及最终链接。Apple 宿主当前缺少 `metal` 编译器，macOS 还缺少 Metal 设备及取色权限，实际 Metal 字节码和设备呈现待验。[首轮平台验收](../../docs/superpowers/plans/2026-11-25-renderer-first-triangle.md#首轮平台验收)

## 静态索引四边形

图形 Project 可通过 `pangu_add_application(... INDEXED_MESH TRIANGLE_SHADERS ...)` 接入静态索引四边形，在 Project 中定义 `pg::app::kIndexedQuad` 提供四个顶点和六个 16 位索引。Renderer 在设备打开时上传这对缓冲。`GraphicsContext::PresentIndexedMesh` 逐帧绑定缓冲并呈现；普通 resize 保留几何，完整重开设备时从同一份 Project 数据重新上传。[索引绘制规格](../../docs/superpowers/specs/2026-11-25-renderer-indexed-mesh-design.md)

## 索引网格逐帧变换

应用目标用 `INDEXED_MESH MESH_TRANSFORM_SHADERS` 启用几何和变换着色器，在每帧调用 `PresentIndexedMesh(clearColor, transform)`。传入的 `pg::renderer::MeshTransform::Elements` 以列为序保存 16 个有限浮点数，作用于列向量 `(x,y,0,1)ᵀ`，输出包含齐次 w。Renderer 在上一条 GPU 命令完成后更新矩阵缓冲，继续使用设备上的静态顶点及索引。单参数入口仍使用原有 Graph 着色器。运行时 API 尚未冻结。[设计规格](../../docs/superpowers/specs/2026-11-26-renderer-mesh-transform-design.md) · [平台验收进度](../../docs/superpowers/plans/2026-11-26-renderer-mesh-transform.md)
