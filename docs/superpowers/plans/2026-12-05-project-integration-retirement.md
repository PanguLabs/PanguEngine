# ProjectIntegration 退出 Engine Full 实施计划

> 执行者按任务勾选。逐任务委派使用 `superpowers:subagent-driven-development`，本会话直接实施使用 `superpowers:executing-plans`。执行方式由用户选定。

**目标**　在三个桌面宿主撤出全部 24 个旧注册名，保留仍有效的断言，并减少重复冷构建。

**架构**　OriginGame 复用 GameEntry、Deployment，并新增 BuildReuse。需要独占源码、特殊消费图或并发故障注入的契约通过 Engine 侧的显式脚本运行。每批按观测结果验收，再撤对应的 Full 注册。

**技术栈**　CMake 4.0+、CTest、Ninja、C++23/Clang、Python、PowerShell/Bash。

**规格**　[已批准的设计与逐项去向](../specs/2026-12-05-project-integration-retirement-design.md)。迁移已验收。2026-12-05 的 Full 基线登记 Windows 21 项、Ubuntu 17 项、macOS 20 项。三平台共同登记 17 项，Windows 专属 4 项，macOS 专属 3 项。

## 全局约束

- 新旧入口交替期间，每条有效断言都有可运行的接收方。删除需记录等效断言或契约废弃依据；保留平台条件、正反例、可观察的副作用及原适用链接模式。
- OriginGame 使用 `cmake -P`，生成物写入项目平台根的 `Tests/<专项名>/`。Engine 侧显式专项写入对应宿主的 Engine 测试根。每项从空工作目录独立运行；有状态的前后对照在同一轮、同一构建图内执行。
- Windows 使用 NTFS，Ubuntu 和 Mac 在共享源码上执行并使用各自本地 BuildRoot。真实绘制、加载、并发屏障、只读源码锁、macOS 无设备分支都沿用原判据。
- Engine Full 的注册、准备目标、子进程和聚合脚本都退出原专项。相邻的 PluginIntegration、Renderer、Meta、移动 mobile-link 保持各自有效覆盖。

## 评审重点

1. 名称消失后旧专项仍经子图或准备目标执行，任务 1 和 10 对照测试命令及目标依赖。
2. 暖构建掩盖跨项目重编，任务 2 对照对象、归档、编译输入和宿主时间戳。
3. 直接从原构建树加载依赖使坏包也能通过，任务 3 在隐藏源图后验证像素和已加载模块。
4. 失败路径改变索引、发布物或相邻项目，任务 4、6、9 对比操作前后的文件或 Git 索引。
5. 平台分支被合并掉或测试筛选得到空集合，任务 7、8 检查两种链接模式、macOS 分阶段证据以及实际运行的子用例。

## 文件与接口约定

下文 `PI/` 指 `Tests/BuildSystem/ProjectIntegration/`，`OG/` 指 `Projects/OriginGame/Tests/Desktop/`，`Contracts/` 指将新增的 `Tests/BuildSystem/ProjectContracts/`。旧文件使用基线名称。每个任务负责其行中列出的源文件、接收入口，以及共同的撤注册动作。

| 接口或文件 | 职责 |
| --- | --- |
| `OG/BuildReuseTests.cmake` | 新产品专项。与现有入口一样设置 `desktopTestName BuildReuse` 并复用 `DesktopTestSetup.cmake`。从仓库根用 `cmake -P Projects/OriginGame/Tests/Desktop/BuildReuseTests.cmake` 运行。 |
| `OG/GameEntryTests.cmake`、`OG/CheckEditorActivation.cmake`、`OG/ProjectDeploymentTests.cmake` | 复用已有 Editor、Game 和部署产物；仅增加确有差异的条件或断言。 |
| `Contracts/Run.cmake` | 新的显式入口，调用格式为 `cmake -Dcase=<名称> -P Tests/BuildSystem/ProjectContracts/Run.cmake`。仅接受各任务列明的 case；未知名称或不支持的平台返回非零。按 case 选择检查，禁止从 Full 调用。 |
| `Contracts/<case>.cmake` | 下表各通用 case 的实际检查。入口补齐原注册注入的 `PANGU_ENGINE_SOURCE_DIR`、`PANGU_SOURCE_ROOT`、测试根、Meta 宿主根、构建并行预算及原场景参数。需要分别验收的模式/阶段将名字附在根目录名后，例如 `Tests/BuildSystem.EcsWorld.Modular/`。根重置由实际场景执行一次，避免嵌套清空夹具。 |
| `Tests/BuildSystem/PluginIntegration/CMakeLists.txt`、`Tests/BuildSystem/TestInfrastructure/TestClassificationTests.cmake` | 前者按批撤注册和专属参数分支；后者同步更新必需条目，并在收尾时验证退出条件。 |
| 本计划的执行记录、`Tests/BuildSystem/README.md`、`OG/README.md` | 前者记录覆盖交接、验证与提交；两份 README 提供真实可调用的命令、平台条件和工作目录。 |

### 每批共用的验收动作

