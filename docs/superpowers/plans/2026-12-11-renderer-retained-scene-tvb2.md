# 常驻场景与 Visibility Buffer 2.0 实施计划

> **执行方式**　逐任务分派与评审使用 `superpowers:subagent-driven-development`（推荐），本会话直接实施使用 `superpowers:executing-plans`。按复选框跟踪进展。

**目标**　通过引擎正式入口，在 Windows D3D12、Android Vulkan 和 Linux Vulkan 上绘制同一份文件资产场景，验证实例增量同步、多视图、设备恢复与故障终止。

**架构**　宿主 Forge AssetPipeline 转换项目声明的 glTF 和 PNG。Renderer 持有跨设备周期的逻辑场景，Forge 后端持有单个设备周期的 GPU 资源。World 同步与视图绘制分别调用这一套场景操作，Application 管理窗口与显式重开。

**技术栈**　C++23、Clang、CMake 4.0+、Ninja、CTest、flecs、The Forge v1.63、FSL、Android Gradle 模板。

**规格**　[首版常驻场景与 Visibility Buffer 2.0](../specs/2026-12-11-renderer-retained-scene-tvb2-design.md)，规格提交 `4868a57`。任务 1–9 的实现与定向复审已通过。Windows、Linux 和 Android 已在统一 OriginGame 上完成双模式呈现验收。Apple 的原生链接、MSL 源码与设备验证层级分别记录在下文。

## 全局约束

- Forge 固定于 `7443530ef7e888771f307de74b7872becfd64450`。复用公开接口和样例算法，在引擎目录适配 Shader；保留原清屏、三角形、索引网格及其可选 Shader 集合。每进程一个图形会话，操作在会话线程串行执行。
- 网格、纹理、材质和实例引用归属单一场景。文件产物在一次运行期间稳定。首次加载成功即就绪；受控恢复暂停期间仅登记 CPU 侧逻辑状态。World 同步完整且设备就绪才能绘制。
- 统一矩阵列主序、列向量、X 向右、Y 向上，深度近端 1、远端 0。首版范围为不透明静态索引三角网格与基本色纹理。视图可以在同一窗口依次观察。
- 首个画面里程碑为 Windows 双实例遮挡；Android 和 Linux 真机同样是完成条件。记录可见性阶段与完整 GPU 帧耗时。Apple 分开记录原生链接、FSL 编译和真实画面。详见[测试规范](../../../Tests/README.md)、[宿主构建规则](../../../Scripts/README.md)及[C++ 规范](../../../wiki/foundation/cpp-guidelines.md)。

## 评审重点

| 输入或状态 | 必须能检出的回归 |
| --- | --- |
| 只修改 glTF 外部几何缓冲，或两个目录各有同名文件 | 转换过期或产物互相覆盖。任务 2、3。 |
| 一个文件含多个 mesh/primitive，同一范围被两个不同实例绘制 | 批次标识截断、错误材质、过滤或着色遗漏实例变换。任务 5、6。 |
| 同步部分成功后，出错实体被删除，随后实体索引被复用 | 两个视图看到部分更新，或旧实例误命中新实体。任务 7。 |
| 受控重开中第二个资源失败，随后释放旧资源并登记替代品 | 回调退出、绘制触发自动重试、半成品泄漏或重试复活旧资源。任务 8。 |
| 真实 Device Lost 与可恢复错误到达同一个帧回调 | 游戏吞掉致命错误继续提交，或把需要重试的错误升级成致命错误。任务 8、9。 |

## 文件与任务顺序

| 任务 | 代码和数据归属 | 可独立评审的结果 |
| --- | --- | --- |
| 1–3 文件资产 | `BuildTools/PanguBuildTool/Private/` 解析与校验，新增 `BuildTools/ForgeAssetPipeline/` 宿主工具接线，`cmake/` 与 Android 模板部署 | 从显式源文件得到可搬移、可增量构建的项目产物 |
| 4–6 首次出图 | `Source/Runtime/Renderer/{Public,Private}/` 场景与后端，`Shaders/FSL/TVB2/` 引擎适配，Application 对外入口 | 场景所有权、真实文件加载、Windows TVB 2.0 画面 |
| 7–8 同步与恢复 | `Source/Runtime/Application/` 组装 World 桥接与宿主回调，Renderer 管理场景状态和设备资源 | 部分同步、重开重试及 Device Lost 各自的行为 |
| 9 平台验收 | `Tests/Renderer/` 拥有同一项目夹具、观察器与 CTest 接线 | 三平台真实画面、GPU 测量、已有契约回归 |

**测试运行约定。** 从仓库根运行。Windows 首次及改动 CMake 后执行 `cmake --preset windows-tests -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`。下文 **单测(R)** 表示先运行 `cmake --build --preset windows-fast --target PanguRendererTests`，再运行 `ctest --preset windows -R R --no-tests=error --output-on-failure`，用任务给出的完整正则替换 R。**专项(R)** 使用同一 CTest 命令，按现有 `pangu_register_test` 约定登记独立夹具及构建依赖。首次红灯应来自预期契约或缺少待实现符号；注册缺失、零用例和环境故障不能作为红灯。下面的断言用测试夹具的操作简记，生产接口列在各任务中。每项完成后只提交该项文件，记录提交号和验证结果。

### 任务 1　项目显式声明与逻辑路径

**文件**　修改 `BuildTools/PanguBuildTool/Private/ProjectManifest.cpp` 的 `ParseManifest`、`ToJson` 以及 `Tests/BuildSystem/ProjectContracts/Manifest.cmake`。消费已有 `DiscoverProjectsJson(engineRoot, projectSelection)`。

