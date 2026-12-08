# 引擎源码嵌入退役与测试夹具迁移实施计划

> 执行者按任务勾选。逐任务实施与评审使用 `superpowers:subagent-driven-development`，同一会话内实施使用 `superpowers:executing-plans`。

**目标**　兼容的 OriginGame 测试共用 Engine 产物。迁完有效断言后，退役完整 Engine 源码嵌入接口并删除整个旧夹具目录。

**架构**　沿用 Engine 生产图、按清单配置的 Project 消费图和项目构建启动器。项目行为由 OriginGame 显式验收，私有目标和生成规则由 Engine 测试。两个图通过已发布的目标和使用要求连接。

**技术栈**　CMake 4.0+、Ninja、C++23/Clang、CTest、Python、PowerShell/Bash。

**规格**　[引擎源码嵌入退役与测试夹具迁移](../specs/2026-12-06-engine-embed-retirement-and-fixture-migration-design.md)。按当前工作区已确认的规格执行。代码起点为 `4341a34`，Monolithic Editor 用例已经退役。

## 全局约束

- 桌面矩阵为 Game Modular、Game Monolithic、Editor Modular。正式项目均声明 `[modules].game`。工具或 Provider 在配置好的消费图用 `cmake --build <消费根> --target <目标>` 单独构建。
- Windows 使用仓库内 NTFS 构建根。Ubuntu、macOS 从仓库规定的共享源码路径运行，在各自本地文件系统构建。外部项目的 `Engine.commit` 严格匹配。改源码和故障注入使用独占夹具 checkout。
- 每批先验证接收方，再移除旧断言。项目与插件的测试开关、owner、非空发现、准备目标和实际执行分别取证。改动构建、宿主或部署的最终验收同时包含 Engine Full 和受影响的 OriginGame 专项。
- 下文 `OG` 指 `Projects/OriginGame/Tests`，`PI` 指 `Tests/BuildSystem/ProjectIntegration`，`PC` 指 `Tests/BuildSystem/ProjectContracts`。命令从仓库根运行。每项执行 `git diff --check`，按仓库格式单独提交，并在本计划记录命令、平台、结果及提交。临时证据放本计划的 SDD 工作目录。

## 评审重点

1. 第二个消费者另建生产根或日志为空时，重复动作仍可能显示为零。任务 1 必须用这两种输入证明观察器会失败。
2. 旧目录有无标记、启动器是否带 fresh，决定用户缓存和产物能否保住。任务 3 检查拒绝前后的文件。
3. Engine 已前进到提交 B 而外部项目仍锁定 A 时，启动器可能先运行了错误修订。任务 3 检查构建日志、产物和运行结果。
4. 工具或 Provider 带有合法 Game 声明时，准备目标可能隐式编译游戏或链接 Renderer。任务 5 和 6 从冷根检查实际依赖与运行。
5. 移动端生成脚本、Python 导入或 C++ 相对 include 仍可能使用旧目录。任务 2、7、8 核对实际调用和最终链接。

## 文件与交接位置

| 来源 | 接收位置与接口 |
| --- | --- |
| `OG/Desktop/CheckGameBuildInputs.cmake`、`PrepareWindowsDeployment.cmake`、`ProjectDeploymentTests.cmake`、`BuildReuseTests.cmake` | 新联合入口 `OG/Desktop/WindowsGameAcceptance.cmake`。独立入口与联合入口复用相同阶段实现。 |
| `PI/ProjectTestHelpers.cmake`、`SharedHostFixture.cmake`、`SharedProjectFixture.cmake`、`NinjaActions.py`、`GameEntryFixture.h`、`GameEntryModule.cpp.in`、`EcsArtifactChecks.cmake`、`FixtureEnginePlugins/` | 多方共用内容归 `Tests/BuildSystem/Fixtures/`，保留文件名和现有调用接口。`EnginePluginSdkFixture.cmake` 归其调用方 `PC/`。 |
| `PI/MyGame/Source`、`Plugins`、`Tests`、`EcsHost.cmake` | 项目行为归 `OG/Fixtures/` 的项目测试模块、插件和宿主。Log 公共结果检查归 `Tests/Log/LogOutcome.h`。项目扩展通过夹具的 `cmake/PanguProject/Project.cmake` 声明目标。 |
| `PI/CrossCompileTests.cmake`、`MobileLinkInputs.cmake`、`EcsMobileLinkChecks.cmake` | `Tests/Toolchain/MobileLink/`，由 `Scripts/build.ps1` 和 `Scripts/build.sh` 调用。 |
| `cmake/FindPanguEngine.cmake`、`PC/FindPackage.cmake`、旧嵌入夹具及生成它们的脚本 | 有效的消费断言先交接。最终由根 `CMakeLists.txt` 拒绝完整 Engine 子目录嵌入。正式入口为 `cmake/ProjectConsumer` 和 `Templates/PanguProject`。 |