- [x] **基线与判据。** 执行任务 1 后，各批把旧入口的文件/位置、输入、预期结果、接收文件/目标及断言写入本计划的执行记录。深入被 include 的 CMake 与实际调用的 Python/C++。候选重复项逐条列出，不能把整行概述当作删除依据。
- [x] **验证接收入口。** 对照下列任务运行真实脚本。新增断言先用原有负例、故障注入或定向夹具变更证明它能发现错误，再恢复夹具并取得通过结果。记录平台、模式、退出状态及关键诊断；复用已测相同 tree 时遵循仓库规则。
- [x] **退出旧入口。** 按规格矩阵逐行结账。一项涉及多批时，保留尚未接替的断言及其注册。有完整证据后，在同一提交删除旧注册、专属超时/资源锁/准备依赖和分类测试中的对应期望。保留其他注册仍消费的共享函数。
- [x] **提交。** 执行 `git diff --check`，按任务暂存源码、文档和执行记录并提交。表中“可结账”均以该行全部断言交接完成为前提。

### 任务 1　固定基线与删除证据

- [x] 在各宿主记录平台、配置、链接模式、当前 tree 与 `ctest --preset <平台>-full --show-only=json-v1` 的测试名、命令、标签、依赖。用 `cmake --build --preset <平台>-full -- -n` 核对准备命令。基线比较使用相同配置及相同测试发现状态；保留非迁移项名称集合用于最终差集。
- [x] 从注册文件及原脚本建立规格中 24 行的断言记录，标记子阶段、Windows 专用驱动、macOS 拆分和实际运行的子测试。用 `git grep -n ProjectIntegration -- cmake Scripts Tests Projects .github` 查调用方，记录 mobile-link、Renderer 和嵌入分类入口。
- [x] 从已有 `command-times.tsv` 和 Ninja 日志记录能获得的冷配置数、构建目标、复用行为和耗时。缺失样本注明“未测”；空的旧 CTest 成本记录不参与节省时间估算。预期三平台源注册与上方清单一致，差异先追到条件或旧缓存。

### 任务 2　OriginGame 接收项目切换与构建复用

- [x] 新建 `OG/BuildReuseTests.cmake`。迁入 `PI/ExternalSwitchTests.cmake` 的实际清单枚举、共享宿主记录；从 `PI/NativeTargetsTests.cmake` 迁入显式清单与增删源码后的构建图变化。使用 `PI/SharedHostFixture.cmake` 的生产者/项目配置接口；相同宿主和配置只准备一次。
- [x] 把 `PI/SharedEditorTests.cmake`、`PI/SharedGameTests.cmake`、`PI/IncrementalBuildTests.cmake` 的产品侧检查按配置并入 BuildReuse。证明重复构建无额外动作、单文件与公开头的失效范围、C++ 与 Shader 分别变化的影响。保留外部 checkout 与隔离可写源码的场景，使用 GameEntry 的真实激活断言只抵扣相同前置条件的正例。
- [x] 在 Windows 将 `PI/MonolithicReuseTests.cmake`、`PI/MonolithicReuse.py` 的 OriginGame → X1Game → OriginGame 检查并入 BuildReuse；保留源目录和二进制目录分参、顶层目标、外部工程搬移、Catalog、实际归档/导出及部署执行。保留其对 `ProjectBuildOwnership.py` 中 Ninja 动作读取逻辑的依赖，后续移动时同步更新。
- [x] 三平台运行 BuildReuse；Windows 另核实两个项目共享 Engine 对象与归档的重复动作数为 0。若变动旧的激活断言，运行 `cmake -P Projects/OriginGame/Tests/Desktop/GameEntryTests.cmake`。记录节省的 Editor/Game 冷图并结账 MonolithicReuse，其余混合项转后续批次。

### 任务 3　OriginGame 接收部署与依赖闭包

- [x] 在 `OG/ProjectDeploymentTests.cmake` 使用现有 Modular/Monolithic 包，移入 ExternalSwitch 的身份篡改拒绝、SharedDeploy 的缺失候选和 no-op 部署、SharedGame 的私有 DLL 链及包内容隔离。需要不同模块形态时复用旧夹具，记录与现有搬移/加载断言的对应关系。
- [x] 在保持相同输入时对照部署文件字节与写入时间；恢复被移除的候选，再验证合法包。Windows 实际加载所选私有依赖，隐藏原图后运行；Linux/macOS 保留对应加载器和已有显示能力判据。
- [x] 三平台运行 `cmake -P Projects/OriginGame/Tests/Desktop/ProjectDeploymentTests.cmake`。Windows 把 SharedGame 的 C++/Shader 增量证据与任务 2 合并结账。将原生 Query 及二进制格式证据留给任务 7，外部模板默认根留给任务 5。

### 任务 4　包发现、项目清单与版本锁

- [x] 实现 `Contracts/Run.cmake` 和 `FindPackage.cmake`、`Manifest.cmake`、`EngineRevision.cmake` 三个 case。从 PI 的同名 Tests 脚本提取独立契约；相对 include、模板、工具和 `MyGame` 引用锚定原夹具的真实位置。读取当前宿主正式 BuildRoot，分别采用稳定的 `Tests/BuildSystem.<case>/`。
- [x] 清单检查比较明确的 JSON、错误输出和退出码，Linux 构造非法 UTF-8 文件名。包发现检查必选/可选来源、发现不触发 Engine 初始化及嵌入冲突。版本锁检查错误 SHA、子模块、覆盖、外部兄弟路径及 Git 索引前后状态，并接收 ExternalSwitch 的模板版本锁变体。SharedEditor 与 Ninja 启动器共用构建图的检查由任务 6 接收。
- [x] 对上述三个名称逐个执行 `cmake -Dcase=<名称> -P Tests/BuildSystem/ProjectContracts/Run.cmake`。未知名称必须报错；合法名称分别通过。确认消费者的严格锁仍有真实 checkout 证据后结账 FindPackage、Manifest、EngineRevision。