- [x] 在既有 Manifest 专项追加断言：`assets.meshes == ["Meshes/A/wall.gltf","Meshes/B/wall.gltf"]`，`assets.baseColorTextures == ["Textures/brick.png"]`。无声明的既有清单成功且集合为空。重复逻辑键、越出 Assets 根的路径、错误扩展名和类型报告清单字段及输入值。
- [x] 运行 `cmake -Dcase=Manifest -P Tests/BuildSystem/ProjectContracts/Run.cmake`，确认失败来自资产字段。
- [x] 采用 `[assets]` 下 `meshes`、`baseColorTextures` 两个可选 TOML 字符串数组；保留相对目录、统一路径分隔并检查在目标文件系统上会冲突的输出。将验证和发现放在 C++ 工具中，沿用项目 JSON 输出。未声明的 PNG 继续按原规则部署。
- [x] 重跑上述命令，期望退出 0；提交 `feat: 声明项目场景网格与基本色纹理`。

### 任务 2　宿主转换与外部缓冲增量依赖

**文件**　新建 `BuildTools/ForgeAssetPipeline/CMakeLists.txt`、`cmake/PanguRenderAssets.cmake`、`BuildTools/PanguBuildTool/Private/RenderAssetInputs.{h,cpp}`、`Tests/Renderer/Acceptance/ConvertAssets.cmake`；修改工具的 `Private/Main.cpp`、`CMakeLists.txt` 和 `Tests/Renderer/CMakeLists.txt`。共用夹具放在新建的 `Tests/Renderer/SceneProject/Assets/`，含 `Meshes/wall.gltf`、外部 `wall-data.bin`、两张有不同色块的 RGBA PNG。创建时核对 glTF 有两个 mesh、至少三个 indexed triangle primitive，位置和 UV 数据齐全。

- [x] 登记 `Renderer.ConvertAssets`。断言两个目标的几何有 `GeometryTF` 文件头、桌面纹理有 DDS 文件头、Android 纹理有 KTX 文件头。初建后只改测试副本的外部缓冲：`geometryAfter != geometryBefore`、纹理内容与时间戳相同；无变化再构建时转换器调用数为零。失败的转换不得覆盖上次成功产物。
- [x] 运行专项(`^Renderer[.]ConvertAssets$`)，确认真实转换或增量断言失败。
- [x] 由宿主 CMake 目标 `ForgeAssetPipelineCmd` 编译固定上游三份 `Common_3/Tools/AssetPipeline/src/AssetPipeline*.cpp`，按上游 Win64、Linux 和 Apple 工程列出的单元和库接入 meshoptimizer、纹理、文件系统及链接所需依赖。沿用 `cmake/PanguBuildTool.cmake` 的宿主编译器、BuildRoot、缓存及并发控制约定，移动交叉构建运行宿主程序。增加构建工具命令 `render-asset-inputs --root <Assets> --mesh <key>`，输出外部 buffer URI 解析后的文件依赖；复用固定版本 cgltf 解析，校验输入索引、顶点有限、UV 和范围。将 glTF 声明变更纳入重配置或 Ninja depfile 更新。
- [x] 实现 `pangu_add_render_assets(projectTarget projectRoot projectJson)`。为每份已声明资产生成独立 OUTPUT 和依赖，键保留子目录。执行上游 `-pgltf --input-file <path> --output <dir> --force` 或 `-pt --input-file <path> --output <dir> --out-dds|--out-ktx --force`。Ninja 决定是否执行，`--force` 避免上游仅比较主 glTF 时间戳。每输出独立临时目录，确认退出码与实际容器后发布。同一目标共享工具，不把工具装进游戏包。
- [x] 固定运行时命名为几何 `.bin`、纹理 `.tex`，与上游实际输出一致。测试读取 DDS/KTX 容器头确认目标格式。给 glTF 更换外部 buffer URI，再仅改新 buffer，验证依赖集合已更新。
- [x] 重跑专项，Windows 宿主实际生成两种纹理容器；Linux 原生宿主亦运行一次。提交 `build: 接入 Forge 文件资产转换与增量依赖`。

### 任务 3　开发态、桌面包和 APK 的同一资产解析规则

**文件**　修改 `cmake/PanguProjectRun.cmake`、`cmake/PanguRuntimeDeployment.cmake`、`cmake/DeployProjectGame.cmake.in`、`cmake/PanguProject/{CMakeLists.txt,MobileGameConfig.h.in}`、`Templates/Android/{app/build.gradle.kts,PathStatement.txt}`；修改 `Source/Runtime/ProjectHost/{ProjectLaunch.cpp,ProjectSelection.h,LinkedGame.cpp.in,AndroidGame.cpp,IOSApplication.mm}` 与 `Source/Runtime/Renderer/Public/RendererTypes.h`。新增 `Tests/Renderer/Acceptance/SceneAssetDeployment.cmake`。

- [x] 登记专项(`^Renderer[.]SceneAssetDeployment$`)；断言两个目录下的 `wall.gltf` 映射到不同文件，开发态和搬移包读取同样字节，旧项目无 `assets` 声明仍能运行，删去一条声明后重部署会清理引擎拥有的旧产物。先运行观察缺少资产映射的红灯。
- [x] 任务 1 的声明和任务 2 的输出生成项目专属 `CompiledAssets/`，下设 `Meshes/` 和 `Textures/` 挂载根，各自保留完整逻辑键的相对目录并替换扩展名。包含项目资产根相对路径和种类到产物的映射，桌面通过运行清单、单体与移动端通过生成配置传入 `RendererOpenDesc`（新增可缺省的 `AssetRoot`、`AssetFiles`）。兼容旧清单。开发态选择实际产物目录，发布态只在包内解析，Android 挂接 `RD_MESHES`、`RD_TEXTURES`，使用 APK 内资产读取。iOS 使用移动容器选择。复用 Shader 的按项目、配置、链接模式隔离与清退规则。
- [x] 再运行专项并检查 APK 条目与目标平台容器；对桌面搬移测试，在隔离源目录及原构建产物后解析文件。提交 `build: 部署项目编译资产并传递逻辑路径映射`。

### 任务 4　跨帧常驻场景与有类型的引用