### Task 1 — 合并 Windows Modular Game 的兼容构建阶段

**接口**　输入为同一隔离 Engine、内置 OriginGame 和外部 X1Game。联合入口在一个测试单元内准备并传递 Engine 路径、两个项目消费根、包和场景工作目录。

- [x] 在改动前单跑 BuildReuse 和 Deployment，记录两处 Game/Modular/Release 的物理根、冷图数和重复 Engine 对象。给联合入口添加检查：从两个消费缓存分别读取 `PANGU_ENGINE_BUILD_ROOT` 并解析物理路径。负对照采用第二张真实图及空日志，两者均须失败。
- [x] 复用 `engine_actions(log)`。首阶段保存非空输出记录，逐路径比较第二阶段的实际动作。断言 `rootA == rootB`、`baseline` 非空、相同输入下已有输出的变化集合为空。覆盖该图生成的 .obj/.lib/.dll/.exe。用重新链接 DLL 的记录验证能够发现重复链接。

  观察器从各自的消费缓存读出路径后，以下断言用于相同输入的对照阶段：

  ```python
  assert root_a.samefile(root_b)
  assert before
  assert all(after.get(path) == action for path, action in before.items())
  ```
- [x] 提取两套现有准备代码中的共同部分。先安装私有 DLL 链再固定 Engine 修订。依次检查基线、业务源码和 Shader 分别失效、重复部署及包隔离，最后搬包、隐藏原图并运行观察器。保留外部项目切换、用户文件与独立运行目录。
- [x] Windows 分别执行 `cmake -P Projects/OriginGame/Tests/Desktop/WindowsGameAcceptance.cmake` 及原 BuildReuse、Deployment 入口。联合运行只有一张兼容冷生产图，独立运行各自从空单元通过。记录真实动作数并提交。

**验收记录（Windows，`ec55b51`）**　`cmake -P Projects/OriginGame/Tests/Desktop/WindowsGameAcceptance.cmake`、`BuildReuseTests.cmake`、`ProjectDeploymentTests.cmake` 全部通过。旧入口产生两张冷生产图，仅按相同输出路径统计就重复执行了 90 个对象、10 个库、7 个 DLL 和 1 个 EXE 的动作。联合入口从两份真实消费缓存解析到同一物理根，记录 113 个已有输出、13 个新增输出和 0 个重复动作。独立 Monolithic 生产根与空日志被拒绝，重生成 DLL 的对照触发重复动作检查。

### Task 2 — 分离命令工具与夹具准备

**接口**　公共 `ProjectTestHelpers.cmake` 提供现有命令、计时及断言函数。新增显式 `_pangu_prepare_project_fixture()`，仅需要项目副本的调用方执行它。

- [x] 在一个只使用命令工具的消费者验证加载 helper 后没有 MyGame 副本、Engine.commit 写入或输出根重置。用一个真正消费夹具的场景验证显式准备产生所需输入。先观察当前隐式复制导致前一检查失败。
- [x] 拆出初始化副作用，保持每个测试单元只重置一次。按上表移动共用文件，修正相对 include、Python 搜索路径和 C++ 头引用。过渡期间显式准备函数可读取旧 MyGame，待任务 5、7 完成交接后删除该分支。
- [x] 核对 `OG/Desktop/DesktopTestSetup.cmake`、AndroidPackage、Renderer/Acceptance/ProjectShaders、PanguMeta 的两个 helper 使用方、所有 PC case 和移动脚本。执行 `cmake -Dcase=Manifest -P Tests/BuildSystem/ProjectContracts/Run.cmake`、BuildReuse 和受影响的 PanguMeta 用例。用实际 Ninja 日志验证桌面和 Android 导入的解析结果，运行 Log 的 RuntimeNoAllocation 用例后提交。