### 任务 5　布局、消费接口及嵌入项目

- [x] 实现 `Contracts/Layout.cmake`、`ConsumerConfigure.cmake`、`EmbeddedProject.cmake`。来源分别为 `PI/ProjectLayoutTests.cmake`、`ConsumerConfigureTests.cmake`、`ProjectIntegrationTests.cmake`；接收 NativeTargets 的导入/静态动态接口及 ExternalSwitch 的默认生产根。保留冷图配置时 Runtime 产物为空、双方 Meta 能力、ABI 拒绝先于业务对象生成、资源工具独立编译等断言。
- [x] Layout 用实际 CLI 检查 `--fresh`、旧 Native/cache、路径别名、所有者冲突及冲突后的文件完整性。EmbeddedProject 接受 `-DPANGU_PROJECT_TEST_STAGE=Base|Engine`，用独立根保留显式 Engine 单测发现、分类负例、默认所有者与测试关闭组合。服务宿主交叉断言与任务 6 对账。
- [x] 三平台分别运行 Layout、ConsumerConfigure、EmbeddedProject 的 Base/Engine 阶段。例如 `cmake -Dcase=EmbeddedProject -DPANGU_PROJECT_TEST_STAGE=Engine -P Tests/BuildSystem/ProjectContracts/Run.cmake`。验证嵌入场景调用的分类脚本与本批撤注册同步。结账 Layout、ConsumerConfigure、EmbeddedEngine、NativeTargets、ExternalSwitch；Base 在服务断言落实后结账。

### 任务 6　插件、宿主消费与增量

- [x] 实现 `Contracts/Plugins.cmake`、`HostConsumption.cmake`、`Incremental.cmake`。输入为 `PI/ProjectPluginsTests.cmake`、`PluginEnableTests.cmake`、`HostModuleConsumptionTests.cmake`、`IncrementalBuildTests.cmake` 及其 include 的 `PluginScaleTests.cmake`。合并兼容的配置准备，给可变宿主工具私有缓存。接收 SharedEditor 的扩展依赖、启动器查询、失败重配、Meta 升级与旧图保护。
- [x] 用 Game/Editor 和原有的两种链接模式检查显式 Catalog 的精确集合与顺序、宿主导入、未消费插件、传递 Helper、插件选择往返、Meta 能力发布/回滚。由 Incremental 验证工具或输入改变引起的重建、规模夹具数量及未启用的 CMake 入口没有执行。
- [x] 三平台逐个执行上述三个 case；Windows 核对 SharedEditor 独有的严格修订与 Ninja 查询行为。复核任务 2 的产品侧证据及 Base 服务宿主证据。结账 ProjectPlugins、PluginEnable、HostModuleConsumption、IncrementalBuild、SharedEditor、Base。

### 任务 7　原生模块部署与 ECS 消费

- [x] 从 `PI/SharedDeployTests.cmake`、`EcsWorldTests.cmake` 及 `EcsArtifactChecks.cmake` 提取 `Contracts/ModuleDeployment.cmake`、`EcsWorld.cmake`。沿用 `MyGame/EcsHost.cmake` 与现有 C++ 宿主。保留只有一个原生 Query 导出、和目标文件一致、PE/ELF/Mach-O、未消费模块隔离。
- [x] 三平台运行 ModuleDeployment，以及 `cmake -Dcase=EcsWorld -DPANGU_LINK_MODE=Modular -P Tests/BuildSystem/ProjectContracts/Run.cmake` 和对应的 Monolithic 命令。检查两个业务模块的直接/动态依赖、主程序导入及 Windows DLL 部署；实际运行宿主得到 `ECS Position binding and owner dtor preserved`。
- [x] 结合任务 3 的缺失候选、重复部署证据结账 SharedDeploy 和 EcsWorld。移动共享夹具、原生依赖解析 helper 与 mobile-link 入口保持原有路径和内容。

### 任务 8　测试归属和插件协作

- [x] 从 `PI/PluginTestOwnershipTests.cmake` 和 `PluginCollaborationTests.cmake` 实现 `Contracts/TestOwnership.cmake`、`PluginCollaboration.cmake`。保留原 CTest JSON 的名称/标签过滤、准备目标闭包、测试关闭负例与协作 C++ 行为检查。
- [x] Windows/Linux 执行 `cmake -Dcase=TestOwnership -DPANGU_OWNERSHIP_STAGE=All -P Tests/BuildSystem/ProjectContracts/Run.cmake`。macOS 将参数依次换为 Base、Project、Engine、Provider，各用独立冷根，保留原超时预算。另在三个宿主运行 PluginCollaboration，实际构建并以 `--no-tests=error` 执行 `^MyGamePluginCollaborationTests[.]`，确认选中且通过。
- [x] 删除旧 PluginTestOwnership、PluginTestOwnership.Project、PluginTestOwnership.Engine、PluginTestOwnership.Provider 和 PluginCollaboration 注册，并更新分类检查的 Darwin 分支。归属专项实跑核对其他引擎和项目测试的所有者过滤。

### 任务 9　Windows 构建所有权

- [x] 将 `PI/ProjectBuildOwnershipTests.cmake`、`ProjectBuildOwnership.py` 的专用部分接入 `Contracts/BuildOwnership.cmake`，更新任务 2 中的 Python 导入。保留旧原生 Ninja cache 迁移负例、真实生产与消费进程、屏障、configure 计数、不同配置并发、清理、注入失败、重试、取消与 Junction 目标保护。
- [x] Windows 运行 `cmake -Dcase=BuildOwnership -P Tests/BuildSystem/ProjectContracts/Run.cmake`。核对阻塞阶段写入计数不变、释放后有写入、失败和取消后可恢复、相邻项目快照完整。在本 case 执行最终包运行检查，结账 BuildOwnership。

