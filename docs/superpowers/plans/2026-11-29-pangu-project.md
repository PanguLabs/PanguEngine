# PanguProject 实施计划

> **执行方式**　逐项使用 `superpowers:subagent-driven-development` 或 `superpowers:executing-plans`。任务 1–11 的实施与五平台验收已完成。

> 任务与首轮矩阵保留当时的布局和构建入口。当前宿主源码位于 [Source/Runtime/ProjectHost](../../../Source/Runtime/ProjectHost/)。现行桌面 Modular 入口及结果见[桌面共享构建迁移验收](#桌面共享构建迁移验收)。

**目标**　让一个 Engine 配置能构建多个 Native Project，让一个独立游戏能按用途选择构建入口，并用真实游戏验证加载、渲染和交付。

**架构**　PanguBuildTool 解析项目、校验归属并向 CMake 提供配置数据。每张 Ninja 图只选择一种用途与链接模式，每个 Target 携带自己的输出归属。宿主根据所选项目的装配结果启动业务，模块、资源和部署清单都有明确所有者。

**技术栈**　C++23、Clang、CMake 4.0+、单配置 Ninja、toml++、nlohmann/json、CTest、The Forge v1.63、Android Gradle/NativeActivity。

**规格**　[PanguProject、宿主目标与构建树](../specs/2026-11-28-pangu-project-design.md)，计划基线 `29e1401`。命令名、文件名和接口是实施选型；两个仓库的交付分界见任务 11。

## 全局约束

- 源码目录沿用 `Source/`。Engine 与 Project 公共目录为 `Assets/`、`Build/`、`Config/`、`Plugins/`、`Shaders/`、`Source/`、`Tests/`。`Project.toml` 定义项目；游戏模块必填，编辑器模块可选。
- Windows、macOS、Linux 默认 Editor + Modular；Android、iOS 默认 Game + Monolithic。显式支持 Game + Modular；首版拒绝 Editor + Monolithic 和移动 Editor。保留独立测试夹具、引擎测试开关及已有平台工具链校验。
- Windows/Android 使用各自所有者的 `Build/Windows`、`Build/Android`。Linux/macOS/iOS 的 Engine 为 `~/PanguEngineBuild/<Platform>`，项目为 `~/PanguProjectBuild/<ProjectName>/<Platform>`，包括对象、生成代码和最终产物。Linux 在 ext4、Mac 在 APFS 上构建，共享盘供读取源码。
- 内部项目为 `Projects/OriginGame`、`Projects/X1Game`、`Projects/X2Game`。外部验收仓库为 `../PanguProjects/RpgGame`。首轮验收中，外部单体 Game 从项目顶层接入，外部 Modular 从 Engine 顶层一次选择一个项目。引擎在干净、提交锁匹配的源码上做正式验收。
- 复用一 Module 一真实库、原生 Query、Scope 借用与部署机制。`Pangu::` 仅用于正式 Runtime Module。宿主前缀只用于 Project 动态模块，输出名不带平台名。
- 每个 C++ 改动按[仓库 C++ 规范](../../../wiki/foundation/cpp-guidelines.md)对变更文件执行 clang-format、使用实际编译数据库执行 clang-tidy。新改 CMakeLists 使用 4.0 并核验目标工具链。[测试维护规范](../../../Tests/README.md)适用于新增、迁移和淘汰。可变夹具只改测试工作目录。实施日志放在 `.superpowers/sdd/pangu-project/`，按仓库规定收尾。

## Review Focus

| 额外容易漏掉的条件 | 可观察结果 | 归属 |
| --- | --- | --- |
| TOML 中不同拼写在 Windows 输出到同一目标或路径 | 配置拒绝并列出双方来源；在 Linux 上运行相同夹具也能查出可移植性冲突 | 1 |
| 另一工作区的同名 Project 已占用本地输出目录 | 配置失败，原所有者的文件内容和时间戳不变 | 2 |
| 同一可见插件提供两个模块，仅 Editor 选中一个 | 未选模块不会随插件的另一个模块进入宿主清单或包 | 4 |
| 游戏开始成功但首个业务帧失败 | 在业务代码仍可调用时结束一次，释放借用，宿主能完成关闭 | 6 |
| 删除 A 的必需着色器，B 与公共宿主目录仍有同名文件 | 绘制 A 报告 A、后端和相对路径；不从其他目录补齐 | 8 |

## 文件与执行约定

| 责任 | 主要位置 |
| --- | --- |
| 配置期解析、路径与所有权 | `BuildTools/PanguBuildTool/Private/`、`cmake/PanguBuildLayout.cmake`、新增 `cmake/PanguProjects.cmake` |
| 目标、插件、Query/Catalog、部署 | 根 `CMakeLists.txt`、`cmake/FindPanguEngine.cmake`、`cmake/PanguPlugins.cmake`、`cmake/PanguMeta.cmake`、`cmake/PanguRuntimeDeployment.cmake` |
| 宿主和游戏协议 | `Source/Runtime/Application/`、`Source/Runtime/EngineHost/`、`Source/Runtime/Renderer/`；新增 `Source/Programs/ProjectHost/` 放通用可执行入口 |
| 项目与平台交付 | `Projects/`、新增 `Templates/PanguProject/` 和 `Templates/Android/`、独立 RpgGame 仓库 |
| 正式验证 | `Tests/BuildTools/PanguBuildTool/`、`Tests/BuildSystem/ProjectIntegration/`、`Tests/Renderer/` 与现有各平台观察器 |

下文的 `Check <name>` 是计划中定向验证的简写。在 Windows 仓库根执行 `cmake --preset windows`，然后执行 `ctest --preset windows -R "^ProjectIntegration[.]<name>$" --output-on-failure --no-tests=error`，把 `<name>` 替换为任务中的字面名称。新增 CTest 在 `Tests/BuildSystem/PluginIntegration/CMakeLists.txt` 按现有 `_pangu_register_source_plugin_test` 模式接入，脚本放在 `Tests/BuildSystem/ProjectIntegration/`；沿用 `ProjectTestHelpers.cmake` 的嵌套构建、隔离工作目录与串行锁。嵌套测试负责构建自己的目标。步骤中的 `assert(...)` 表示应写入正式测试的观察断言，宿主退出码、清单、编译数据库、Ninja 目标或像素均取自实际运行结果。红灯要来自指定断言或缺失接口，空测试选择不算红灯。每次提交仅暂存本任务涉及的文件。

在修改中的工作区跑定向嵌套测试时，可显式设置已有的 `PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=ON` 并记录。每项提交后以 OFF 重跑涉及修订锁的正例。任务 7 的锁不匹配负例始终关闭 override。平台 preset 定义的 `binaryDir` 随任务 2 调整，测试从 preset 或 CMake 缓存取实际位置。

## 任务 1 · 项目清单与发现

**文件**　新增 `BuildTools/PanguBuildTool/Private/ProjectManifest.{h,cpp}`、`Tests/BuildSystem/ProjectIntegration/ManifestTests.cmake`；修改工具的 `Private/Main.cpp`、`CMakeLists.txt` 及测试接线。

**接口**　新增宿主 CLI `PanguBuildTool projects --engine-root <dir> [--project <dir-or-toml>]`。成功返回 0，stdout 为 UTF-8 JSON 数组；每项含 `root/name/game/editor/plugins`，缺省 editor 为 null，缺省用途的插件列表为空。解析失败非零，stderr 指出来源。复用现有 toml++、JSON、`PathEncoding.h`。

- [x] 写 `ProjectIntegration.Manifest`。内部目录含 Origin、无清单目录与 X1；断言 `names == ["OriginGame","X1Game"]`，仅显式选外部时结果只有 RpgGame。覆盖缺 game、缺模块目录、路径分隔符、大小写碰撞，以及规格中的 TOML 插件示例。
- [x] 运行 `Check Manifest`，确认当前 CLI 不识别 projects。
- [x] 实现直接子目录发现、固定顺序、TOML 类型与安全路径分量校验。先收集全部声明再检查重复，诊断同时含双方路径；解析插件请求，归属留给任务 4。
- [x] 重跑 `Check Manifest`，预期 1/1 通过；原有 `discover` 和 `layout` 子命令继续通过既有测试。
- [x] 提交 `feat: 增加项目清单解析与发现`。

## 任务 2 · 用途、构建上下文与物理输出根

**文件**　修改 `BuildTools/PanguBuildTool/Private/BuildLayout.{h,cpp}`、`Main.cpp`、`cmake/PanguBuildLayout.cmake`、五个平台的 `cmake/Platform/<Platform>/CMakePresets.json`、`cmake/PanguMeta.cmake`；新增 `ProjectLayoutTests.cmake`（以下省略的测试脚本目录均为 `Tests/BuildSystem/ProjectIntegration/`）。

**接口**　引入 `PANGU_TARGET_KIND=Game|Editor`，沿用 `PANGU_LINK_MODE`。CMake 提供 `pangu_add_project_directory(SOURCE_DIR <path> BUILD_ROOT <absolute> NAME <project>)`；子目录和延迟 Meta/部署任务从目标属性取得项目根、输出根，兼容原独立 MyGame 入口。保留 `Pangu::`、原有测试 preset 入口和旧独立夹具的单上下文行为。

- [x] 写 `ProjectIntegration.Layout`，断言两个目标在各自平台根产生真实对象与 Meta 输出、只有一张顶层 Ninja 图。重复使用不同源码的同名输出根时，断言 `hashBefore == hashAfter`。同时验证默认用途、显式 Game 两模式及拒绝组合。
- [x] 运行 `Check Layout`，确认单全局 `PANGU_LAYOUT_PROJECT_BUILD` 无法满足两个 owner。
- [x] 在平台根之下隔离用途/模式/配置及 Native 与单外部上下文；用现有显式 binary dir 的 `add_subdirectory` 接入各 owner。保留图级锁并在写产物前校验源码所有者。Engine Target 的 Meta 请求只依赖自身配置，项目 Catalog 按所属宿主生成。给 Windows/Linux/macOS 增加 `<平台>-game-monolithic`、`<平台>-game-modular` 对应 configure/build/test preset；短名默认 Editor，移动短名保留 `android-arm64`、`ios-arm64`。
- [x] 运行 `Check Layout`，再运行现有 BuildLayout/ProjectSwitch 定向回归；在实际平台核对文件位置见任务 11。更新 `wiki/foundation/build-system.md` 和 `wiki/core/reflection-meta.md` 对“当前 Project”的适用范围。
- [x] 提交 `feat: 按宿主用途和项目归属隔离构建输出`。

## 任务 3 · Native 项目目标与源码约定

**文件**　新增 `cmake/PanguProjects.cmake`，在根 `CMakeLists.txt` 引擎目标声明后接入；创建 X1Game、X2Game、OriginGame 的 `Project.toml`、`Source/<模块名>/<模块名>Module.{h,cpp}`（Origin 同时含 OriginEditor）；新增 `NativeTargetsTests.cmake`。先用最小模块，Origin 渲染内容在任务 8 接入。

**接口**　`pangu_add_projects(ENGINE_ROOT <dir> [PROJECT <path>])` 消费任务 1、2；项目可选加载 `cmake/PanguProject/Project.cmake`。配置创建每个项目的 `<Project>ForGame` 或 `<Project>ForEditor` 目标，以及对应该用途的引擎聚合目标 `PanguGame` 或 `PanguEditor`。通用可执行文件使用独立真实目标和 `OUTPUT_NAME`，避免“构建单项目→公共宿主→全部项目”的环。

- [x] 写 `ProjectIntegration.NativeTargets`，先断言默认构建包含全部项目的用途模块，单项目构建不编译邻居。在临时 X2 的 `.cpp` 注入编译错误，断言总目标失败但 `OriginGameForEditor` 仍成功。新增实现文件后下一次 build 检查新对象。
- [x] 运行 `Check NativeTargets`，预期缺少用途和项目目标。
- [x] 建立项目目录作用域；以 `Source/<模块名>/` 下的 `.cpp` 为输入，用原生 CMake 配置依赖追踪文件增删。实际模块目标采用项目限定名称，输出名按 spec。模板沿用源码显式分配的 128 位 ID 与 Query，将约定的头、符号传给现有 `pangu_export_module_query`；例如 X1Game 模块头中定义 `pg::project::X1Game::kModuleId` 和 `QueryModule`，ID 一次生成并入库。此处是免手写 CMake 的接线选择。
- [x] 重跑 `Check NativeTargets`，验证两种桌面用途均有独立可选目标。先验证模块及目标边界，公共可执行文件在任务 5 接入同一组聚合目标。
- [x] 提交 `feat: 接入同树原生游戏项目目标`。

## 任务 4 · 项目插件的显式消费

**文件**　修改 `cmake/PanguPlugins.cmake`、`PanguProjects.cmake`、`PanguMeta.cmake`；新增 `Projects/X1Game/Plugins/Inspector/{Plugin.toml,CMakeLists.txt}` 和插件模块源码、`ProjectPluginsTests.cmake`。在 X1Game 清单中加入 spec 示例。

**接口**　`pangu_resolve_project_plugins(OUT <var> PROJECT <name> KIND <Game|Editor>)` 返回该项目该用途显式选择的模块 Target 列表；在插件 CMake 所属目录采集模块目标与逻辑名及来源，用 `plugin.id` 校验 owner。共享插件 Target 声明一次；原生依赖仍由提供者定义。

- [x] 写 `ProjectIntegration.ProjectPlugins`，断言 `editor[X1] == {X1Inspector}`、`editor[X2] == game[X1] == {}`。夹具插件同时提供另一个模块，验证它未被选择；改到 game 后核对静态 Catalog。分别请求不可见 ID、缺失模块、其他插件的模块。
- [x] 运行 `Check ProjectPlugins`，预期图级启用无法区分 X1 与 X2。
- [x] 复用工具的插件发现与既有双根校验，Engine 只扫描一次。按项目和用途解析声明，生成显式目标依赖、静态 Query 列表或动态候选数据；报错带项目、用途、ID、模块名。原 `PANGU_ENABLED_PLUGINS` 消费夹具继续可运行。
- [x] 重跑 `Check ProjectPlugins` 与现有 `ProjectIntegration.PluginTestOwnership`；实际动态激活在任务 5 复验。
- [x] 提交 `feat: 按项目与用途选择插件模块`。

## 任务 5 · 通用宿主、项目清单与 Editor 加载

**文件**　新增 `Source/Programs/ProjectHost/{CMakeLists.txt,Main.cpp,ProjectLaunch.h,ProjectLaunch.cpp}` 和 `EditorActivationTests.cmake`；修改 `cmake/PanguProjects.cmake`、`PanguRuntimeDeployment.cmake`、OriginEditor 模块。

**接口**　通用程序 `PanguEditor [--project <Project.toml>]`、`PanguGame [--project <Project.toml>] [--scene <name>]`。新增按项目、用途、配置生成的 `Project.run.json`，约定键为 `project/gameModuleId/kind/modules/resourceRoot/shaderRoot`，`modules` 各项含 `id/path`。构建端从任务 3 已登记的源码身份取得 32 位十六进制文本（16 字节），与 Query 的 ID 相互核对。交叉配置由宿主工具处理身份，不执行目标平台程序。将可执行文件的用途/配置与项目根映射到任务 2 的项目产物，开发启动只读项目自己的清单。宿主使用原 `HostStartupConfig` 和 `SharedModuleCandidate`；静态装配仍使用 Host Catalog。

- [x] 写 `ProjectIntegration.EditorActivation`。同一宿主三次启动：OriginEditor 生命周期事件含 OriginGame，X1 的 Inspector 实际激活，X2 无该事件。另断言不带项目成功退出、缺模块时失败且报告路径。
- [x] 运行 `Check EditorActivation`，确认程序或可观察事件缺失。
- [x] 链接真实宿主目标到 EngineHost，以目标依赖和输出名接入任务 3；按项目写清单，成功完成后原子发布。只从所选清单装入业务模块。宿主本身不链接任一项目 SHARED 库，也不内嵌某个项目的绝对 DLL 路径。生成首次可启动的引擎 Game/Editor，带游戏的帧执行接任务 6。
- [x] 重跑 `Check EditorActivation`，再执行 `cmake --build --preset windows --target PanguEditor`、`cmake --build --preset windows --target X1GameForEditor`，验证总目标与单项目目标的集合。
- [x] 提交 `feat: 使用共享编辑器宿主加载选定项目`。

## 任务 6 · 游戏入口与受保护的帧回调

**文件**　新增 `Source/Runtime/Application/Public/GameEntry.h`、`Private/GameEntry.cpp`，接入 Application 的构建/导出；修改 `cmake/PanguApplication.cmake`、`Private/GraphicsApplication.cpp`、各平台循环、`Source/Programs/ProjectHost/Main.cpp` 以及 `Tests/Renderer/GraphicsApplicationTests.cpp`，新增 `GameEntryTests.cmake`。

**接口**　Application 提供统一的 Host 作用域入口类型，约定 `Start(project, scene) -> Status`、`Frame(GraphicsContext&) -> Result<LoopControl>`、`Stop() noexcept`；project/scene 为调用期 UTF-8 字符串视图。游戏模块注册工厂；Application 按 owner ModuleId、固定 DeclarationId、Host scope 和同一公开资源类型，经 `HostResourceAccess::Acquire` / `TryBorrow` 调用。公共契约及项目会调用的 GraphicsContext 成员有统一的链接实现；若抽出 Application 运行时库，在 `Source/Runtime/Application/CMakeLists.txt` 建正式 Module，平台 main 继续是宿主私有入口。旧图形夹具保留薄适配，直到任务 8 的等效覆盖完成。

- [x] 写 `ProjectIntegration.GameEntry` 和生命周期单测。真实 A/B 业务分别记录项目名与 `start,frame,stop`；缺失或重复入口拒绝，Start 失败为零帧，首帧失败后 Stop 恰一次并可关闭 Host。窗口撤销/恢复不再次 Start。
- [x] 运行 `Check GameEntry`，确认现有进程固定 OnFrame 无法分派第二个游戏。
- [x] 将公共游戏入口实现为 Application 拥有的具体资源类型，保存项目实例及逐实例的开始、帧、结束操作；模块工厂登记该公开类型，而非用不同业务子类的 RTTI 做查询。Ready 后用 HostScope、所选 Owner、固定 Declaration 和该类型借用，`Start(std::string_view project, std::string_view scene) noexcept -> Status` 成功后窗口线程调用 `Frame(GraphicsContext&) noexcept -> Result<LoopControl>`；结束后释放借用。渲染几何从所选游戏取得。两个链接模式走相同流程；独立 Monolithic 项目宿主链接自己的 Catalog。
- [x] 重跑 `Check GameEntry`，构建并运行原有 GraphicsApplication 生命周期测试，分别核对真正的业务执行和模块卸载次序。
- [x] 提交 `feat: 从宿主生命周期绑定游戏帧入口`。

## 任务 7 · 外部项目接入与可复用的 Modular 树

**文件**　修改 `cmake/FindPanguEngine.cmake`、`PanguProjects.cmake`、`PanguEngineRevision.cmake`、根 CMakeLists；新增 `Templates/PanguProject/CMakeLists.txt`、`ExternalSwitchTests.cmake`。复用既有 `MyGame/Engine.commit` 和 `Tests/BuildSystem/PanguMeta/ProjectSwitchTests.cmake` 的隔离与修订检查方法。

**首轮接口**　外部 Mono 从项目根选择 `PANGU_ENGINE_SOURCE_DIR`，薄模板在校验锁后调用 `find_package(PanguEngine REQUIRED MODULE)`、`pangu_initialize()` 并装配本项目。外部 Modular 从 Engine 根配置 `-DPANGU_EXTERNAL_PROJECT=<Project.toml或目录>`，只接入指定项目；从非外部配置进入时使用独立 binary dir。Game/Editor 继续各自使用独立配置。切换只更新本次项目的清单和业务输出。桌面 Modular 入口随后迁移到按项目构建，见[迁移验收](#桌面共享构建迁移验收)。

- [x] 写 `ProjectIntegration.ExternalSwitch`，用两个独立临时源码根和同一 Engine 提交，执行 `build(A); run(A); configure(B); build(B); run(B); run(A)`。最后一步禁止触发配置或构建；断言 A 仍执行 A 的业务，B 的清单无 A。外部 Mono 核对可执行名、无内部项目目标，以及错误 checkout/错误提交诊断。
- [x] 执行 `Check ExternalSwitch`，确认能区分“切回旧 A 图重建”和“直接运行 A”。
- [x] 接入上述两个入口、平台根和可携带的外部模板。共享宿主的依赖及编译设置归引擎，项目扩展设置附着于本项目 Target。复用现有版本校验与显式 override；正式测试锁定提交，不自动 checkout。成功后发布 B 自己的清单；A 的已发布内容保留。
- [x] 重跑 `Check ExternalSwitch`，并回归 `ctest --preset windows -R '^ProjectIntegration[.](FindPackage|Base)$' --output-on-failure --no-tests=error` 与既有 Meta 切换用例。
- [x] 提交 `feat: 支持单外部项目配置和兼容宿主复用`。

## 任务 8 · OriginGame 四个场景与项目着色器

**文件**　扩展 `Projects/OriginGame/Source/OriginGame/`，从 `Tests/Renderer/Project/{FirstFrame.cpp,FirstTriangle.cpp,IndexedMesh.cpp,MeshTransform.cpp,IndexedQuadFixture.h}` 提取场景；修改 `cmake/PanguTriangleShaders.cmake`、`Source/Runtime/Renderer/Public/RendererTypes.h`、`Private/Backends/ForgeBackend.cpp`、`Tests/Renderer/Acceptance/{RunDesktop.cmake,ObserveWin32.ps1,ObserveWayland.py,ObserveMac.sh}`、`Tests/Renderer/CMakeLists.txt`。新增 `Tests/Renderer/Acceptance/ProjectShaders.cmake`。

**接口**　`--scene clear|triangle|indexed-mesh|mesh-transform`，缺省 `mesh-transform`。Application 在打开 Renderer 前传入由 `Project.run.json` 解析出的项目着色器根；让 Renderer 拥有该路径直到关闭，以供重开复用。该字段只定位 `CompiledShaders/<Forge平台>/`，Forge GPU 配置仍沿用已有路径。

- [x] 注册 `Renderer.ProjectShaders`，建立两个夹具，提供相同相对路径但输出红/绿的字节码。断言从无关 cwd 得到 A 红、B 绿、直接运行旧 A 仍红；隔离副本删除 A 所需文件后，B 即使有同名文件也应报告 A、后端及相对路径。
- [x] 准备渲染验收的 shader 工具链，运行 `ctest --preset windows -R '^Renderer[.]ProjectShaders$' --output-on-failure --no-tests=error`，验证当前共享 exe 的查找根导致取色/归属断言失败。
- [x] 将四个场景放在一个业务模块，共用现有四边形数据和设备重开路径。将 spec 所需引擎与项目着色器按选择编入该项目的有效集合并登记在清单中。当前桌面独立夹具继续支持其既有 exe 旁布局；项目清单指定根时严格使用指定集合。
- [x] 在 Windows D3D12、Linux Wayland Vulkan 运行定向取色和既有窗口调整/重开验证。对一个 OriginGame 程序运行默认及四个显式入口，回归旧最小部署、无头、最小链接。等效覆盖通过后才移除重复的每场景应用构建。同步 `wiki/runtime/rendering.md`。
- [x] 提交 `feat: 合并渲染场景并按项目加载着色器`。

## 任务 9 · 两种桌面 Game 的可搬移部署

**文件**　修改 `cmake/PanguRuntimeDeployment.cmake`、`cmake/StageRuntimeFiles.cmake.in`、`cmake/PanguProjects.cmake` 和任务 5 的清单读取；新增 `ProjectDeploymentTests.cmake`，复用 `SharedDeployTests.cmake`、渲染验收中的搬移和库加载观察。

**接口**　显式目标 `<Project>DeployGame`。打包到项目相应配置的 `Deploy/`。复制用途宿主、显式业务模块及运行依赖、配置和已编译资源；写入包内相对路径的 `Project.run.json`。无 `--project` 时，部署 Game 优先使用随包清单；裸开发宿主无清单时走引擎最小生命周期。

- [x] 写 `ProjectIntegration.Deployment`：搬移 Mono 与 Modular 两个包，在隔离环境撤掉夹具源码与原业务产物的可见性，从其他 cwd 启动指定场景。断言加载文件均在包内或来自受支持的系统依赖；更新部署移除旧自有模块但保留用户文件。对 Windows 核对精确 DLL/exe 名称。
- [x] 运行 `Check Deployment`，确认搬移后的动态候选或 shader 路径断言呈红。
- [x] 复用现有部署器的按所有权清理和平台 loader 规则，把模块清单列出的动态候选加入部署输入；复制完成后写包内清单。不移动共享 Engine checkout 或他人 BuildRoot 来制造负例。
- [x] 重跑 `Check Deployment`，在 Linux/macOS 复验本地动态库解析与实际文件位置；取色按各宿主可用的真实图形环境记录。
- [x] 提交 `feat: 部署可搬移的单体和模块化游戏`。

## 任务 10 · Android 原生目标与按项目生成 APK

**文件**　从 `Tests/Renderer/NativeActivity/AndroidStudio/` 提取版本化 Gradle wrapper、构建文件、Manifest 和 AGDK Java 源到 `Templates/Android/`；修改 `Source/Runtime/Application/Private/Platform/Android.cpp`、`cmake/PanguApplication.cmake`、`Tests/Renderer/NativeActivity/Observe.ps1` 和该目录测试说明。旧验收通过模板生成相同输入，保留 AGDK 许可证及帧 pacing 检查。新增 `AndroidPackageTests.cmake`。

**接口**　引擎 `android-arm64` 的 Game 构建三个项目的原生目标。用 `Templates/Android/gradlew.bat -p Templates/Android :app:assembleAgdkDebug -PpanguProject=<项目绝对路径> -PpanguLinkMode=Monolithic` 单独打包，路径也接受清单；APK 与变体的中间件进入该项目 Android 平台根。Intent string extra `scene` 与桌面参数共用任务 8 的值。

- [x] 写 `ProjectIntegration.AndroidPackage`（Windows Host），检查原生图有三个目标、构建本身不出三个 APK。检查指定 APK 的 arm64 原生入口、`PathStatement.txt`、`CompiledShaders/ANDROID_VULKAN/` 及所选游戏身份，未选项目标记不在包中。
- [x] 运行 `Check AndroidPackage`，确认旧 Gradle 工程依赖固定测试目标或场景开关。
- [x] 模板连接选定的 CMake 目标并复用已有 AAR/Prefab、NativeActivity、Forge 资源 staging。固定 Gradle 工具和包装器版本；按项目/链接模式/变体隔离状态，避免测试与产品模板各维护一套 Gradle 脚本。窗口销毁和恢复继续走原有会话。
- [x] 在移动 Game 接线中区分原生目标形态：Android 使用 NativeActivity 可加载的 SHARED 入口；iOS 在 `cmake/PanguProjects.cmake` 接入 ARM64 游戏业务目标并用现有 `MobileHost` 夹具模式做最小原生最终链接。iOS 的 app 工程、包内 shader 布局和签名交给专项设计。
- [x] 运行 `cmake --preset android-arm64`、`cmake --build --preset android-arm64 --target PanguGame`、`Check AndroidPackage`。在同一已安装包上分别运行默认与四个显式场景，观察窗口撤销/恢复和实际画面；再按原有真机流程复验 Modular 包及 Swappy。
- [x] 提交 `feat: 从共享模板按项目构建安卓游戏包`。

## 任务 11 · RpgGame 实仓与平台交付验收

**文件**　独立仓库 `../PanguProjects/RpgGame/{Project.toml,CMakeLists.txt,Engine.commit}`、`Source/RpgGame/RpgGameModule.{h,cpp}`、`Source/RpgEditor/RpgEditorModule.{h,cpp}`；Engine 侧更新 `wiki/foundation/{build-system.md,platform.md}`、`wiki/core/{engine-host.md,plugin-module.md}`、`Tests/README.md`、Android/Apple 工具链说明与本计划验收摘要。若替代旧的单项目 Meta 约束，补充承接 [ADR-0017](../../../wiki/decisions/0017-standalone-pangu-meta.md) 的决策记录。无需把外部仓库加入 Engine 子模块。

**接口**　使用任务 7 的模板、实际 checkout 和 40 位 Engine SHA。三种外部组合必须使用产品入口；五平台矩阵遵循同一份已提交 Engine 源码。记录两仓 SHA、实际参数、通过计数、首个失败及重跑结果。

- [x] 在独立 RpgGame 仓库加入以该游戏身份验证启动的用例；先用未接入的项目配置验证所缺清单、锁或宿主目标。Engine 仓库自身的长期 CTest 全部使用自带夹具。
- [x] 记录当前 `git rev-parse HEAD`；将 RpgGame 接入该已提交 Engine 版本，生成一次持久 ID，按模板放入源码模块。将两个业务层 Target 分别接入 Game/Editor；在 RpgGame 仓库提交 `feat: 接入盘古游戏与编辑器宿主`。
- [x] 在 Windows 由 RpgGame 顶层配置 Game Monolithic，以 Engine 为顶层对 RpgGame 分别配置 Game Modular 和 Editor Modular；逐一构建、启动，搬移两种 Game 包后再运行。核查三个项目 DLL 名、两个宿主程序与项目独立 exe。用实际 checkout 且 override 关闭。

  以下命令仅记录首轮验收时的运行方式。桌面 `Foreign` 入口已退役，现行命令见[桌面按项目构建](../../../Scripts/README.md#按项目构建桌面-editor-和-game)。

  ```powershell
  cmake --preset windows -B Build/Windows/Foreign/Editor/Modular/Release -DPANGU_EXTERNAL_PROJECT=../PanguProjects/RpgGame/Project.toml -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
  cmake --build Build/Windows/Foreign/Editor/Modular/Release --target RpgGameForEditor
  ```

  对外部 Game Modular 使用 `windows-game-modular`、`Foreign/Game/Modular/Release` 与 `RpgGameForGame`。单体从外部根的薄 CMake 配置，使用其 `Build/Windows/Game/Monolithic/Release`、Ninja、同一 Clang C/CXX 和绝对 `PANGU_ENGINE_SOURCE_DIR`；构建 `RpgGameDeployGame` 后搬移部署目录执行。
- [x] 三桌面从规定路径运行本地 preset。Ubuntu 用 `ssh -o BatchMode=yes moozen-ubuntu` 在 `/home/moozen/WindowsGit/PanguEngine`，Mac 用 `ssh -o BatchMode=yes moozen-macos` 在 `/Users/moozen/WindowsGit/PanguEngine`。在每台主机配置并构建默认 Editor、显式 Game 两模式；通过对应 test preset 运行 `ProjectIntegration` 新用例与受影响的 Renderer、EngineHost、Module、Meta 回归，依据测试契约构建并运行相应 full 集合。实际缺失的设备或 shader 工具单列，不能由最终链接推断画面通过。
- [x] Android 复核任务 10 真机证据。Mac 上运行 `cmake --preset ios-arm64`、`cmake --build --preset ios-arm64 --target PanguGame`，按既有 `Tests/BuildSystem/ProjectIntegration/CrossCompileTests.cmake` 接口验证设备架构及最终链接，检查 Engine/Project APFS 路径。iOS 模板、签名及真机包属于 spec 明示的后续设计，不登记为本轮通过。
- [x] 检查新增测试归类和真实非空结果、新改 CMake 命名、C++ 格式与目标编译数据库上的静态检查。在计划末尾填入状态、关键提交、跨平台结果与遗留问题；归档必要结论。在 Engine 仓库提交 `docs: 记录项目构建矩阵与交付验收`。整合时若基线未动、已测 tree 完全一致，按仓库约定复用结果。

## 规格覆盖与当前状态

| 规格验收项 | 计划任务 |
| --- | --- |
| 1 发现与源码，2 全部与单独构建 | 1–3、5 |
| 3 Editor 激活，4 外部项目切换 | 5、7、11 |
| 5 桌面交付，6 五平台 | 2、9–11 |
| 7 渲染与移动，8 插件隔离 | 8、10；4、5 |
| 9 同一 Game 执行不同业务，10 同名着色器隔离 | 6；7–10 |

## 实施与验收摘要

| 任务 | 交付 | 关键提交 |
| --- | --- | --- |
| 1 | 发现并解析 Project.toml，验证清单和路径 | `269c501`、`6656fa5` |
| 2 | 按宿主、项目和图归属生成原生构建树 | `19eca22`、`80b83f1` |
| 3 | 同图内部项目及单项目构建入口 | `a0f0ae5`、`f32f779`、`6f5ac75` |
| 4 | 按项目与用途选择插件并校验源码归属 | `676ca1c`、`b639715` |
| 5 | 共享 Editor 加载选定项目并核对开发清单所有者 | `15a2b34`、`f996942` |
| 6 | GameEntry 随宿主作用域驱动业务，验证实际 Present 请求 | `7720f17`、`fe2074e`、`6455a2a` |
| 7 | 外部项目配置、A→B→A 兼容宿主复用与严格修订锁 | `31a66e0`、`7a222cc` |
| 8 | OriginGame 四场景、项目着色器归属及清退 | `50e715a`、`d587b79`、`8efd908`、`eeefed8` |
| 9 | 可移植的两种 Game 部署目录与运行库核对 | `fdb1a18`、`99cf5c4` |
| 10 | 项目 Android Native/Gradle 包、模式隔离和真机 | `9bade5a`、`467b0fd` |
| 11 | 独立 RpgGame、宿主缓存复用及跨平台正式验收 | `f8061c2`、`248b040`、`675b05c`、`42b2eeb` |

Windows 独立 RpgGame 的首个接入提交为 `1c0fe9a68c902c65eaf043c409f88d07bd7c7846`。项目结构原样保留，游戏与可选编辑器模块各持有一个固定 ModuleId。使用严格 Engine.commit 锁，从项目顶层构建 Game Monolithic，从 Engine 顶层的 Foreign 图分别构建 Game Modular 和 Editor Modular。五次启动包含三种原位产品及两个搬移包。游戏至少请求一次真实 Present 后退出，编辑器报告 RpgEditor 注册并正常关闭。实际产物包括 `RpgGame.exe`、`PanguGame.exe`、`PanguEditor.exe` 和 `PanguGame-RpgGame.dll`、`PanguEditor-RpgGame.dll`、`PanguEditor-RpgEditor.dll`。外仓使用 `feat/pangu-hosts` 本地分支。

Android 23127PN0CC 在 Monolithic 与 Modular 各一次安装内运行默认、clear、triangle、indexed-mesh、mesh-transform，每个场景均通过两代窗口的撤销/恢复、像素与 SurfaceFlinger 时间戳验证。动态变换观测到位移。两模式共 20 个窗口、6 轮 Swappy，Mono 各轮 127/126/126 帧，Modular 为 127/110/120 帧，P95 约 16.67 ms。Modular 进程映射包含实际项目游戏库和 Application、EngineHost、Renderer。实测 APK SHA256 为 `ee88d3d151875c33e4491dcb65e575ae2fa5d53c57dfb6f4a898e29459b83fc6` 和 `af170971752dd9067d7b8f02437c67a31e321b4b7446f1182fd823d0775b78ab`，与 42b2eeb 正式 AndroidPackage 重新发布的 APK 相同。iOS 只计设备原生架构、链接与源码归属，App 包装、签名和真机仍在专项设计范围。

## 正式矩阵

Engine 固定于 `42b2eeb09c2bb43c196688394f456fbc02eada4f`，独立 RpgGame 固定于 `7785b5fff92c27cd85970a0a1a4f23259d201948`。正式配置关闭修订 override。桌面使用各平台短名、`<平台>-game-monolithic` 和 `<平台>-game-modular`，均执行默认产品构建、`PanguTestsFull` 构建及非空 CTest。单独先跑的用例从余集排除，以下计数按唯一 CTest 名称汇总。

| 平台与配置 | 通过 / 跳过 / 失败 | 定向复验与边界 |
| --- | --- | --- |
| Windows Editor Modular | 352 / 0 / 0 | 余集 351 项 3229.75 秒。首次定向在 PRE_TEST 发现阶段超时，独占重选 ModuleRegression 1 项 73.16 秒 |
| Windows Game Monolithic | 353 / 0 / 0 | 完整 Full，3126.73 秒 |
| Windows Game Modular | 349 / 0 / 0 | ModuleRegression 1 项 82.67 秒，余集 348 项 2907.26 秒 |
| Linux Editor Modular | 347 / 0 / 0 | 路径组 4 项、非窗口组 338 项、真机窗口组 5 项 |
| Linux Game Monolithic | 350 / 0 / 0 | 路径组 4 项、非窗口组 341 项、真机窗口组 5 项 |
| Linux Game Modular | 347 / 0 / 0 | 路径组 4 项、非窗口组 338 项、真机窗口组 5 项 |
| macOS Editor Modular | 346 / 2 / 0 | 无 Metal 设备，跳过 ProjectIntegration.GameEntry 和 Renderer.DesktopFrame |
| macOS Game Monolithic | 349 / 2 / 0 | 无 Metal 设备，跳过 ProjectIntegration.GameEntry 和 Renderer.DesktopFrame |
| macOS Game Modular | 346 / 2 / 0 | 无 Metal 设备，跳过 ProjectIntegration.GameEntry 和 Renderer.DesktopFrame |
| Android arm64，两模式 | 2 / 0 / 0（原生最终链接） | 两次 CrossCompileTests 验证业务与 ECS 的实际 caller。AndroidPackage 50.55 秒通过，三项目均导出原生入口，两包哈希与真机一致 |
| iOS arm64，两模式 | 2 / 0 / 0（原生最终链接） | Monolithic 185 秒、Modular 193 秒。PanguGame、OriginGame、X1Game、X2Game 均为设备 ARM64 Mach-O，平台 2、minos 18.0、SDK 18.2。三个 Modular 业务宿主均链接各自的 dylib |

九张桌面图共登记 3145 项，3139 项通过，6 项跳过，0 项失败。每张图的实际用例名与注册清单逐项一致。6 项跳过来自三张 macOS 图各自的两个 Metal 设备用例。

Ubuntu 三图各自的配置、构建、路径、非窗口与真机窗口五阶段均返回 0，按注册名核对无遗漏或重复，设备最终为 LockedHint=yes。运行期间加入 Mac 分组后，临时调度脚本在三图完成时解析尾部报错。表中结果取自独立核对的各阶段退出码与逐例日志。

Windows 首次恢复原生 Game Modular 根时，三个内部项目仍由旧 Layout 测试图认领。核对文件及活动进程后，将 `Projects/{OriginGame,X1Game,X2Game}/Build/Windows/Game/Modular/Release/Native` 可逆备份到 `Build/Windows/ValidationResults/Layout-3a52958bf193-backup`，其中 `restore-map.json` 记录逐项目原路径。后续测试用只读链接的独立 NativeSource 隔离实际项目。

### 首次失败与复验

| 宿主 | 首次失败 | 修正与复验 |
| --- | --- | --- |
| Windows | 嵌套图的 XML、DXC 或补丁文件路径超限，benchmark-only 图占用内部项目产物 | 项目测试使用带 owner 的短根，benchmark 和布局夹具使用独立 NativeSource。逐例 XML、最长 DXC 路径、EmbeddedEngine 与 NativeTargets 均以原断言通过。 |
| Windows | 两种 Modular 的旧 ScopeDestructor 自行计算长键目录，进程正确终止但无法写 ready 标记 | 改用 CTest 实际工作目录，保留退出码及标记断言；在两棵原失败图各定向通过。 |
| Linux | 共享源码递归检查使 ExternalSwitch 首轮超过 900 秒；中文 readelf 的依赖记录与断言不匹配 | 仅 Linux ExternalSwitch 放宽到 1800 秒，严格 SHA 已知不符时提前拒绝。匹配 SHA 仍查 tracked 状态与递归子模块，42b2eeb 实跑 195.72 秒。限定 readelf 子进程的 locale 后，原 ELF 及 ECS 运行断言通过。 |
| macOS | LANGUAGES NONE 下空参数先触发 Objective-C 语言探测；LogAssertConfig 重建了错误缓存中的宿主工具，内层构建在 120 秒超时 | 参数验证提前；复用父图实际 Meta 缓存和工具源码。真实负例、合法项目配置以及 Release/Debug × Assert ON/OFF 四格复验均通过，原超时保持。 |

两种 iOS CrossCompileTests 均通过真实 Runtime、业务宿主、Module Query 和 flecs 的最终链接检查。Engine 与项目产物按归属分别写入 APFS 构建根。iOS 真机安装、签名及 App 包装留待专项验收。临时证据保留到整分支复审结束，再按仓库约定清理。

### 整分支复审后的定向验收

九张桌面图的全量结果归属 Engine `42b2eeb09c2bb43c196688394f456fbc02eada4f`，共 3145 项，3139 项通过、6 项跳过、0 项失败。从该版本到本次 Android 资源包复验，影响执行行为的文件只有 Android Gradle 模板与 `ProjectIntegration.AndroidPackage` 测试。产品修复 `2505a33df4740db6919445a5bb54759556a812fa` 将所选项目的资源和配置递归打入 APK，最终测试修订 `3d17ca3c32c510212589b18e015d447a12a54156` 补齐资源夹具的项目清单。开发包 ID 由项目检出的规范绝对路径派生，换目录检出会并列安装，覆盖安装需沿用原路径与签名。稳定发布 ID 待专项设计。

新增断言在旧模板下因 APK 缺失 `assets/Assets/Nested/shared.txt` 而失败。修复后，两个隔离项目的 APK 保留各自同名嵌套资源和配置的内容，删除与改写后重新组装也通过。最终修订在关闭 override 的三张 Windows 正式图分别复验该项，Editor Modular 52.55 秒、Game Modular 52.43 秒、Game Monolithic 51.81 秒，均为 1/1。三图注册数与原矩阵一致。OriginGame 产物 SHA-256 分别为 Monolithic `ee88d3d151875c33e4491dcb65e575ae2fa5d53c57dfb6f4a898e29459b83fc6`、Modular `af170971752dd9067d7b8f02437c67a31e321b4b7446f1182fd823d0775b78ab`，与上文两份真机验收 APK 完全相同。

独立 RpgGame 的本地提交 `a9168cead3c95ebba1abdb9d8864a5bc631c64bc` 将 `Engine.commit` 锁定到 `3d17ca3c32c510212589b18e015d447a12a54156`。严格锁下重新配置、构建并启动三个 Windows 原位产品和两个搬移包，5/5 通过。Game Monolithic 与 Game Modular 的原位及搬移产品均报告首帧 Present 请求，Editor Modular 报告 RpgEditor 注册并正常退出。macOS 实际 Metal 画面以及 iOS 应用签名和真机安装仍沿用上文的验收范围。

## 桌面共享构建迁移验收

Windows Editor、Windows Game、Linux/macOS 共享构建分别落在 `102892d`、`000da94` 和 `40b3c36`，`2ac7e72` 退役桌面 `Foreign` 入口。最终定向验收使用 Engine `2ac7e7281f1b2808b8866e56296f9cb9f8f8683a`。独立 RpgGame 的本地功能分支在 `90a3365` 归档同一份 `Engine.commit`。

Windows 使用 `Scripts/build.ps1 build -Project`，Linux 和 macOS 使用 `bash Scripts/build.sh build --project`。两者接受项目目录或 `Project.toml`，默认构建 Editor Modular。构建 Game 部署包时指定 Game 及对应的 `<项目名>DeployGame`。引擎 Native 图为同平台、同用途和同配置的项目提供公共宿主和 Runtime。验收当时外部项目在自己的 `Intermediate/` 保存构建图，项目模块、运行清单和 `Deploy/` 归项目所有。当前命令与目录见[桌面按项目构建](../../../Scripts/README.md#按项目构建桌面-editor-和-game)。

三个平台均按正式入口先构建 OriginGame，再在严格版本锁下构建 RpgGame。外部项目编译数据库均无 Runtime 源文件。下表的产物数包括共享引擎和 OriginGame 的文件，构建 RpgGame 前后的路径、SHA-256 与时间戳均一致。

| 平台 | Editor Modular Release | Game Modular Release |
| --- | --- | --- |
| Windows | 102 项产物一致。同一份 `PanguEditor.exe` 分别激活两个项目的 Game 和 Editor 模块。 | 107 项产物一致。两份包内宿主与引擎产物一致。OriginGame 搬移包通过像素检查，122 次呈现请求、0 跳帧并正常退出。RpgGame 从开发目录和搬移包启动，都发出首帧呈现请求并正常退出。 |
| Linux | 66 项产物一致。同一份 `PanguEditor` 分别激活两个项目的 Game 和 Editor 模块。 | 68 项产物一致。两个项目从开发目录和搬移包启动。OriginGame 通过像素、缩放及退出检查，RpgGame 发出首帧呈现请求并正常退出。搬移包从各自包内加载 Pangu 动态库。 |
| macOS | 67 项产物一致，两个项目均通过构建。 | 66 项产物一致。两份包内宿主与引擎产物一致，清单使用相对路径，包内 Mach-O 依赖检查通过。 |

本次是桌面 Modular 定向验收，前文的全量矩阵仍归属其记录的历史提交。macOS 本次验收到构建、打包和静态检查。Windows 和 Linux 完成实际启动检查。