**验收记录（Windows，`8e4dce3`）**　Manifest 与独立 BuildReuse 均返回 0。`ctest --preset windows-full` 定向执行 5 项 PanguMeta 和 LogRuntimeNoAllocation，6 项通过。命令 helper 保留用例已有文件，显式准备生成项目副本、插件和 Engine.commit。移动后的解析器读取桌面 126 条与 Android 279 条实际动作。两处 Log C++ 文件通过 clang-format，clang-tidy 返回 0，MSVC `vcruntime_new.h` 有参数名诊断。

### Task 3 — 固定迁移拒绝、恢复和引擎增量契约

**文件**　`cmake/PanguBuildLayout.cmake`、`cmake/BuildDesktopProject.cmake`、`PC/Layout.cmake`、`PC/EngineRevision.cmake`。正式脚本继续推导消费根。

- [x] 扩展 Layout：在推导位置分别放置带 `.pangu-embedded-owner` 的旧根和只有旧 cache、对象的旧根，均放置用户文件并记录散列。普通及 fresh 启动器调用都应提前报冲突目录；缓存、对象、用户文件散列相等。裸 `cmake --fresh` 单独检查诊断、对象与用户文件。对照同路径合法正式根可再次构建。
- [x] 在项目启动器交给 CMake 配置前复用所有权校验。保留旧标记的识别能力至 Find 模块删除之后。将测试生成的旧目录移到备份位置，重跑原命令，从新根取得可运行程序并验证备份内容。
- [x] 在隔离 checkout 提交 A，并从空根用同一条正式命令构建外部项目。提交具有可观察行为变化的 B，保留项目锁 A，核对修订拒绝、旧产物及生产日志。更新锁到 B 后验证受影响目标和新行为，再构建一次验证 no-op。全程关闭本地覆盖。
- [x] 三桌面运行 `cmake -Dcase=Layout -P Tests/BuildSystem/ProjectContracts/Run.cmake` 与对应的 `-Dcase=EngineRevision`。记录旧根四种启动器组合和 A/B 的实跑证据并提交。

**验收记录（三桌面，`252e673`）**　Windows、Linux、macOS 的 `cmake -Dcase=Layout -P Tests/BuildSystem/ProjectContracts/Run.cmake` 和 `-Dcase=EngineRevision` 均返回 0。普通与 fresh 启动器保留两类旧目录的缓存、对象和用户文件，裸 CMake fresh 保留对象和用户文件。备份后从原命令取得可运行宿主，锁 A 拒绝 B 并保留旧产物与日志，更新锁后观察到 B 的运行行为。相同输入再构建分别比较 Windows 111、Linux 96、macOS 102 个 Engine 输出，重复动作均为 0。

### Task 4 — 将生成的完整项目改为正式清单消费者

**文件**　`OG/Desktop/GameEntryTests.cmake`、`CheckNativeProjectTargets.cmake`、`CheckMonolithicReuse.cmake`、`PC/CheckProjectPluginSelection.cmake`、`PC/Layout.cmake`。

- [x] 对每个生成的项目检查消费缓存所指的 Engine 根、项目编译数据库及项目自有目标。现有直接嵌入的图应暴露 Runtime 源码进入同一图的差异。
- [x] 用现有清单消费入口或外部项目模板生成项目图。把项目自定义目标和测试模块接到项目扩展。分别覆盖内置清单、外部工程移走、显式清单切换、增删源码、冲突时文件保护及旧顶层目标。把 CheckMonolithicReuse 的旧嵌入对照改成独立消费与旧根拒绝对应的断言。
- [x] 三桌面运行 GameEntry、BuildReuse、PC 的 Layout 和 Plugins。核对 Game 双模式与 Modular Editor 的实际激活，Windows 另外查看切换前后 Ninja 动作、Catalog 和归档。提交本批接线。

**验收记录（三桌面，`abe928c`、`bc39214`）**　GameEntry 和 Layout 在三桌面通过。修复后 BuildReuse 在三桌面通过，Windows Plugins 及 Linux、macOS 的定向插件复验通过。旧图在消费编译数据库中编译 Runtime 源码，新图以实际缓存和物理源码路径验证两图分离。macOS 在无 Metal 设备时验证启动失败与关闭。Windows Ninja 核对 Catalog、归档和切换，重复 Engine 动作为 0。

### Task 5 — 让 OriginGame 承接 MyGame 的桌面行为与测试归属