### 任务 10　退出验收与收尾

- [x] 在 `TestClassificationTests.cmake` 保留现有非迁移必需项并断言 Engine Full 零个旧前缀。删除注册文件中剩余的专用分支和无调用的准备代码，保留仍登记三个 PluginIntegration 用例的 helper。对 `Renderer/Acceptance`、`PanguMeta`、OriginGame 和 `Scripts/build.*` 检查共享夹具的所有引用；只删除已无调用者的文件。
- [x] 每台宿主运行 `cmake --preset <平台>-tests`、`ctest --preset <平台>-full --show-only=json-v1`。相同发现状态下按名称集合验证 `after == before - retired_on_this_platform`；核对 `PluginIntegration.BuildToolConfigure` 和两个 Discovery 链接测试仍在。对比 Full 准备图、测试命令及被 include 的脚本，确认没有间接启动已退出的专项。
- [x] 运行 `ctest --preset <平台>-full -R '^TestInfrastructure[.]TestClassification$' --no-tests=error --output-on-failure`，并复验被本批改变的入口。更新 `Tests/README.md`、`Tests/BuildSystem/README.md`、`wiki/foundation/testing.md` 及受影响的构建规范。登记每项的接收命令、覆盖/删除凭据、实际平台结果、提交及可比的冷构建变化。

## 执行记录

### 任务 1 · 迁出前基线

在 `dae7e3d`（tree `5fda0ac5f2ef86bb51a49d4833236a920729a6b7`）读取三个正式 Engine 测试图。配置均为 Release / Modular。每项的命令、标签、锁、超时及依赖取自 CTest JSON。未构建的 GoogleTest 可显示为尚未发现，最终差集需对齐发现状态。

| 宿主 | Full 当前名数 | 旧名数 | 其他名数 | 现存旧项计时样本 |
| --- | ---: | ---: | ---: | --- |
| Windows | 350 | 21 | 329 | 6 份，40 条 configure 调用 |
| Linux | 104 | 17 | 87 | 4 份现役样本，另有已迁出的 EditorActivation 样本 |
| macOS | 110 | 20 | 90 | 4 份，55 条 configure 调用 |

三个 `PluginIntegration` 邻项均存在。Windows 的 Full Ninja dry-run 列出 415 个动作。Linux、macOS 的 dry-run 在尚未生成的 CXX.dd 处中止，改用各宿主 `ninja -t query PanguTestsFull` 与 `ninja -t commands PanguTestsFull` 核对准备目标及完整命令。三平台均无直接调用旧专项的准备命令。构建脚本 mobile-link 经 CrossCompileTests 启动；桌面 GameEntry、Deployment、Renderer、Meta 仍需共享夹具。嵌入 Engine 的分类检查依赖登记名称。

各宿主的历史计时来自不同轮次，configure 包含重配与预期失败。历史日志未记录每次配置前的目录状态，可比冷配置数与耗时节省未测。完整名称集合、Ninja 图及现存计时样本保留在本计划临时目录。