**文件**　新建 `Source/Runtime/Renderer/Public/RenderScene.h`、`Private/RenderSceneStore.{h,cpp}`（后两者相对 Renderer 目录）、`Tests/Renderer/RenderSceneTests.cpp`。修改 `RendererSession.{h,cpp}`（Public/Private）、Renderer 和 Renderer 测试的 CMake 接线。

- [x] 用场景存储和已有假后端建立 `RenderSceneLifetime` 用例。断言 `Update(instance, invalidDesc) → error` 后仍能读取旧变换；移除再创建后旧引用失效；销毁场景 A 对场景 B 的同源资源无影响；仍有实例引用网格/材质或材质引用纹理时释放失败。运行单测(`^PanguRendererTests[.]RenderSceneLifetime[.]`) 得到红灯。
- [x] 定义 `SceneId` 及不可互换的 `MeshId/TextureId/MaterialId/InstanceId`；查找校验所属场景、槽和代数，防止资源复用产生别名。`InstanceDesc{MeshId Mesh, MaterialId Material, MeshTransform World}`，`RenderView{MeshTransform WorldToClip}`。在 session 上实现 `Result<SceneId> CreateScene()`、`Status DestroyScene(SceneId)`、`Result<MaterialId> CreateMaterial(SceneId, TextureId)`、`Result<InstanceId> AddInstance(SceneId, const InstanceDesc&)`、`Status UpdateInstance(SceneId, InstanceId, const InstanceDesc&)`、`Status RemoveInstance(SceneId, InstanceId)` 和网格、纹理、材质各自的 `Status Release(SceneId, Id)` 重载。均遵循现有 `[[nodiscard]]`、`noexcept` 和模块导出规则。逻辑存储寿命覆盖 Open/Close 重开周期，最终运行关闭时统一失效。
- [x] 同一资源由实例共享；验证整个新描述后再替换引用与计数。空场景可绘制背景。重跑单测，提交 `feat: 增加常驻渲染场景与实例寿命管理`。

### 任务 5　按场景加载真实 GPU 资源与打包绘制记录

**文件**　新增 `Private/Backends/ForgeSceneResources.{h,cpp}`、`Private/SceneDrawData.{h,cpp}`（相对 Renderer）、`Tests/Renderer/SceneDrawDataTests.cpp`；扩展 `Private/FrameBackend.h`、`Private/Backends/ForgeBackend.{h,cpp}`、`Tests/Renderer/FakeFrameBackend.h` 及任务 4 的 session/store。

- [x] 运行单测(`^PanguRendererTests[.]SceneDrawData[.]`) 前先添加断言：两实例 × 三个范围得到六条记录、两个实例变换与材质分别正确、共享几何上传一次；不可表示的批次、越界区段、缺产物和中途上传失败都返回错误并释放本次分配。记录数边界测试最大合法值及其后一值。
- [x] 为生产与测试共同增加私有后端操作 `Status LoadMeshResource(MeshId, std::string_view member)`、`Status LoadTextureResource(TextureId, std::string_view member)` 与对应类型的 `void ReleaseResource(Id)`。公开的 key 由场景存储解析为包内 member，后端负责 GPU 持有和诊断。任务 4 通过场景存储直接测试逻辑登记；此处将文件加载成功、逻辑发布和失败回滚接成一项操作。
- [x] 实现 `Result<MeshId> LoadMesh(SceneId, std::string_view key)`、`Result<TextureId> LoadTexture(SceneId, std::string_view key)`。校验并读取同一文件流，使用 Forge 的 ResourceLoader 图形队列更新接口上传，待 GPU 完成且资源有效后发布。文件根及映射来自任务 3。保留 `mDrawArgCount` 条范围、正确的顶点/索引宽度与 UV 布局。逻辑记录保存键和依赖关系。成功替换或销毁时等最后一次 GPU 使用完成才释放对象。
- [x] 定义 `Result<SceneDrawData> BuildSceneDrawData(const RenderSceneStore&, SceneId, const RenderView&)`。一条记录对应当前实例的一个 primitive 范围，含几何偏移、材质索引和实例矩阵。统一几何缓冲或 Forge 分配的 chunk 偏移与 `mStartIndex/mVertexOffset` 只累加一次。从实际 batch ID 位宽、三角形编码、缓冲大小推导界限，在取图前拒绝超限。重跑单测并补真实文件加载到任务 6；提交 `feat: 装载 Forge 场景资源并映射全部绘制范围`。

### 任务 6　TVB 2.0 完整管线与 Windows 第一幅画面

**文件**　新增 `Private/Backends/ForgeVisibilityBuffer2.{h,cpp}`（Renderer）、`Shaders/FSL/TVB2/shaders.list` 与引擎适配 FSL；修改 `Source/ThirdParty/TheForge/{CMakeLists.txt,Apple.cmake}`、`cmake/PanguTriangleShaders.cmake` 及其项目调用点、`Source/Runtime/Application/Public/PanguApplication.h`、`Private/GraphicsApplication.{h,cpp}`（Application）、任务 5 后端。把任务 2 的资产夹具补成真实项目：新增 `Tests/Renderer/SceneProject/{Project.toml,Source/SceneGame/SceneGameModule.h,Source/SceneGame/SceneGameModule.cpp}`，按现有 Project 入口装配；新增 `Tests/Renderer/Acceptance/ScenePresentation.cmake`，扩展 `ObserveWin32.ps1`、`Tests/Renderer/CMakeLists.txt`。