**接口**　接收夹具声明有效的 `[modules].game`。通过正式模板配置项目消费图，再以 `cmake --build <消费根> --target <目标>` 构建测试专用宿主、工具或 Provider。项目测试图按项目平台根的 `Tests/Project` 契约准备。

- [x] 将 `PC/EmbeddedProject.cmake`、`TestOwnership.cmake`、`HostConsumption.cmake`、`ModuleDeployment.cmake`、`PluginCollaboration.cmake`、`EcsWorld.cmake` 的断言列入交接记录。为 TestOwnership 改写正反例：项目测试开启时查到正确 owner、插件和目标，关闭时注册数为零；Engine 用例在 Engine 图执行。先在正式消费夹具验证这些断言能暴露缺少的接线。
- [x] 迁入 Gameplay、EditorExtras、AssetsOnly、SharedProbe、宿主与协作/ECS 行为代码。通过测试夹具的项目扩展接入现有测试上下文和准备目标。同步修改 `CheckPluginEnable.cmake`、`Incremental.cmake` 和 `OG/Desktop/CheckPluginBuildReuse.cmake` 等修改夹具副本的调用者。仅测试选择故障和工具变动的通用部分继续由 PC 负责。
- [x] 在 `Tests/BuildSystem/PluginIntegration/Fixtures/PhysicsConsumer` 通过同样的正式入口构造独立 Provider。冷根只构建指定目标，核对业务 Game 对象及无关插件库均未生成，真实执行协作测试。保留未启用插件、注册顺序、失败回滚和重复构建检查。
- [x] 在 OriginGame 建立显式桌面验收入口 `OG/Desktop/ProjectBehaviorTests.cmake`，分别准备支持的三种宿主组合。运行 ECS 双模式、服务上下文隔离、Query 唯一性、缺失候选与恢复、包内加载及未消费模块隔离。用非空 CTest 筛选执行插件测试。保留 TestOwnership 在 Windows/Linux 的 All 和 macOS 的四个独立阶段及其预算。
- [x] 三桌面运行 `cmake -P Projects/OriginGame/Tests/Desktop/ProjectBehaviorTests.cmake` 并逐项比对旧观察结果。归属矩阵单独用 `cmake -Dcase=TestOwnership -DPANGU_OWNERSHIP_STAGE=<阶段> -P Tests/BuildSystem/ProjectContracts/Run.cmake` 验证。为剩余 PC 用例验证纯构建系统部分；只在接收方通过后撤出相应旧入口及 `PC/Run.cmake` 分支。EmbeddedProject 中旧父图启用 Engine Full 的断言按废弃契约归档。提交桌面交接。

**旧断言交接与验收（三桌面，`a6b994e`、`494b8aa`、`1ad28e0`）**

| 原入口 | 接收或退役范围 |
| --- | --- |
| EmbeddedProject | 任务 3 接收严格版本锁、拒绝与恢复。任务 4 接收 Project 自有目标和 Engine/Project 构建图边界。TestOwnership 接收测试启停。父图内启用 Engine Full 随源码嵌入契约退役。 |
| TestOwnership | 保留该入口，分别在项目平台根的 Tests/Project 和独立 Engine 测试图核对 owner、插件、非空发现、准备目标与实际执行。Provider 从冷消费图单独构建并运行。 |
| HostConsumption | OriginGame ProjectBehavior 接收 Game/Editor 服务宿主、Log 结果、模块候选、Catalog 和未消费模块隔离。 |
| ModuleDeployment | OriginGame ProjectBehavior 接收共享模块部署、缺失候选恢复和重复部署。 |
| PluginCollaboration | OriginGame ProjectBehavior 接收真实插件协作 CTest。 |
| EcsWorld | OriginGame ProjectBehavior 接收 Modular、Monolithic 的 实际本机依赖与 ECS 双宿主行为。 |

三桌面 `cmake -P Projects/OriginGame/Tests/Desktop/ProjectBehaviorTests.cmake` 返回 0。`TestOwnership` 在 Windows/Linux 的 All 及 macOS 的 Base、Project、Engine、Provider 均通过。Windows BuildReuse 与定向冷生产图复验通过。Windows/Linux 的 Plugins 与 Incremental 修复后通过。Windows Provider 实际重建、运行、clang-format 和 clang-tidy 均通过。接收验证结束后撤出五个旧 PC 行为入口。

### Task 6 — 改造独立工具、Renderer、Module 和 Meta 消费夹具