| 旧注册 | 旧脚本 / 子阶段 | 输入、主要判据与接收位置（待实跑） |
| --- | --- | --- |
| Base | `ProjectIntegrationTests.cmake` | 嵌入消费专项。保留 MyGame 顶层所有权、Probe 实际构建运行、Project 测试默认可见性与关闭测试的行为；服务宿主断言与 HostModuleConsumption 对照合并。 |
| BuildOwnership | `ProjectBuildOwnershipTests.cmake` | 独立所有权专项。保留真实构建进程、部署与重配屏障、不同配置并发、纯清理、失败重试、Junction 拒绝、取消后恢复；Deployment 可承接相同包形态的最终运行观测。 |
| ConsumerConfigure | `ConsumerConfigureTests.cmake` | 通用消费专项。保留冷配置不产出 Runtime 二进制、内外项目共享 Meta 能力、ABI/编译选项转发的正反例、拒绝先于业务对象生成及资源工具例外。 |
| EcsWorld | `EcsWorldTests.cmake` | 独立 ECS 项目消费专项。用两个业务模块实际检查共享 World、类型绑定和所有者析构，再检查 Modular/Monolithic 的 flecs 依赖、宿主导入与 DLL 部署。 |
| EmbeddedEngine | `ProjectIntegrationTests.cmake` | 与 Base 共用脚本的独立 Engine 阶段。保留显式启用 Engine 单测、实际发现/准备、未分类测试拒绝；正负例用独立配置根。 |
| EngineRevision | `EngineRevisionTests.cmake` | 通用版本锁专项。保留错误修订、脏树、子模块、显式覆盖、外部兄弟项目严格校验，以及 Git 索引字节/状态的只读检查。 |
| ExternalSwitch | `ExternalSwitchTests.cmake` | BuildReuse 检查按实际清单枚举项目、共享 Editor 的 Ninja 动作、时间戳与编译数据库；Deployment 承接移包、独立启动和身份篡改拒绝；默认生产根与外部模板严格锁由消费/版本锁专项承接。 |
| FindPackage | `FindPackageTests.cmake` | 通用包发现专项。保留必选/可选、无效来源、只发现时不初始化 Engine、嵌入根所有权冲突和拒绝后原图完好。 |
| HostModuleConsumption | `HostModuleConsumptionTests.cmake` | 宿主与插件专项。保留 Game/Editor 在两种链接模式下各自的候选集合与顺序、业务库导入边和未消费插件的构建隔离。 |
| IncrementalBuild | `IncrementalBuildTests.cmake` | 产品侧的源码、插件、模式回切交给 BuildReuse；工具自身变化触发重建、禁用插件不会执行及被 include 的 PluginScale 大数量清单检查归通用专项。 |
| Layout | `ProjectLayoutTests.cmake` | 通用布局专项。保留 CLI 归一化、正式与嵌入根归属、旧 cache/Native 子目录、`--fresh` 预检、默认 Kind、冲突后文件完整性。沿用各宿主的正式根规则。 |
| Manifest | `ManifestTests.cmake` | 宿主工具的清单测试或独立清单专项。覆盖自动发现、显式选择、默认值、身份冲突和错误路径；Linux 继续检查非法 UTF-8 路径及无部分输出。 |
| MonolithicReuse | `MonolithicReuseTests.cmake` | BuildReuse 用隔离 Engine 和外部项目验证 OriginGame → X1Game → OriginGame。比较 Ninja 对象与归档动作、双方编译输入、独立 Catalog、顶层目标、链接库和可运行部署。 |
| NativeTargets | `NativeTargetsTests.cmake` | BuildReuse 检查所选项目与宿主目标、产物和模块隔离，保留新增/移除源码及切换显式清单后的图更新；导入目标和静态/动态接口交给消费专项。 |
| PluginCollaboration | `PluginCollaborationTests.cmake` | 插件协作专项，直接构建并运行 `MyGamePluginCollaborationTests` 的实际行为测试。可复用兼容的 Monolithic 插件图，独立调用也能准备夹具。 |
| PluginEnable | `PluginEnableTests.cmake` | 插件专项覆盖显式消费、独立 Engine 选择与回切、未消费目标隔离、失败后的发布回滚、传递依赖、Meta 能力更新及旧能力清退。 |
| PluginTestOwnership | `PluginTestOwnershipTests.cmake` | 测试归属专项。保留启停组合、注册清单、准备目标依赖与真实执行。Windows/Linux 保留原 All 阶段所涵盖的行为，macOS 保留 Base。 |
| PluginTestOwnership.Engine | `PluginTestOwnershipTests.cmake` | 同上，Engine 阶段保留其独立冷根与原有耗时预算。 |
| PluginTestOwnership.Project | `PluginTestOwnershipTests.cmake` | 独立测试归属专项的 Project 阶段。保留原阶段的冷根、目标和发现断言。 |
| PluginTestOwnership.Provider | `PluginTestOwnershipTests.cmake` | 同上，Provider 阶段保留其独立准备、依赖与运行检查。 |
| ProjectPlugins | `ProjectPluginsTests.cmake` | 插件专项覆盖按项目和 Game/Editor 选择插件、目标依赖与静态 Catalog 内容；GameEntry 已有的激活检查可承接其中运行态断言。 |
| SharedDeploy | `SharedDeployTests.cmake` | Deployment 承接运行时缺失候选及重复部署；原生 Query 的生成与唯一导出、目标文件字节一致、PE/ELF/Mach-O 及未消费模块隔离保留在模块部署专项，直到 Deployment 能提供同等观测。 |
| SharedEditor | `SharedEditorTests.cmake` | GameEntry 承接已有激活正例；BuildReuse 承接共享编辑器、私有扩展、真正的 no-op、单文件与公开头失效范围；版本锁、启动器查询、失败重配和 Meta 工具升级的隔离归通用专项。 |
| SharedGame | `SharedGameTests.cmake` | Deployment 承接搬移后实际画面及加载、模块和私有依赖闭包、包内项目隔离；BuildReuse 承接分别修改 C++ 与 Shader 后的编译/着色器隔离。 |

PluginCollaboration 真实筛选 `^MyGamePluginCollaborationTests[.]` 并执行 `ProjectPluginCollaboration.RegistersProviderFirst`。EcsWorld 还核对两个 Host 的存活、回滚、World 清理与 Modular 卸载顺序。MonolithicReuse.py 检查两方编译数据库、真实归档成员及 D3D12 导出；ProjectBuildOwnership.py 在进程屏障两侧比较 Ninja 动作与相邻项目快照。上述行为仍由旧入口保护。

### 任务 2 · 构建复用交接

从空的项目测试目录运行 `cmake -P Projects/OriginGame/Tests/Desktop/BuildReuseTests.cmake`，Windows、Ubuntu、macOS 全部退出 0。三机均使用 Release，严格修订锁启用（PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF）。Ubuntu、macOS 对共享 TheForge 子模块按该 Windows checkout 的 CRLF 规则读取，Git 只读检查返回干净。

