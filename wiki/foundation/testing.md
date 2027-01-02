# 测试分类与运行契约

> 状态：Partially Frozen（分类、运行集合与隔离契约已确定；平台验收按实际结果记录）

测试按 `boundary.unit`、`boundary.integration`、`boundary.system` 标明验证边界，按 `area.*` 标明领域，按 `owner.engine` 或 `owner.project` 标明来源。显式启用且其所属方允许测试的 Plugin 沿用来源方 owner，附带 `plugin.*`；资源要求用 `requires.*` 标识。`run.fast`、`run.precommit`、`run.full` 是累计集合，不是互斥类别。回归与契约可叠加 `type.*`。

领域按主要验证职责划分，优先与稳定的模块边界对齐。桌面脚本选择多个领域时取并集，再与运行层级取交集。构建和执行使用相同的选择范围，允许构建必要的跨领域依赖。每个领域必须在所选层级有注册。CMake 从当前测试图的注册记录生成 `PanguTestAreas.txt`，每行记录领域、层级和聚合构建目标。仅声明构建依赖不增加可选领域。详见[按领域构建和测试](../../Scripts/README.md#按领域构建和测试)。

需要可用图形设备或原生窗口的测试分别标记 `requires.gpu` 和 `requires.window`。Windows Renderer 的真实设备和窗口用例在 full 集合中运行。

## 正式目标与测试宿主的边界

测试目标可以依赖正式模块的内部实现。正式源码不引用 `Tests/` 头文件，正式目标不引入测试目录或测试专用编译宏。测试环境变量、命令文件和故障触发逻辑由测试宿主或观察器处理。需要主动推进帧或控制生命周期时，优先让独立测试宿主复用正式实现，避免为测试新增公开 API、虚函数或运行时回调。诊断信息沿用产品日志机制。

例如，`PanguEditor` 与 `PanguEditorRecoveryTests` 共用编辑器运行时，分别提供正式帧循环和[恢复测试帧循环](../../Tests/SceneGraph/WaylandRecoveryHost.cpp)。即使在同一测试构建图中，两个入口仍分别链接。

## 测试工作目录

桌面测试使用 `<平台 BuildRoot>/Tests/<测试单元>/` 作为稳定的工作目录。CTest 测试单元默认使用完整注册名，独立脚本使用完整的专项名称。子目录按职责命名，例如 `Project`、`Editor`、`GameEngine`。新增或改名时遵守[构建与测试路径命名](build-system.md#构建与测试路径命名)。

`Window.GameAcceptance` 仍由 CTest 驱动。编辑器交互与 Wayland GPU 恢复分别使用 `cmake -P Tests/SceneGraph/InteractiveEditor.cmake` 和 `cmake -P Tests/SceneGraph/WaylandRecovery.cmake` 显式运行，均不注册 CTest。三项工作目录依次为 `Tests/Window.GameAcceptance/`、`Tests/SceneGraph.InteractiveEditor/` 和 `Tests/SceneGraph.WaylandRecovery/`。项目副本放在各自的 `Project/` 下，编辑器交互验收的两套引擎构建分别放在 `EditorEngine/` 和 `GameEngine/` 下。

GoogleTest 按用例登记，在各自的目录写入 `result.xml`。脚本测试的夹具、子构建和日志放在所属测试单元内，重跑时刷新产物。同级 `.owner` 文件记录完整 CTest 名称，用于检测目录冲突。直接批量运行时也须指定 BuildRoot 内工作目录。并发仅保证单一验证会话内经过隔离的测试；不得同时运行多个共享同一 BuildRoot 的 configure、build 或 test 会话。显式 BuildTools 的同一工具测试组共用 PRE_TEST 发现和 CTest 临时目录，使用工具级资源锁串行，不同工具可并行。嵌套构建应计入处理器预算。

桌面使用根 preset 的 `<platform>-fast`、`<platform>-precommit`、`<platform>-full` workflow，依次配置、构建和执行。它们通过 `<platform>-tests` 在 `<平台 BuildRoot>/Tests/Engine/` 配置 Engine 测试图，产品 preset 默认关闭测试。正式 Engine full 需要 BUILD_TESTING、PANGU_BUILD_ENGINE_TESTS 均开启；接入 Engine 测试时始终配置 Toolchain 探针。fast 60 秒及 precommit 5 分钟是测试执行优化目标，构建单独记录，超时不删除覆盖。空测试选择应失败。详细命令和维护约定见 Tests README。

`PANGU_TEST_BUILD_JOBS` 是单项嵌套测试的处理器预算。根配置的显式值或已有 cache 优先，未指定的子配置从同名环境变量继承，完全未设置时为 2；启用测试上下文和执行测试脚本时初始化该预算。CTest 的嵌套测试环境与 `PROCESSORS` 使用同一预算，显式工具测试配置也消费父图预留预算，附加工具参数不能放大它。聚合构建外层保持串行，内层构建与 CTest 消费预留预算。

Windows preset 在当前 12 逻辑处理器宿主的测量后采用内层 4、外层 CTest 预算 8；其他平台默认值不变。外层可同时调度两项占 4 处理器的测试，仍受资源锁约束。可用 `cmake --preset windows-tests -DPANGU_TEST_BUILD_JOBS=<正整数>` 调整内层，用 `ctest --preset windows-full --parallel <正整数>` 调整外层；后续 workflow 配置会重新应用 preset 值。两层预算应结合宿主资源选择，不按进程层数相乘放大并发。测量边界与结果见[本轮计划](../../docs/superpowers/plans/2026-11-15-nested-test-builds.md)。

BuildTools 日常 bootstrap 与独立宿主测试各有构建目录和 cache，独立测试图位于 `Tests/<工具名>/`。根 full 调度独立工具测试，各工具组在自己的目录写入 `ctest.log` 和 JUnit `result.xml`。独立 CTest 可单独检查运行能力，执行结果分别计数。桌面基准使用宿主 BuildRoot 下独立的 `Benchmarks/<模式>/<配置>/`。三桌面双模式专项见[性能基准](../../Benchmarks/README.md)。Benchmark 默认关闭，独立于正确性测试开关；dry run 仅验证可运行，不能替代性能测量。正式测量记录源码及依赖版本、工具链、配置、宿主负载、原始样本和离散程度，运行时避免其他本机构建和测试。

Android/iOS 交叉编译只保留 Toolchain 编译探针，不发现或执行目标 GoogleTest；最终链接和独立 Project Game/Editor、SHARED 部署需显式执行专项检查。链接和宿主检查均不代表设备运行。三桌面、移动端和基准的当前验收范围以验证记录为准。

结果须区分首次与重跑、跳过及未验证范围。新测试替代旧场景时核对触发条件、关键断言和失败路径，不以测试数量替代等效性证明。正式测试和可变产物的维护规则见 [Tests README](../../Tests/README.md)；存量审查的触发、处理和最小记录要求见[测试淘汰机制](../../Tests/README.md#测试淘汰机制)。

## 受影响测试

桌面 fast 可按 HEAD 到工作树的净差异选择领域，precommit 默认采用本地 `main` 与 HEAD 的共同祖先。显式 Base 直接使用解析出的本地提交。工作树差异包含暂存、未暂存及未忽略的未跟踪输入。Git 失败独立报错。

分析器把 CMake File API 的源码归属和目标依赖，与 PanguTesting 注册和 `cmake/Testing/AffectedRules.json` 中的声明合并。fast 对确认归属的 Private 实现仅覆盖所属领域、直接编入同一源文件的测试和显式关联。Public、共享输入及 precommit 按适用关系反向传播。自动领域与手选领域取并集，并按所请求层级执行。增加规则时应声明稳定的模块根、跨图消费者或保守回退理由，并保留对多重归属和传播边界的测试。 `supplemental` 规则在确认原有测试归属后补充跨图消费者。平台宏契约扫描也遵守此条件，扫描命中按注册的 precommit 层级过滤。

无有效变更且无手选领域时跳过。`DryRun` 只读已有有效图并给出预览。全局 CMake 和脚本、宿主工具、第三方依赖、动态 Plugin、独立 Project 和夹具、Shader 及打包、无法查明用途的资产、无法确认消费关系的删除或改名和未知路径均可触发整层回退。正式执行使用本轮配置，并在性能报告中保留选择理由。完整层级验收按原入口执行。[命令与报告](../../Scripts/README.md#按-git-变更选择受影响测试)

## Ubuntu Wayland 桌面验收

验收前先按[桌面操作指南](../../docs/misc/unlock-ubuntu-screen.md)检查 `seat0`。已登录的 GNOME Wayland 会话锁屏时，先唤醒、解锁并复查，成功后沿用该会话。解锁失败或确认没有可用的本地桌面会话时，记录原因，再用[独立 Mutter 虚拟显示](../../docs/misc/ubuntu-wayland-virtual-display.md)继续隔离回归。

Ubuntu 桌面验收分为自动化回归和真机最终验收。**按直接管理被测窗口的合成器判定覆盖范围。** 即使在 Ubuntu 真机的 GNOME 会话内启动，连接私有 Sway 的 Game 或 Editor 也只提供 Sway 环境的结果。

- **自动化回归**沿用私有嵌套 Sway，供 CTest 和验收脚本驱动窗口、注入输入并核对像素。已解锁的 GNOME 会话可直接承载嵌套 Sway。
- **真机最终验收**优先在 Ubuntu on Wayland 的实际登录桌面上进行。被测程序直接连接 GNOME Shell / Mutter，由 `cua-driver` 辅助观察和操作目标窗口，必要时由测试人员直接操作。涉及桌面行为的结论以该环境的实测为准。

两层分别记录。仅有嵌套 Sway、独立 Mutter 虚拟显示或嵌套 GNOME 的结果时，保留其实际覆盖，原生桌面未验证的项目仍列为待验。具体步骤见 [Ubuntu Wayland 验收方法](../../Tests/README.md#ubuntu-wayland-验收方法)。

## 基础诊断与 Log 验收

正式入口位于 Tests/Foundation、Tests/Log、Tests/Module 与 Tests/EngineHost，后端、报告、Fatal、格式子集、拒收/FIFO、文件分区、Flush/Stop、Host 和真实卸载均保留在 Full。Assert 使用独立 Release/Debug × ON/OFF 子图，含第三方宏隔离与精确原生 Fatal 退出监督。移动通过显式 CrossCompileTests 验证 LogSystem/FailureReport/Check 的真实最终消费、ARM64 和动态依赖；Android caller 与实现共用类型声明。不运行交叉目标，最终矩阵、旧结果复用和未验证范围见[基础诊断验收](../../docs/superpowers/plans/2026-11-12-foundation-diagnostics-validation.md)。

## 项目显式验收

ProjectIntegration 的桌面与 Android 验收从仓库根通过 `cmake -P` 独立执行。各入口在本平台 BuildRoot 的
`Tests/ProjectIntegration/<专项名>/` 内准备夹具和产物。ProjectBehavior 直接执行项目行为程序，并从当次 XML 核对指定 GoogleTest 用例的实际结果。[运行入口](../../Tests/BuildSystem/README.md#projectintegration-显式验收)

ProjectContracts 独立验证构建、消费与测试归属，产物写入 Engine 平台构建根的 `Tests/BuildSystem.<case>/`。
`TestOwnership` 在隔离图中注册专用探针，验证发现、owner、插件标签、准备目标与实际执行。Windows 和 Ubuntu 执行 All，macOS 分别执行 Base、Project、Engine、Provider。Engine Full 的注册和准备图均不调用这些显式专项。[契约命令与平台条件](../../Tests/BuildSystem/README.md#桌面-project-契约)

嵌入项目的 Base 与 Engine 各用独立冷根，Engine 阶段仍实际构建 Full 并验证发现和分类。

## 双模式 ModuleManager 验收

桌面默认 Modular。Engine 的 CTest 清单及 Full 选择集合不包含以下五个专项。Monolithic Engine 图继续注册 `ScopeDestructor`。

| 专项 | 手动触发条件 | 宿主 |
| --- | --- | --- |
| `ModuleLinkModeMatrix` | 修改默认模式、父项目模式选择、目标类型或非法配置诊断 | Windows、Linux、macOS |
| `ModuleLinkModeSwitch` | 修改同目录模式切换、旧动态库清理或 Query 用例发现 | Windows、Linux、macOS |
| `RuntimeDeployment` | 修改运行库部署、搬移、RPATH 或 Framework 资源 | Linux、macOS |
| `ModularGameNativeModuleLibrary` | 修改原生模块库加载或 Query | Windows、Linux、macOS |
| `MonolithicModuleAndEngineHost` | 修改 Module 或 EngineHost 的跨模式行为 | Windows、Linux、macOS |

Matrix 和 Switch 由同一会话独占当前 Engine checkout 的两套 Game Release 生产根，并串行运行。两根先构建 `PanguEngineTargets`，正式验收使用干净 checkout 和默认 Git 版本锁。各专项的夹具和日志写入 `<平台 BuildRoot>/Tests/<专项名>/`。[构建系统专项命令](../../Tests/BuildSystem/README.md#模块链接模式专项) · [Module 专项命令](../../Tests/Module/README.md#game-模块与宿主专项)

双模式 ModuleManager 的历史覆盖和用例迁移见 [2026-11-06 验收记录](../../docs/superpowers/plans/2026-11-06-module-manager-link-modes-validation.md)。

Android/iOS 两模式除正式根编译，还须显式运行 Tests/BuildSystem/MobileLink/CrossCompileTests.cmake，检查真实 Runtime/业务 Query、动态依赖、目标架构和最小宿主最终链接；不运行交叉目标 GTest，不宣称设备 RTTI/动态卸载、打包或签名。Module 两模式六场景由独立基准构建树显式执行 dry run，新增常驻根成本保留在原计时区间，不混旧基线。