**文件**　`Tests/Renderer/Project/CMakeLists.txt` 与 Acceptance 构建驱动；`Tests/BuildSystem/LogConfig/Fixture/CMakeLists.txt`、`ModuleLinkModes/{Fixtures,RegressionFixture}/CMakeLists.txt`、`PanguMeta/Fixtures/Project/CMakeLists.txt` 及 `Tests/Module/Fixtures/SharedProject/CMakeLists.txt`，连同其外层测试脚本。

- [x] 为每组标明可观察的消费结果和只能在生产图检查的私有断言。先对新消费入口验证命名工具目标、公开使用要求和运行结果；Renderer 的 CheckContext 还须在无 Renderer 运行库环境中正常退出。
- [x] 将上述外部项目改为合法清单加项目扩展。保留目标名、独立源码和二进制目录、正式 ABI 设置以及调用方用来检查产物的清单。Engine 内部模式和私有生成规则在独立 Engine 测试图验证。保持单模块隔离夹具的适用边界。
- [x] 在三台宿主先准备相应 Full 目标，再运行 `ctest --preset <平台>-full -R '^(LogAssertConfig|ModuleLinkModeMatrix|ModuleLinkModeSwitch|ModuleRegression|ModuleSharedProject|PanguMeta.*|Renderer[.].*)$' --no-tests=error --output-on-failure`。对照实际选中的名称，按原平台和开关补跑可选 Shader 场景。核对 Debug/Release、链接边、Meta 重生成、无设备分支和日志配置，按相互独立的夹具族提交。

| 夹具 | 消费结果与生产图断言 |
| --- | --- |
| Renderer | 项目扩展声明工具目标，验证公开链接要求、窗口首帧和可选项目 Shader 的隔离与更新。Headless 的 CheckContext 搬移到无 Renderer 库的目录后实际运行。独立夹具仍验证 Metal 适配器链接边。 |
| Module | 独立消费图验证原生 Query、模式兼容、构建重用、运行和部署清理。ModuleRegression 与 ModuleSharedProject 在独立 Engine 图构建、运行并检查私有生成规则。 |
| Log | 清单消费者编译 Debug/Release 和 Assert 选项组合，核对消费宏及真实运行结果。 |
| PanguMeta | 清单消费者验证 Project 切换、产物归属、Debug/Release 与运行。生产图保留注册与生成规则，单模块夹具保留文件变更后的生成、故障与恢复检查。 |

**验收记录（三桌面）**　对应 tests preset 配置和 Full 构建均通过。在 `d6b2890` 上运行本任务指定的 CTest 筛选，Windows 18 项通过，Linux 17 项通过，macOS 19 项通过。Linux 的 Renderer.DesktopFrame 受锁屏影响超时，使用虚拟 Wayland 重跑真实 Vulkan 窗口和像素检查后通过。macOS 的 Renderer.DesktopFrame 因无 Metal 设备按已有契约跳过。

Module 矩阵在 Linux 和 macOS 初跑超时。按链接模式复用独立生产图后，三个桌面的矩阵及切换均通过（`77f751f`）。macOS Log 初跑耗时超过 600 秒。给 Log 配置夹具单独的严格版本锁和宿主工具缓存后，在三个桌面重跑 LogAssertConfig，通过全部配置与运行检查（`b90bb1f`）。

Windows 和 Linux 同时验证可选的 MeshTransformShaders、DesktopTriangle 及修复消费根后的 ProjectShaders（`9ec6eaa`）。变更的 Module 消费 C++ 通过 Windows clang-format 和 clang-tidy。回归和 SharedProject 在三端独立 Engine 图实跑，已撤出其旧包装入口。

### Task 7 — 切换移动端最终链接并删除 MyGame

**文件**　`Tests/Toolchain/MobileLink/`、`OG/Fixtures/`、`Scripts/build.ps1`、`Scripts/build.sh`、`Tests/Scripts/BuildScriptsTests.cmake`、`OG/Android/AndroidPackageTests.cmake`。