- [x] 登记 `Renderer.ScenePresentation`。夹具用共享几何的前后实例、可区分 UV 的色块纹理、非边缘采样点，断言 `frontOnly=frontTexel, backOnly=backTexel, overlap=frontTexel, outside=clear`。反向加入得到同一组颜色；只移动前实例后，原遮挡处出现后实例，静止实例位置不变。用列主序矩阵、反向深度和 CPU 投影独立推导采样点。运行专项(`^Renderer[.]ScenePresentation$`) 确认缺少正式入口或画面错误。
- [x] 在已有 `GraphicsContext` 上提供与任务 4、5 同签名的公开场景操作（创建/销毁、加载/释放、实例增改删），转发给当前会话。新增 `Result<FrameResult> GraphicsContext::PresentScene(SceneId, const RenderView&, LinearColor)`。转入 session 的同签名方法，继续经过表面同步、撤销仲裁、在途 fence 和已有错误通道。在 `FrameDraw` 增加仅本次调用有效的场景绘制数据；已有绘制方式使用原路径。
- [x] 复用固定版本 TVB 2.0 的 `FilterBatchData` 布局，以公开 `IGraphics` 接口分配批次缓冲和记录过滤调度。Vulkan 映射批次内存要求主机一致性。首版使用单串行队列与单 GPU 工作缓冲。FSL 从样例配套布局与 Shader 集合适配清除、过滤、bin 光栅、深度转换及全屏着色。小三角形直写与 bin 路径、最终取属性均按任务 5 的记录寻址。保证三角形标识一致、各视图可见性数据隔离、64 位原子写入及屏障覆盖完整。按所用布局分配并校验尺寸和偏移，防止样例固定视图步长引起别名。首版范围为不透明场景渲染。
- [x] 在 `cmake/PanguProject/CMakeLists.txt` 沿用 Project FSL 列表选择机制；新夹具的 `Shaders/FSL/retained-scene.list` 引用引擎 TVB2 集合。跟踪嵌套 include 的真实依赖，按实际后端打包完整阶段与根签名。旧项目的原集合仍独立生成。用同一视图先覆盖大三角形，再以小三角形在清晰可取色的区域触发过滤阶段直接写入，核对两条路径的材质、深度一致；连续切换相机无残留，空场景恢复背景。收集一次真实 GPU 捕获或上游可观察标记，确认经过 TVB 过滤、光栅、深度、着色与一次呈现。
- [x] 在 Windows 独立部署目录用两种链接模式运行专项，回归 `Renderer.ProjectShaders`；预期新旧夹具均通过。提交 `feat: 通过可见性缓冲绘制常驻场景`。至此达到首个画面里程碑。

### 任务 7　World 增量同步、场景绘制门控与退休

**文件**　新增 Application 的 `Public/WorldRenderScene.h`、`Private/WorldRenderScene.cpp`、`Tests/ECS/WorldRenderSceneTests.cpp`，修改 `Source/Runtime/Application/CMakeLists.txt`、`Tests/ECS/CMakeLists.txt`、任务 4 的场景存储和任务 6 的夹具。沿用 `WorldAccess.h` 与 Host/Scope 关闭顺序。

- [x] 在 `PanguEcsWorldTests` 登记 `WorldRenderScene` 套件：首次同步包含已有实体；墙更新成功、角色材质无效时，两个视图都拒绝，另一个场景可绘制；删除出错实体并复用其索引后，新代实体不会命中旧实例。运行 `cmake --build --preset windows-fast --target PanguEcsWorldTests`、`ctest --preset windows -R '^PanguEcsWorldTests[.]WorldRenderScene[.]' --no-tests=error --output-on-failure`，确认红灯。
- [x] 在游戏宿主按需接纳 ECS 与 World 桥接登记，保持旧 Game 和 Headless 装配可独立运行。SceneGame 使用现有模块依赖与 `GameEntry` 工厂，取得所属 World 的受保护访问；实现增量同步的引擎代码位于 Application。新增引擎可渲染组件 `WorldMeshInstance{InstanceDesc Value}`，在所属 World 注册。每个 World/场景绑定保留完整 flecs 实体身份（含 generation）到实例 ID 的映射。提供 `Status WorldRenderScene::Sync(ecs::World&, renderer::RendererSession&)`，World 和 session 都通过有效借用传入。同一桥接只针对已绑定的场景；从场景帧入口调用前取得 session，或由宿主持有方在同一线程调用。
- [x] 首轮读取已有实体，后续只向 Renderer 发出变化的实例操作。允许初版在 CPU 扫描并比对；保留成功更新，报告具体实体和资源，标记场景同步不完整。另一个场景不受影响；下一次按最新 World 对账，成功才打开该场景的绘制。为 World Scope 的桥接实例接入停止钩子；在有效 session 访问内执行 `Status WorldRenderScene::Detach(renderer::RendererSession&)`，清退绑定拥有的实例，释放借用后继续关闭。若场景已销毁，只清理本地映射。测试从帧回调之外退休 World，验证清理可完成。裸 flecs 引用和帧级 GraphicsContext 都不跨借用期保存。
- [x] 重跑本套件和 `Renderer.ScenePresentation`；夹具通过真正的 World 路径验证实体创建、变换和删除，同时保留直接操作场景的回归。提交 `feat: 增量同步世界实例并隔离不完整场景`。

### 任务 8　受控重试和 Device Lost 的宿主行为

**文件**　修改 Renderer 的 `Public/{RendererSession,RendererTypes}.h`、`Private/{RendererSession,RenderSceneStore}.cpp`、Forge 后端及场景资源实现；Application 的 `Private/GraphicsApplication.{h,cpp}`、`Source/Runtime/ProjectHost/IOSApplication.mm`、`Tests/Renderer/{FakeFrameBackend.h,SessionTests.cpp,GraphicsApplicationTests.cpp}`。沿用公开 `Status GraphicsContext::ReopenGraphics()`。