| 旧位置与输入 | 接收检查与实际结果 |
| --- | --- |
| ExternalSwitch 的共享 Editor 和实际项目清单 | CheckSharedEditorBuild 枚举并实际启动各项目，切换前后的宿主时间戳、Ninja 动作与编译数据库相同。接收夹具按宿主查找规则生成 Project.run.json。合法 X2 清单通过，注入 OriginGame DLL 引用时拒绝。 |
| NativeTargets 的 Game、Editor 和显式清单 | CheckNativeProjectTargets 检查碰撞名称与 OFF 模块、目标隔离和产物。增加 Additional.cpp 生成对象，删除后退出 Ninja 图。相邻 X2Game 带编译错误时单选 Origin 通过，构建整个 Editor 命中 X2_neighbor_must_fail。Custom.toml 从 Before 改为 After 后编出新模块。 |
| IncrementalBuild 的私有翻译单元、插件和链接模式 | CheckPluginBuildReuse 在同一目录往返 Modular → Monolithic → Modular。未消费或禁用的插件源码变更仍为 no-op，已消费源码变更只影响 Gameplay。工具失效及插件规模仍在旧项。 |
| Windows SharedEditor、SharedGame 的产品增量 | CheckWritableEditorBuild 核对源码修改、真实激活、未变的相邻 DLL 和宿主时间戳，以及公开头的跨图重编。CheckGameBuildInputs 分别验证 C++ 和 Shader 的内容散列、另一侧时间戳和相邻项目产物。 |
| Windows MonolithicReuse 的完整 A → B → A | CheckMonolithicReuse 与 MonolithicReuse.py 验证预热的 5 个对象和 1 个归档，再验证 90 个对象和 10 个归档，两次切换与回切均无重复动作。B 补建 Physics 与 PhysicsLabel。检查包括外部项目搬移、顶层目标、独立编译输入、Catalog、归档成员、D3D12 导出、资源隔离和部署执行。 |

初版 Windows 实跑对只读共享 Editor 和可写 Editor 各准备一张冷生产图。合并后的实跑复用同一张可写生产图，清单切换后继续验证失效范围，减少一张冷 Editor 图。旧 Windows MonolithicReuse 历史样本记录 12 条命令合计 1043.5 秒，未用它估算新实现的耗时节省。仅结账 MonolithicReuse；混合项的其他断言随所属任务结账。共享宿主接口提交 `eac0fd0`。 Windows Full 从 350 项变为 349 项，名称集合仅减少 MonolithicReuse。

### 任务 3 · 部署与依赖闭包

接收方见 `ProjectDeploymentTests.cmake`、`PrepareWindowsDeployment.cmake` 和 `CheckDeploymentFiles.cmake`。在同一轮构建中重复部署，逐文件核对相对路径、SHA-256 和写入时间。搬走包并隐藏原图后，Modular 移除清单所指的游戏模块并核对拒绝路径，Monolithic 分别篡改项目名和游戏模块 ID，随后恢复并实际运行合法包。原 SharedDeploy 中由 ModuleManager 启动候选的负例仍保留，产品包会在更早的清单检查处拒绝缺失文件。

Windows 的内置、外部项目共享 Game 生产图。外部包的 PE 导入链分别为 FixtureEnginePhysics → FixtureGameBackend、PanguGame-X1Game → FixtureAdapter → FixtureBridge → FixtureLeaf。按实际加载路径检查这五个夹具 DLL，并在隐藏原图后分别采集内置包与外部绿色 Shader 包的画面。观察器负例在日志缺失时报告 FixtureAdapter，加入包内镜像记录后同一包通过。业务模块切换同时核对旧 DLL 清退、用户文件保留与资源布局。

接收方提交 `f05756b`。Windows 首轮 DXC 无法写入 260 字符的临时 Shader 路径。复用 Fixture 根后路径为 252 字符，修复提交 `f1d9af9`。该修订的 Windows 正式 Deployment 入口从空目录运行通过，包括原生和外部 Modular 包、Monolithic 包。macOS 的两种模式均通过加载与无 Metal 设备时的 Open 失败和退出检查。

Ubuntu 两种模式均从空目录构建并通过重复部署的逐文件比对。独立包副本通过缺失候选、身份篡改和恢复验证。首次图形运行发现 NVIDIA 内核模块为 580.178.04，系统用户态库为 580.196.07。复验从本机 APT 缓存解包匹配的 580.178.04，仅让验收进程使用该驱动。以源图仍处于隐藏状态的原包运行仓库 Wayland 观察器，两种模式均在 GTX 1050 Ti 上通过初始、切换和缩放后的像素检查，Modular 请求呈现 124 次，Monolithic 请求呈现 122 次，均由合成器关闭并以 0 退出。加载跟踪核对包内 Pangu 镜像、系统库和有来源记录的临时 NVIDIA 镜像。Ubuntu 的构建、坏包拒绝与图形复验分步完成，未重启真机或更改系统驱动。

Ubuntu 重启后在 `a138d26` 上以系统 NVIDIA 580.196.07 和内核 7.0.0-44-generic 从空目录重跑 `cmake -P Projects/OriginGame/Tests/Desktop/ProjectDeploymentTests.cmake`。当前物理座席停在登录界面，默认 SSH 进程无权打开 NVIDIA render 节点。用原用户和仅对本轮进程生效的 render 组运行独立 Wayland 合成器与验收入口，未更改设备 ACL 或账号组成员。正式入口以 0 退出，Modular 与 Monolithic 分别完成 123、125 次呈现请求，均通过取色、缩放、候选或身份拒绝、恢复与包内加载检查。两种模式都实际使用 GTX 1050 Ti 和系统路径下的 NVIDIA Vulkan 驱动。

Ubuntu 登录 GNOME Wayland 后，在 `fb1738f` 用普通 `moozen` 用户和系统驱动从空目录复跑，正式入口退出 0。Modular 与 Monolithic 分别完成 125、127 次呈现请求。macOS 的验收修订为 `f05756b`，之后 Deployment 的唯一脚本变更限于 Windows 的 DXC 夹具路径。