- [x] 更新 LocalBuildScripts 断言，要求两端 mobile-link 选中新的脚本路径并传入原目标平台与模式。在旧接线上运行该检查应失败。
- [x] 迁移移动脚本、修正生成的 CMake 和宿主链接方式，消费已迁移的业务/ECS 模块。保留 Android 原生宿主与实际调用程序、iOS 最终可执行程序以及 ELF/Mach-O 架构、符号和动态依赖检查。删除共享 helper 中临时准备 MyGame 的逻辑。
- [x] Windows 运行 `./Scripts/build.ps1 mobile-link -Platform android -LinkMode Modular` 和 Monolithic。macOS 运行 `bash Scripts/build.sh mobile-link --platform ios --link-mode Modular` 和 Monolithic。运行 `ctest --preset windows-full -R '^LocalBuildScripts$' --no-tests=error --output-on-failure` 及受影响的 `cmake -P Projects/OriginGame/Tests/Android/AndroidPackageTests.cmake`。
- [x] 核对桌面、移动和 Log 的接收证据，删除 MyGame、残留旧入口和空目录。运行源码、生成的工程及 Python 导入检查，确认旧目录的有效调用数为零。提交移动和目录清理。

**验收记录（Windows / macOS，`d73ab10`、`7aeb88b`）**　旧 CLI 在新路径断言处失败，迁移后 Windows `ctest --preset windows-full -R '^LocalBuildScripts$' --no-tests=error --output-on-failure` 通过。Windows `Scripts/build.ps1 mobile-link -Platform android` 与 macOS `bash Scripts/build.sh mobile-link --platform ios` 以 Modular、Monolithic 分别执行成功。真实 Android 宿主与 caller 为 ELF ARM64，iOS 最终宿主为 iPhoneOS Mach-O ARM64。两端保持原生符号、Query、ECS、动态依赖及目标最终链接边界检查。

`cmake -P Projects/OriginGame/Tests/Android/AndroidPackageTests.cmake` 在 Windows 通过，核对 CLI 与 AGP 复用、Swappy 归档变体和 APK 内资源。旧 MyGame 与剩余的准备函数已删除。Android/iOS 生成项目和当前源码中无旧目录有效调用，验收 Python 从 `Tests/BuildSystem/Fixtures` 导入共享解析器。

### Task 8 — 拒绝完整源码嵌入，归档退出证据

**文件**　根 `CMakeLists.txt`、`cmake/FindPanguEngine.cmake`、`PC/FindPackage.cmake`、`PC/Run.cmake`、`wiki/foundation/build-system.md`、`Scripts/README.md`、`Tests/README.md`、`Tests/BuildSystem/README.md`、`OG/Desktop/README.md` 及 `wiki/decisions/`。

- [x] 用仓库外最小父项目执行 `add_subdirectory(<Engine 源码> Engine)`。先观察缺少正式消费入口诊断，再在根 CMake 接入 Runtime 和工具前拒绝该配置，并指出 `cmake/ProjectConsumer` 或正式项目模板。验证独立 Engine 配置及单模块隔离测试仍能通过。
- [x] 删除 Find 模块和 FindPackage 专项。扫描工作源码、模板、生成工程和现行操作文档的 `find_package(PanguEngine)`、`pangu_initialize()`、完整 Engine 子目录及旧路径引用，逐个区分有效调用、故意的拒绝测试和历史记录。补充替代 ADR，并链接 ADR-0014、ADR-0021 中相应条款。
- [x] 三桌面分别运行 `cmake --preset <平台>-tests`、`cmake --build --preset <平台>-full`、`ctest --preset <平台>-full --no-tests=error --output-on-failure`。同时验收受影响的 OriginGame 启动、复用、部署和项目行为。比较 Full 名称集合，逐一解释迁入、退役和平台条件，记录移动双模式结果。
- [x] 更新本计划的任务状态、旧断言去向、实际提交和剩余问题。核对联合入口物理根及 Ninja 非空基线，记录实测节省的重复动作，提交验收摘要并按仓库规则清理本计划的临时目录。

**源码嵌入退役（`f44d6a7`）**　仓库外父工程的 `add_subdirectory()` 在原入口能够配置完整 Engine，现于 Runtime 和工具接入前失败，并给出 `cmake/ProjectConsumer` 和 `Templates/PanguProject`。Windows、Linux、macOS 的 `cmake -Dcase=EngineEmbedding -P Tests/BuildSystem/ProjectContracts/Run.cmake` 均通过。独立 Engine 配置和单模块隔离夹具由各平台 Full 验证。旧根标记及 cache、已有对象、用户文件的保护与恢复见任务 3。

源码、模板、生成项目和现行操作说明没有继续使用旧完整嵌入入口。显式拒绝用例保留故意的 `add_subdirectory()`。历史文档保留对应修订的事实。ADR-0022 替代 ADR-0014 的完整项目接入说明和 ADR-0021 的独占嵌入条款。