- [x] 添加 `SceneRecovery` 套件，通过两个真正跨帧的游戏回调断言：首次重开在第二个资源失败、半成品清退、错误含键和原因；游戏处理该错误返回继续后，下次回调仍到达。连续绘制时 `retryCount` 不变且 `submitCount` 为零。换掉坏资源、释放旧登记并显式重试后，两实例共享几何只恢复一次。另注入 Device Lost，回调即使返回继续宿主也终止运行，提交数停止增长。先运行单测(`^PanguRendererTests[.]SceneRecovery[.]`)。
- [x] 在会话内区分就绪、受控恢复暂停、致命终止。重开使用独立的本次设备资源集合，全部必需资源成功才发布，失败清理已取得项，保留 CPU 逻辑状态。暂停时允许正常维护实例和资源引用，只登记 CPU 数据；显式重试按当前登记集合工作。调整 `GraphicsApplication::Frame/Present/Reopen` 对粘滞 `FrameFailure` 的处理，仅允许回调处理受控恢复错误后继续；保留旧入口对其他失败和主动退出的语义。真正可观察的 Device Lost 锁定终止状态，向宿主携带已有原生诊断。遵守固定 Forge 可观察面，不伪造驱动错误或强制真机 TDR。
- [x] 重跑单测、既有 Session 与 GraphicsApplication 回归；扩充 Windows 场景验收，分别覆盖 resize（几何免重传）、新设备恢复一次和两个视图画面。提交 `feat: 区分场景资源显式恢复与致命设备丢失`。

### 任务 9　三平台交付、GPU 耗时与收尾

**文件**　修改 `Tests/Renderer/Acceptance/{ScenePresentation.cmake,ObserveWin32.ps1,ObserveWayland.py}`、`Tests/Renderer/PresentationCheck/Observe.ps1`、场景夹具、`Tests/Renderer/README.md` 和本计划。扩展既有 Apple 链接检查 `Tests/Renderer/Acceptance/CheckTriangleLink.cmake` 与 `Tests/Toolchain/TheForge/RendererLink.cpp` 到新入口。

- [x] 使同一夹具在 Windows/Linux 观察两个独占区域、重叠处、背景和 UV 色块，Android 在第一代窗口呈现后撤销并重新挂接 Surface，第二代复用原资源和实例引用再采样。为错画、无图和采样器收到了其他窗口分别验证观察器会失败。每个目标用稳定帧上 GPU 时间戳记录可见性阶段与整帧，保存分辨率、设备、驱动、画质、样本数及耗时。沿用上游公开查询/计时接口，明确完整 GPU 帧计时起止；CPU 墙钟不作 GPU 帧时间。
- [x] Windows 和 Linux 分别使用 `windows-tests`、`linux-tests`，配置 `-DPANGU_TARGET_KIND=Game -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`，在 Modular 和 Monolithic 分别运行专项(`^Renderer[.](ScenePresentation|ProjectShaders)$`)。Linux 经 `ssh -o BatchMode=yes moozen-ubuntu` 从 `/home/moozen/WindowsGit/PanguEngine` 在实际 GPU 和嵌套 Wayland 输出上取色。[桌面验收命令](../../../Tests/Renderer/README.md)
- [x] Windows 从仓库根使用 Gradle 构建两种探针 APK，本次由用户在手机上手动安装并核对哈希。自动安装入口为 `Templates/Android/gradlew.bat -p Templates/Android :app:installAgdkDebug "-PpanguProject=<场景夹具绝对路径>" -PpanguLinkMode=Monolithic -PpanguPresentationProbe=true`；用新增的观察器场景值 `retained-scene` 运行 `Tests/Renderer/PresentationCheck/Observe.ps1 -ProjectPackage <APK元数据中的applicationId> -Scene retained-scene -LogPath <该模式构建根下的日志>`。再对 Modular 运行同样验证。包内资源、画面、窗口恢复和正常退出均须有结果，保留原 OriginGame 四场景验收。
- [x] Apple 经 `ssh -o BatchMode=yes moozen-macos` 在 `/Users/moozen/WindowsGit/PanguEngine` 使用 `macos-tests`、`ios-arm64`，macOS 通过 `Renderer.RetainedSceneLink`，iOS 构建通过 `PanguForgeLinkCheck`。原生链接、Metal Shader 编译与设备呈现的证据层级见下表。
- [x] 对变更的自有 C++ 做定向 clang-format，使用真实目标编译数据库做 clang-tidy，验证 CMake 接线。运行既有三角形和网格 Shader、ECS 关闭、项目部署与构建预置回归，记录关键提交、实际矩阵和耗时。提交 `test: 验收三平台常驻场景与资源恢复`。
- [x] 平台呈现与终审修复结论已归档。确认 Windows、Ubuntu、macOS 无运行任务依赖后，已清理本计划临时工作区；正式测试与各平台构建根下的验收证据保留。

## 执行记录