结合任务 2 的 C++ 和 Shader 分别失效检查，撤销 Windows `ProjectIntegration.SharedGame` 注册。SharedDeploy 和 ExternalSwitch 的剩余断言分别由任务 7 和任务 5 结账。

### 任务 4 · 包发现、项目清单与版本锁

接收方提交 `f22f914`。Windows、Ubuntu 和 macOS 分别运行 `Run.cmake` 的 FindPackage、Manifest、EngineRevision，九次均退出 0。FindPackage 保留必选与可选的查找结果、初始化边界、嵌入冲突与原图不变。Manifest 保留原 JSON、退出码和诊断，Ubuntu 执行非法 UTF-8 文件名及无部分输出检查。EngineRevision 保留临时仓库的修订、子模块、显式覆盖、外部兄弟路径和索引 SHA-256 对照，并在真实 Engine checkout 上验证正确锁、错误 checkout、覆盖为空和未设置时的模板拒绝。未知 case 返回非零。

撤销 FindPackage、Manifest、EngineRevision 三个旧注册。SharedEditor 的 Ninja 查询和严格锁拒绝依赖同一可写生产图，保留在原入口，随任务 6 一起迁移。

### 任务 5 · 布局、消费接口及嵌入项目

接收方初版提交 `b7a3a38`。三台宿主的 Layout 与 EmbeddedProject Base、Engine 全部退出 0。Engine 真实准备 Full 并执行分类，三台宿主的正例、未分类负例和恢复退出码均为 0、8、0。Ubuntu 首次 Engine 运行期间主机断线，重新连通后从空的测试单元重跑通过。

ConsumerConfigure 先核对空生产图、内外项目的 Meta 请求、ABI 拒绝发生在业务对象生成前以及资源工具例外。随后在同一 Modular Engine 生产图检查原生导入和 SDK 的配置映射、私有链接及运行，再在 Monolithic 图核对静态导入。首轮新增复用因 Meta 工具源码路径拼写不同被宿主缓存拒绝。统一到真实工具源码后，三台宿主以修正后的同一用例脚本从空目录重跑，均退出 0。逐台对比验收脚本和正式 case，差异仅为 include 目录的等价展开。

ExternalSwitch 的外部 X2Game 正例在一个默认 Monolithic 生产图中先运行独立 Game，再构建并搬移 Deploy，减少一张冷生产图。三台宿主核对默认根、Foundation 归属、相邻目标隔离、包启动和关闭。Windows 实际观察到 `game External present requested`。错误 checkout 与关闭覆盖的严格锁由任务 4 承接，公开产品包的身份篡改由任务 3 承接。

提交 `4139f84` 撤销本批五条旧注册。三台宿主重配后的 Full 列表相较任务 4 各减少这五项，Windows 保留 340 项、Ubuntu 保留 96 项、macOS 保留 102 项。三台宿主在已准备的嵌入 Engine 图上重配并重新执行 `TestInfrastructure.TestClassification`，均为 1/1 通过。Base 保留旧注册供任务 6 对账。

### 任务 6 · 插件、宿主消费与增量

接收方提交 `4aca686`。Windows、Ubuntu 和 macOS 分别从空目录运行 Plugins、HostConsumption 和 Incremental，九次均退出 0。Ubuntu 首次运行期间系统关机并重新启动，SSH 恢复后串行重跑三项通过。

Plugins 共用一次 MyGame 夹具准备，保留实际项目和 Game/Editor 的选择、Catalog、传递 Helper、未消费目标、Meta 能力发布与失败回滚。HostConsumption 实际运行四组 Game/Editor × Modular/Monolithic 宿主，检查候选精确集合、注册顺序、导入以及资源插件负例。Base 的项目测试开关和服务宿主仍由已通过三台宿主验收的 EmbeddedProject Base 执行。

Windows 的 HostConsumption 另建可写共享 Editor 图，验证扩展依赖、失败重配前后的 Dialogue 产物、严格版本锁和 Ninja 查询等价性、Meta 能力升级、公开头失效与环境冲突。旧 SharedEditor 的产品激活、单文件改动和时间戳对照由任务 2 承接。Incremental 保留工具源码重编、禁用输入的正反例、Windows 工具失败恢复及 0/10/100 插件规模检查。产品链接模式往返由任务 2 的同一项目图覆盖，通用增量专项省去重复的 ModeSwitch 准备图。

撤销五条三平台旧注册和 Windows 专有的 SharedEditor。与相同发现状态的基线对照后，Full 保留 Windows 334、Ubuntu 91、macOS 97 项，三个 PluginIntegration 邻项均在。

### 任务 7 · 原生模块部署与 ECS 消费

接收方提交 `786e0b1`。三平台的 `ModuleDeployment` 均验证唯一原生 Query、目标文件与包内容 SHA-256 一致、PE/ELF/Mach-O 标识、未消费模块隔离、ModuleManager 开始阶段缺失候选的拒绝与恢复，以及重复部署 no-op。它与任务 3 的产品坏包及搬移观测共同承接 SharedDeploy。

`EcsWorld` 在三个宿主各自运行 Modular 和 Monolithic，六次均出现 `ECS Position binding and owner dtor preserved`。同一 Host 中两个业务模块共享 World，实际运行覆盖组件与枚举绑定、第二 Host、回滚和销毁。Modular 核对 flecs 导入与加载，Windows 比对部署的 DLL，三个宿主都观察到 World 清理先于卸载。Monolithic 核对最终链接符号和无动态 ECS/flecs 依赖。两个模式使用独立测试根，移动调用仍使用原 `EcsArtifactChecks.cmake`。