**Engine Full（`7174281`）**　三端执行 `cmake --preset <平台>-tests`、`cmake --build --preset <平台>-full` 及 `ctest --preset <平台>-full --no-tests=error --output-on-failure`。Windows 串行复验另指定 `--parallel 1`，Linux 图形验收使用虚拟 Wayland。

| 平台 | 结果 | 记录 |
| --- | --- | --- |
| Windows | 329 通过 | 串行 Full，包含通过的 EngineHostDestructor |
| Linux | 325 通过 | 包含真实 Vulkan 窗口及首帧像素检查 |
| macOS | 325 通过，1 跳过 | Renderer.DesktopFrame 按无 Metal 设备的契约跳过 |

三端 Full 注册名称与迁移前各自的集合完全一致。旧完整项目契约已从 Engine Full 迁出，独立运行的 OriginGame、ProjectContracts 和移动最终链接由显式入口验收。Metal/Vulkan/D3D12 的平台条件和可选 Shader 开关维持原有注册规则。

Windows 并行 Full 在 `f44d6a7`、`7174281` 各出现一次 EngineHostDestructor 的 `log-clean` 失败。同一已构建二进制通过三次独立复验；串行完整重跑结果见表，未修改析构用例和相关 Runtime。macOS 初轮在 ModuleLinkModeMatrix 与 LogAssertConfig 超时后停止，保留这两次失败。随后在 `7174281` 复用夹具启动器和兼容配置根，保留原 900/600 秒预算，在新版本执行完整 CTest。Windows 从实际 `PanguProjectHost` 构建获得模块响应文件，`ProjectLaunch.cpp` 通过 clang-format 和 clang-tidy，非用户头文件诊断按仓库配置抑制。

**OriginGame 专项**　GameEntry、BuildReuse、ProjectBehavior 和桌面部署在三端实跑。Windows 使用 `WindowsGameAcceptance.cmake` 覆盖部署及兼容 Game 阶段，并单独运行 BuildReuse。Windows/Linux 专项和 macOS 的 GameEntry、BuildReuse 使用 `f44d6a7` 的产品代码，macOS 部署以 `7174281` 固定外部 Project 锁。这两个修订之间只改变两处 Engine 测试夹具。macOS 无 Metal 设备，部署用例验证搬包、Loader、打开失败及退出。

Windows 联合入口从两个消费缓存解析到同一个物理生产根 `Projects/OriginGame/Build/Windows/Tests/GameAcceptance/Fixture/Engine/Build/Windows/Game/Modular/Release`。首场景生成 113 个已存在输出，第二场景增加 13 个，重复编译、归档和链接动作共 0 次。旧独立调用至少重复 90 个对象、10 个库、7 个 DLL 和 1 个 EXE 的动作。独立生产根与空日志的负对照见任务 1。

移动结果见任务 7。Windows Android 和 macOS iOS 各双模式的最终链接均已验收，Android 打包另行通过。

**独立评审与复验**

- `cf6e657` 修复测试目录清理边界。隔离哨兵复现旧实现会删除未认领目录中的文件。修复后首次只认领空目录，继续清理须核对物理路径对应的持久所有权。已有 Engine / Project 构建图即使带结果标记也会被拒绝。正式注册用例覆盖旧锁、隐藏文件、合法重置、旧轮日志和复制标记的负对照。
- `6926270` 修复 Python 优化模式下无效的 Ninja 断言。旧观察器会错误接受空日志与已有输出动作变化。使用显式错误后两个反例均失败，三桌面 A/B 实跑在 `PYTHONOPTIMIZE=1` 下分别核对 111、96、102 个真实 Engine 输出，重复动作均为 0。

评审后的 `6926270` 配置、构建和 Full 复验结果见下表。各平台的仓库外 EngineEmbedding 与实际 A/B 修订用例也通过。产品代码与 `7174281` 相同。未标记的上轮测试结果按原文件整体保存在各宿主 BuildRoot 的 `Tests/PreOwnership-*`。

| 平台 | 评审后 Full 结果 |
| --- | --- |
| Windows | 串行 329 项通过，固定目录的 MetaCli 与 Registration 再次运行 2 项通过 |
| Linux | 325 项通过，虚拟 Wayland 下保留实际窗口和像素检查 |
| macOS | 325 项通过，Renderer.DesktopFrame 因无 Metal 设备跳过 |