| 已完成任务 | 关键提交 | 已核验结果 |
| --- | --- | --- |
| 1 项目声明 | `1fc1b9b` 至 `8b7f6a1` | Windows、Linux、macOS 的 Manifest 专项通过，覆盖旧清单、同名不同目录、越界、输出冲突和合法 UTF-8 名称。 |
| 2 宿主转换 | `87d8a13`、`e4a9911` | 完整 Renderer.ConvertAssets 在 Windows、Ubuntu、macOS 分别用时 45.05、42.46、257.14 秒。覆盖外部缓冲增量重建、无变化零转换及失败保留旧产物。 |
| 3 部署与逻辑映射 | `ff29e04`、`85b34c9`、`214ffff`、`c150251` | Windows 与 Ubuntu 已验证可搬移部署。Android APK 与 iOS ARM64 应用包的实际文件头已核对。目标冲突保留上次发布的资产和清单，Android 双向大小写改名已验收。同一批转换产物在开发目录和包内字节一致。 |
| 4 场景与引用寿命 | `e4d67b9` | Windows Renderer 28/28，Ubuntu 场景寿命 7/7。覆盖引用代数、跨场景隔离、拒绝释放使用中的资源和失败更新保留原值。 |
| 5 文件资源与绘制记录 | `42c3deb` 至 `dae8f73`，上游接线修订 `e0fa2d4` | 去除功能补丁后，Windows、Ubuntu、macOS Renderer 分别通过 37/37、36/36、34/34。Ubuntu 再次验证宿主转换及外部缓冲增量构建。引擎按 Forge 能返回的错误清理自己已取得的资源。 |
| 6 Windows TVB 2.0 画面 | `41f0b89`、`3c8bdc7`、`e0fa2d4`、`2ea0ccf` | RX 580 2048SP 的 Modular 和 Monolithic 独立包用两种实例加入顺序验证遮挡、移动、相机、小三角、空场景和旧入口。ScenePresentation 377.82 秒，ProjectShaders 293.05 秒。D3D12 时间戳池修订后 Renderer/Host 40/40。Ubuntu Modular 的六段取色通过，101 次呈现请求，零跳过、零失败。 |
| 7 World 增量同步与退休 | `351ac2b`、`98473ae` | Windows ECS 与 Renderer 46/46，另通过 Headless 和四组 D3D12 场景画面（404.52 秒，零跳过）。Ubuntu ECS 8/8。跨场景同槽资源诊断修订后，Windows 桥接专项 5/5。Android 两种 APK 与 iOS Modular 项目完成链接。 |
| 8 恢复与致命设备错误 | `5abbaf7`、`c43b780`、`bbc81c7` | Windows 真实帧回调验证恢复失败、暂停期间零提交、替换资源后显式重试和 Device Lost 终止。最终 SceneRecovery 6/6，覆盖单帧错误优先级、退役或关闭等待期间丢失设备并保留首个原生诊断。D3D12 双模式、双顺序的画面专项用时 312.79 秒；健康设备 resize 和重开后，三份网格的累计上传次数均依次为 1、1、2。最终 Modular 定向复验 121 次呈现、零失败。设备丢失覆盖来自故障注入。 |

CMake/Ninja 无法将含分号的声明作为一个独立输出，清单验证会报告字段和原值。不平衡方括号也会得到诊断，配对方括号已通过部署验证。共用同一挂载根的等价目录必须统一拼写，以保证包可搬移。不同转换批次的 GeometryTF 哈希可能不同。

### 任务 9　验收矩阵

实现提交为 `a11426d`，计时与验收入口修订为 `c3b3150`。下表的正式桌面、移动打包和 Apple 链接结果锁定在 `c3b3150`。`ScenePresentation` 按链接模式部署，`ProjectShaders` 沿用共享 Modular 项目宿主。桌面两种顺序都验证两个实例独占区、重叠区 UV、背景、resize、视图切换和设备重开。空图、错画和采样窗口身份不符均被拒绝。桌面几何登记在初始、resize 后、设备重开后累计各上传 1、1、2 次。

| 平台与链接模式 | 验证层级 | 结果 |
| --- | --- | --- |
| Windows D3D12 Modular | 实际设备呈现 | `ProjectShaders` 221.06 秒、`ScenePresentation` 158.80 秒，2/2。正逆序分别发出 192、187 次呈现请求，零跳帧，退出码 0。 |
| Windows D3D12 Monolithic | 实际设备呈现 | `ProjectShaders` 262.78 秒、`ScenePresentation` 165.22 秒，2/2。正逆序分别发出 195、191 次呈现请求，零跳帧，退出码 0。 |
| Linux Vulkan Modular | Ubuntu 真机和嵌套 Wayland 输出 | `ProjectShaders` 195.85 秒、`ScenePresentation` 231.12 秒，2/2。 |
| Linux Vulkan Monolithic | Ubuntu 真机和嵌套 Wayland 输出 | `ProjectShaders` 151.58 秒、`ScenePresentation` 236.45 秒，2/2。 |
| Android Vulkan Modular | Xiaomi 23127PN0CC 真机，Android 16 | 常驻场景两代 Surface 取色、资源复用、60 帧 GPU 计时与宿主正常退出通过。OriginGame 四场景均通过。 |
| Android Vulkan Monolithic | Xiaomi 23127PN0CC 真机，Android 16 | 常驻场景两代 Surface 取色、资源复用、60 帧 GPU 计时与宿主正常退出通过。OriginGame 四场景均通过。 |
| macOS Metal Modular | 原生最终链接与 MSL 源码生成 | `Renderer.RetainedSceneLink` 1/1，639.29 秒。固定 FSL 生成七个 MSL 文件。宿主 `xcrun` 缺少 `metal`，AIR、metallib 与设备呈现待验。 |
| iOS Metal ARM64 | 原生最终链接与 MSL 源码生成 | `PanguForgeLinkCheck` 最终链接。固定 FSL 生成七个 MSL 文件。宿主 `xcrun` 缺少 `metal`，AIR、metallib 与设备呈现待验。 |

各行取初始稳定场景的 60 个 GPU 样本均值，预热 16 帧，统一使用 TVB2-1x。可见性覆盖清理、过滤、分箱、光栅和深度转换。整帧从交换链转为绘制目标前到转回 Present 状态后，覆盖着色与绘制相关的图形队列命令和屏障。计时查询的重置及解析、加载器传输队列、取图等待和 Present 位于区间之外。

| 平台与链接模式 | 设备、驱动 | 分辨率与频率 | 正序可见性 / 整帧（ms） | 逆序可见性 / 整帧（ms） |
| --- | --- | --- | --- | --- |
| Windows Modular | AMD Radeon RX 580 2048SP，31.0.12029.10015 | 698×424，25 MHz | 0.132117 / 0.211584 | 0.093595 / 0.139616 |
| Windows Monolithic | AMD Radeon RX 580 2048SP，31.0.12029.10015 | 698×424，25 MHz | 0.316123 / 0.382656 | 0.167195 / 0.282931 |
| Linux Modular | NVIDIA GTX 1050 Ti，580.196.7.0 | 720×480，1 GHz | 0.135561 / 0.198597 | 0.136465 / 0.199239 |
| Linux Monolithic | NVIDIA GTX 1050 Ti，580.196.7.0 | 720×480，1 GHz | 0.135752 / 0.199132 | 0.136115 / 0.199111 |