撤销 SharedDeploy 和 EcsWorld。三台宿主重配后的 Full 名称仅减少这两项，保留 Windows 332、Ubuntu 89、macOS 95 项。

### 任务 8 · 测试归属与插件协作

接收方提交 `07a8637`。Windows/Ubuntu 的 TestOwnership All 与 macOS 的 Base、Project、Engine、Provider 均退出 0。macOS 四个阶段使用独立冷根，Engine 保留 1500 秒监督，其余阶段保留 900 秒。场景保留 CTest 名称和 owner 标签矩阵、项目准备目标闭包、关闭测试时零注册、Engine Fast 实际准备及 Provider 独立消费者运行。

三个宿主的 PluginCollaboration 均构建真实测试目标，使用 `--no-tests=error` 筛选并执行 `MyGamePluginCollaborationTests.ProjectPluginCollaboration.RegistersProviderFirst`，结果各为 1/1。撤出 PluginTestOwnership、macOS 的三个追加阶段和 PluginCollaboration。

Full 名称差集与基线一致。Ubuntu 和 macOS 的旧注册已全部撤出，分别保留 87 和 90 项。Windows 保留 330 项，余下的旧注册为 BuildOwnership。

### 任务 9 · Windows 构建所有权

接收方提交 `8091983`。Windows 从空目录运行 BuildOwnership，退出 0。真实进程的构建与部署屏障、旧 Native cache 拒绝、配置计数、不同配置并发、清理、注入失败与重试、取消与恢复、Junction 拒绝和相邻项目快照全部通过。最终用本轮产出的 Release Modular 包采集真实画面，正常退出，121 次呈现请求且无跳过帧。macOS 的同名命令返回 Windows 宿主要求。

Ninja 日志解析抽到共享 `NinjaActions.py`。Windows BuildReuse 使用原始输入和当前观察器重放，三次比较均为 0 个重复动作。Android 两个脚本的导入和三个实际 Ninja 日志的解析结果与迁移前一致。撤出 Windows 的最后一个旧注册 BuildOwnership。

### 任务 10 · 退出验收

在相同的 GoogleTest 发现状态下，Windows、Ubuntu、macOS 的 Full 名称集合分别恰好减少 21、17、20 项，保留 329、87、90 项。三个 PluginIntegration 邻项全部存在。Windows 的 Ninja dry-run 通过，Ubuntu 与 macOS 的 dry-run 与基线一样在尚未生成的 `PanguFatalNativeTestTermination.dir/CXX.dd` 处停止。三台宿主均以 `ninja -t query`、`ninja -t commands` 核对 Full 准备闭包，再对照 CTest 命令，未发现旧场景或接收专项的调用。

分类守卫使用带合法 owner、标签和预算的旧前缀夹具验证。首轮未识别旧注册，加入守卫后在检查新旧注册差集之前明确拒绝该用例。核对 Renderer、Meta、OriginGame 与移动构建脚本的调用方后，仅删除三个无调用的旧脚本。共享 MyGame、宿主、依赖解析与 mobile-link 夹具仍由现有入口使用。

2026-12-06 在 `ad67def`（tree `0dfd76b41865c8299da91f46b9f9efdb6613931d`）运行三台宿主的正式 Full 构建。三个分类测试各 1/1。构建后 GoogleTest 完成发现，实际执行数量与迁出前相同发现状态的名称差集分开记录。

| 宿主 | Full 与补验 |
| --- | --- |
| Windows | Full 329/329 通过 |
| Ubuntu | 首轮 Full 324/325。唯一失败为 `Renderer.DesktopFrame` 的 `grim` 取色 5 秒超时。依[Linux 桌面验收说明](../../../Tests/Renderer/README.md#索引网格变换的-linux-桌面验收)使用独立 Mutter 虚拟显示和 Vulkan 嵌套合成器，定向 CTest 1/1。采到 720×480 `#3F99C8` 与 560×360 `#FF0000`，125 次呈现后由合成器关闭并以 0 退出。 |
| macOS | Full 325 项通过，1 项跳过。`Renderer.DesktopFrame` 记录 Metal 不可用时的 Open 失败及正常退出，CTest 按预设规则跳过真实呈现。 |

本次实测合并一张 Windows 冷 Editor 生产图和一张外部 X2Game 冷 Monolithic 生产图。通用 Incremental 使用 BuildReuse 已验证的模式往返，省去重复的 ModeSwitch 准备图。各宿主的历史计时与冷根状态无法直接配对，节省量以复用的构建图记录。

### 整分支评审

独立评审核对 `a14ebe8..ad67def` 与逐项规格，未发现本次迁移的覆盖缺口、间接 Full 接线或需要修正的实现问题。评审指出两项早于本计划基线的分支问题。

- `2316759` 将六个 Game CTest 别名指向固定的 Engine 测试图。使用 Monolithic 别名时，已有 Editor/Modular 图可能给出与请求模式不符的通过结果。修正涉及公开 preset 与测试图布局。
- `54e7368` 用小写及下划线生成 Android ID。`Demo-Game` 与 `Demo_Game` 都映射到 `org.panguengine.demo_game`。同签名时应用可能被替换，异签名时并装会失败。修正涉及现有安装身份与兼容策略。

两个问题按既有分支行为归档，本次迁移保持相关契约边界。Ubuntu 首轮取色失败及验证环境的结论以本文中的实际重跑证据为准。