Windows 的既有 ECS、资产部署、网格 Shader 与构建预置共 15/15，约 349 秒。定向 clang-format 和 Git 空白检查通过。clang-tidy 使用真实目标的编译数据库，保留 Forge 位掩码及宏、旧夹具包含关系和条件编译路径提示。

复审修订 `56d224f` 在 Windows 和 Linux 的 Modular、Monolithic 分别重跑 `ScenePresentation`，四组均通过。两种桌面观察器实际从第二个测试窗口取得同色画面，并在该窗口退休后取得无图结果。两种结果与错画都被正式匹配逻辑拒绝。新增计时门禁检查可见性两个端点嵌套于整帧，并在场景、绘制数据版本、相机、清屏色或尺寸变化时重新开始未完成的采样批次。Windows 定向回归 20/20，Linux 场景绘制数据 6/6。

Android 的两个 `56d224f` 探针 APK 均核对了 Manifest、DEX 和场景资源。观察器解析已安装包的启动 Activity，接收该 Activity 用 PixelCopy 从自身 Surface 拷贝的图像，通过请求、PID、Surface 代次和 PNG 尺寸验证归属，另核对 SurfaceFlinger 实际呈现。主机用构造的采集数据验证归属和像素门禁。Apple 复验通过 iOS ARM64 最终链接及 macOS 场景绘制数据专项。

### 跨任务终审（2026-12-12）

`0c9c781` 区分终结 `Close()` 和受控 `Reopen()` 的场景寿命，前者使旧引用失效，后者继续恢复原场景。宿主转换在生成依赖前报告 CMake 列表无法表示的外部缓冲路径，配对方括号仍可用于两份独立依赖。Win32 观察器为第二个窗口分配独立工作目录，手工复跑时也能取得对照画面。

Windows 的会话、恢复和 World 定向回归 37/37，资产转换 1/1，D3D12 Monolithic 实际双顺序画面 1/1（206.57 秒）。Ubuntu Renderer 39/39、World 桥接 5/5、资产转换 1/1。macOS Renderer 37/37、资产转换 1/1。iOS ARM64 最终链接通过。两种 ARM64 验收 APK 的启动 Activity、DEX 中的 PixelCopy、两份几何、两份 KTX 与七个 TVB 阶段均已复核。Modular APK SHA-256 为 `ef09e3c06f5a5290ff085ae9beee7199ad317689a05b3758dbb62c2675fab2d6`，Monolithic 为 `e720fb4e56f736d31bc30f2dd83100ea96dd9035dab970a6f2cb95e5c95bc87b`。

**已关闭的构建缺陷**　旧实现的 `OUTPUT_STRIP_TRAILING_WHITESPACE` 会裁掉最后一个外部缓冲文件名的尾空格。`94b1b14` 改为按工具输出的记录结束符分隔路径。Ubuntu/ext4 回归同时放置 `coords.bin` 和 `coords.bin `，确认 URI `coords.bin%20` 只依赖后者，修改前者不会触发几何重建。

### Android Vulkan 真机（2026-12-12）

从手机端复算两个已安装 APK 的 SHA-256 确认链接模式。使用提交 `0c9c781` 的常驻场景验收包与同一分支的 OriginGame 探针包，在 Xiaomi 23127PN0CC、Android 16、Adreno 750（驱动 512.762.1）上运行正式观察器。下表的 GPU 均值统一取第一代 Surface 在 1200×2670、TVB2-1x 下的 60 个有效帧。

| 链接模式 | 常驻场景及 OriginGame | 两代 Surface 的前实例、后实例、重叠、背景（RGB8） | 可见性 / 整帧（ms） |
| --- | --- | --- | --- |
| Modular | 5/5 | 两代均为 `E82D1C 36D28F FFB433 000000` | 7.172719 / 11.182592 |
| Monolithic | 5/5 | 两代均为 `E82D1C 36D28F FFB433 000000` | 6.185936 / 8.954890 |

Modular 和 Monolithic 的常驻场景分别运行在进程 21469、28355。每个进程的两次 PixelCopy 均来自该进程第 1、2 代 Surface，SurfaceFlinger 分别记录两代窗口的呈现。两种模式都是首次上传三项网格，重挂后计数保持为三，最终依次观察到 `activity-destroyed` 和 `host-closed`。OriginGame 的 `clear`、`triangle`、`indexed-mesh` 和 `mesh-transform` 在两种模式下也均通过两代窗口观察。

原始运行日志、PixelCopy 截图、取色与 SurfaceFlinger 记录分别位于 `Build/Android/Tests/RetainedSceneDevice/20261212091416/Modular/` 和 `Build/Android/Tests/RetainedSceneDevice/20261212094018/Monolithic/`。

**验收状态**　Windows D3D12、Linux Vulkan 和 Android Vulkan 均已完成两种链接模式的实际呈现验收。Apple 的 AIR、metallib 和设备呈现仍待具备相应环境后验证。Linux 尾空格依赖问题已在后续修复中关闭。

规格验收第 1 项对应任务 5、6，第 2 项对应任务 6、7，第 3 项对应任务 4、8，第 4 项对应任务 1–3、6，第 5 项对应任务 4、7、8，第 6 项对应任务 9。任务 6 的 Windows 画面是继续平台验收的输入。

### OriginGame 场景归属修订

可运行常驻场景、资产与 Shader 选择现已归入 `Projects/OriginGame`，从桌面包与 Android APK 的 `retained-scene` 入口运行。正式呈现测试复用该项目的游戏模块，两轮运行通过工作目录标记控制 World 实例的正逆加入顺序。以上较早的验收结果和 APK 哈希记录当时的独立常驻场景包及四场景 OriginGame 包。当前五场景命令见 [Renderer 平台呈现验收](../../../Tests/Renderer/README.md)。

统一项目的验证覆盖默认入口、`clear`、`triangle`、`indexed-mesh`、`mesh-transform` 和 `retained-scene`。后者在同一个包中按正逆两种顺序加入实例。Windows 在 `1a424cf` 上通过 Modular 四个专项和 Monolithic `Renderer.ScenePresentation`；最终实现 `74fbe19` 又通过 Windows Monolithic 增量部署、默认及常驻正逆序实绘，呈现请求分别为 123、228、225 次，均无跳帧。Ubuntu Vulkan 的单包 `Renderer.ScenePresentation` 在 `74fbe19` 上分别通过 Modular（200.76 秒）和 Monolithic（195.63 秒），旧场景 Shader、资产转换与部署回归也通过。macOS 上已原生链接 `libPanguGame-OriginGame.dylib`。

Android 两种五场景 APK 均来自 `Projects/OriginGame`，包名为 `org.panguengine.origingame`。在 `74fbe19` 的两个包内分别核对了 3 个旧场景着色阶段、7 个 TVB 阶段、2 份 GeometryTF 和 2 份 KTX。Modular SHA-256 为 `9303b8ebd0e111b857f24b301b06e1cdc43304fa8e3b185453b12dcbcd85b341`，Monolithic 为 `ec51bd08477abf7a52d01a409045eb870c62e1dea0e3ff48b8dca0ec1bf3f237`。这一版记录覆盖构建与包内容。下节记录修复后统一 APK 的五场景真机复验。

### 整分支双轴评审修复与最终验收

- `94b1b14` 的宿主转换只暂存受支持的三角形，保留原有顺序与几何数据。混合拓扑回归读取两个实际绘制范围、索引、位置和 UV。全无受支持图元时报资产名，三角形数据无效时保留上次成功产物。Windows、Ubuntu 和 macOS 的转换专项均通过。
- `a2596d5` 在场景命令 fence 返回后、资源准备前检查设备。受控用例验证在等待期间丢失设备后，准备、取图和提交次数都为零，调用方得到原生错误。局部三角 ID 依据单个绘制范围检查 22 位边界，全局索引与过滤缓冲另行检查。首次加载和恢复在各自请求边界报告逻辑键、部署成员和原因；网格与纹理共用失败回滚。
- `4e02b2d` 在 World 借用期内直接遍历单组件，保留停用实体、不可查询实体和组件开关的过滤语义。Windows 原生目标的符号核对显示该路径调用 `ecs_each_id`、`ecs_each_next`，没有构建 flecs 查询。
- `5d24633` 通过同一个 World 实体移动前景并把材质从 brick 改为 tile。在原视图和平移视图中均区分前景独占区、前后重叠区和静止后景。删除前景后，两个视图的前景独占点都回到黑色，重叠点都显露后景 `#1E5BDE`。
- `9575386` 的设备能力及缓冲限额诊断包含后端、首个缺项或超限的缓冲、所需与实际数值。实际生产判断的定向测试覆盖等于阈值、超出阈值、8 字节对齐和 4 GiB 数值。复审确认本轮发现已关闭。Device Lost 由受控后端注入，真机复验使用健康设备。

最终提交 `9575386` 的 Windows D3D12 `Renderer.ScenePresentation` 在 Modular / Monolithic 分别通过（153.30 / 129.97 秒）。Ubuntu Vulkan 同一专项分别通过（211.41 / 526.04 秒）。每次均在同一个 OriginGame 部署包中运行默认入口及五个显式场景，常驻场景覆盖两个实例加入顺序。macOS 完成相关模块编译与测试，iOS ARM64 的 `PanguForgeLinkCheck` 完成最终链接。固定 The Forge 的 gitlink 和补丁目录与 `main` 一致。

Android 由用户手动安装。每种链接模式的五个场景共用一个 `org.panguengine.origingame` 包，运行前从手机端复算 SHA-256。Xiaomi 23127PN0CC、Android 16、Adreno 750（驱动 512.762.1）、1200×2670、TVB2-1x，每组 60 个稳定帧，GPU 时间戳频率 19200000.469 Hz。

| 链接模式 | 真机用例 | 第一代可见性 / 整帧（ms） | 第二代可见性 / 整帧（ms） | 已安装 APK 的 SHA-256 |
| --- | ---: | ---: | ---: | --- |
| Modular | 5/5 | 7.358460 / 10.502028 | 6.533143 / 9.507321 | `bf01e68a741b1dfe10300ebd5038ec494e1c66746fc9a1ccbaad06ec422297cf` |
| Monolithic | 5/5 | 8.224458 / 12.538132 | 6.752074 / 9.705340 | `dcd3850e1068c9d1d445aa9f95430870edc4cd26986a26805fd86802da726fa0` |

两种模式下，常驻场景的两代 Surface 均由同一进程通过 PixelCopy 取色，SurfaceFlinger 分别记录了呈现。前实例、后实例、重叠区和背景的 RGB8 均为 `E82D1C 36D28F FFB433 000000`。网格只在首次上传三项，重挂后计数仍为三，最终收到 `activity-destroyed` 和 `host-closed`。清屏、三角形、索引网格、网格变换也分别通过了两代窗口检查。原始日志、截图、取色和 Surface 归属记录保存在 `Build/Android/Tests/RetainedSceneReview-9575386/{Modular,Monolithic}-Device/`，Windows 正式 CTest 日志在 `Build/Windows/Tests/RetainedSceneReview-9575386/`。

本轮定向验证还包括 Windows Renderer 52/52、真实 D3D12 宿主 2/2、ECS 10/10，Ubuntu Renderer 45/45、ECS 10/10。Windows、Linux 和 macOS 的能力限额回归均保留原错误类型。自有 C++ 已按仓库配置检查格式并基于真实目标编译数据库执行定向 clang-tidy，保留第三方宏、公共聚合头和旧夹具的既有提示。
