# Module 构建专项按需执行实施计划

> **执行方式**　按任务勾选步骤。逐任务独立评审使用 `superpowers:subagent-driven-development`，本会话直接执行使用 `superpowers:executing-plans`。

**目标**　五项构建回归通过独立的 `cmake -P` 命令运行，Engine Full 移除对应外层入口。Matrix 和 Switch 消费预建 Engine 库。

**架构**　独立脚本从仓库位置解析源码根和宿主 BuildRoot，沿用现有夹具和日志。两个链接模式专项共享调用方指定的 Game 生产根，各自拥有消费项目工作目录。两个 Module 专项继续在独立 Engine 测试图中执行原生用例。

**技术栈**　CMake 4.0+、Ninja、Clang、Git、CTest。**规格**　[已确认设计](../specs/2026-12-09-module-build-tests-design.md)，基线提交 `802fe23`。

## 全局约束

- 五项从 Engine 的注册、准备目标和 Full 调度路径移出。夹具内的 CTest 发现、选择表达式、非空检查和实际运行属于测试内容。
- 生产根为相同 Engine checkout 的宿主 `Game/Release`，分别为 `Modular`、`Monolithic`。接受日常构建目录和专用验收目录。调用会话独占两根，按顺序运行 Matrix、Switch；使用现有 Project 启动器的构建锁和增量更新逻辑。
- 正式验收使用干净 checkout 和严格 Git 版本锁；本地开发可显式指定 `-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=ON`。
- 每项结果放在 `<平台 BuildRoot>/Tests/<专项名>/`，使用现有目录所有权校验和并行预算。Windows 使用仓库 NTFS；Ubuntu 和 macOS 通过共享源码运行，构建分别使用 ext4 和 APFS。

## 评审重点

1. 传入缺失、互换或属于其他 checkout 的生产根时，脚本在配置消费项目前指出错误，用户产物不被测试目录重置波及（任务 3）。
2. 两个模式使用同一 Project 配置根往返时，动态库、用户文件及 Query 用例发现均符合当前模式（任务 3）。
3. 正式版本锁、本地覆盖与热构建复用可分别验证。消费图没有 Runtime 源码和生产根没有重编 Runtime 是两项不同的检查（任务 3、4）。
4. Linux/macOS 部署夹具在原构建目录移开后仍可运行；macOS 的 Framework 资源及用户替换文件保留原有断言（任务 1）。
5. 移除旧注册后，分类测试仍保护 Monolithic 的 `ScopeDestructor`；两个新 Module 专项实际选中的原生测试集合非空（任务 2、4）。

## 文件分工

| 位置 | 交付内容 |
| --- | --- |
| `Tests/BuildSystem/Fixtures/StandaloneBuildTest.cmake`（新增） | 五个脚本共用的宿主目录初始化，复用同目录 `ProjectTestHelpers.cmake` |
| `Tests/BuildSystem/RuntimeDeployment/`（迁入） | 部署测试入口和独立 C 夹具 |
| `Tests/Module/` | 两个改名后的入口、Module 专项运行说明 |
| `Tests/BuildSystem/ModuleLinkModes/` | Matrix、Switch、默认模式检查及消费夹具；随迁移逐步移除外层注册 |
| `Tests/CMakeLists.txt`、`Tests/BuildSystem/TestInfrastructure/TestClassificationTests.cmake` | 根目录接线、CTest 清单断言 |
| `Tests/README.md`、`Tests/BuildSystem/README.md`、`wiki/foundation/testing.md`、`wiki/core/module-api.md` | 当前运行入口、覆盖范围、产物和手动触发条件 |

### 任务 1　独立运行 RuntimeDeployment

**接口**　各入口在脚本作用域设置 `unit` 为规格中的专项名，然后包含 `StandaloneBuildTest.cmake`。该文件由自身位置定位仓库，提供 `PANGU_ENGINE_SOURCE_DIR`、`PANGU_SOURCE_ROOT`、`PANGU_TEST_ROOT`、`PANGU_META_HOST_BUILD_ROOT`、`projectCompilerArgs` 和现有 `_pangu_run_project_command(PASS|FAIL diagnostic ...)`。

- [x] 在现有分类测试的 `seen` 清单上加入精确名称断言：`RuntimeDeployment IN_LIST seen` 时失败。在 Linux 或 macOS 用下文的分类命令复现旧注册。
- [x] 实现上述初始化，参照 `Tests/BuildSystem/ProjectContracts/Run.cmake` 调用 `pangu_engine_platform_build_root`。宿主工具根采用 `<平台 BuildRoot>/Tests`，将测试根设为其下的 `<unit>`。共用文件包含 `ProjectTestHelpers.cmake`，沿用 Windows 的默认预算 4 及显式值优先级。由各入口在平台和输入根校验后调用 `_pangu_begin_test_run("${PANGU_TEST_ROOT}")`，再生成夹具。
- [x] 将 `ModuleLinkModes/RuntimeDeploymentTests.cmake` 移至 `Tests/BuildSystem/RuntimeDeployment/RuntimeDeploymentTests.cmake`，将原 `RuntimeDeployment/CMakeLists.txt` 夹具移至新入口旁的 `Fixture/CMakeLists.txt`。修正脚本内**所有**配置夹具的 `-S` 参数。入口先校验 Linux/macOS 宿主，再初始化工作目录。使用上述命令执行器和 `projectCompilerArgs`，移除旧目录中该项的注册段。
- [x] 在 Ubuntu 和 macOS 从仓库根运行 `cmake -P Tests/BuildSystem/RuntimeDeployment/RuntimeDeploymentTests.cmake`。预期退出 0、工作目录包含 `commands.log` 和 `command-times.tsv`，搬移、RPATH、Framework 等适用分支实际执行；Windows 显式调用应给出平台诊断。重新生成测试图后复验分类。
- [x] 在 `Tests/BuildSystem/README.md` 记录运行命令和适用平台。提交 `test: 将运行库部署回归迁为独立专项`。

### 任务 2　将两个 Game 回归迁到 Module

**接口**　从仓库根直接执行以下命令。两个入口都使用任务 1 的初始化，`unit` 分别为 `ModularGameNativeModuleLibrary` 和 `MonolithicModuleAndEngineHost`。

```sh
cmake -P Tests/Module/ModularGameNativeModuleLibraryTests.cmake
cmake -P Tests/Module/MonolithicModuleAndEngineHostTests.cmake
```

- [x] 扩展分类断言，使 `ModuleSharedProject`、`ModuleRegression` 及以上两个新专项名出现在外层清单时失败。移除 Modular 图对 `ModuleRegression` 的 required 要求，保留 Monolithic 图对 `ScopeDestructor` 的要求。在原 Modular 注册上复现失败。
- [x] 将 `ModuleLinkModes/SharedProjectTests.cmake`、`ModuleLinkModes/ModuleRegressionTests.cmake` 分别迁为上列脚本。设置 CMake 4.0 策略、共用命令执行器、宿主工具根和编译参数。移除对应的两组注册与资源锁，以及两个脚本里的防递归参数 `PANGU_TEST_MODULE_MATRIX_CHILD`。
- [x] 运行两个命令。Modular 须构建 `PanguNativeModuleLibraryTests` 及所需 DLL/共享库夹具，运行 `^PanguNativeModuleLibraryTests[.]`。Monolithic 须沿用原脚本的构建目标清单和两个 `-L` 条件 `^area[.](module|engine-host)$`、`^run.precommit$`。核对各自日志中选中测试非空且全部通过。
- [x] 更新 `Tests/Module/README.md`、`Tests/README.md` 和 `wiki/core/module-api.md` 的现行自动补跑说明，记录新入口与手动触发时机。提交 `test: 将模块库和宿主回归迁为独立专项`。

### 任务 3　让 Matrix 和 Switch 消费两套预建库

**接口**　两个必填 CMake 路径参数为 `PANGU_MODULAR_ENGINE_BUILD_ROOT` 和 `PANGU_MONOLITHIC_ENGINE_BUILD_ROOT`，分别指向完整的 Game Modular Release 和 Game Monolithic Release 生产根。两个脚本接受同一套参数。工作目录名采用 `ModuleLinkModeMatrix` 和 `ModuleLinkModeSwitch`。

- [x] 扩展分类断言以拒绝两个旧外层名称。用旧清单复现。用现有夹具建立热构建基线时，分别记录**生产根**和**消费根**；后续需证明生产根来自传入参数。
- [x] 修改 `ModeMatrixTests.cmake`、`ModeSwitchTests.cmake` 和 `Helpers.cmake`。连接共用初始化，复用 `_pangu_read_fixture_engine_head` 写入测试项目的 `Engine.commit`。保留项目夹具复制和 X2Game 源码准备，用真实 checkout 配合其生产根替换测试专用的 `FixtureEngine`、临时 Git 提交及两套私有 Engine 构建。将实际覆盖开关传给消费项目。
- [x] 在初始化消费图前只读检查两个输入根。核对真实路径、已有 CMake cache 的源码归属、宿主、`PANGU_TARGET_KIND=Game`、`CMAKE_BUILD_TYPE=Release`、相应的 `PANGU_LINK_MODE` 和生产图身份。生产根必须位于该专项会重置的目录之外，在重置前检查路径重叠。用缺参、两根互换、其他 checkout 的根做定向验证，预期非零退出且未配置错误的根。用现有 `pangu_validate_project_lock` 路径验证严格模式与显式本地覆盖。
- [x] 在 `_pangu_configure_link_mode_fixture(name expected diagnostic ...)` 按场景的期望模式选择生产根，保留传给夹具的原始配置值，以便空值、大小写错误、父项目选项和不匹配库类型仍走原断言。成功配置后复用 `Tests/BuildSystem/Fixtures/CheckProjectConsumerGraph.cmake` 的 `_pangu_check_project_consumer_graph(binary producer)`，继续检查生产图 Query 编译数量。保持二次构建的 `no work to do`、部署清理和发现断言。
- [x] 删除现已清空的 `Tests/BuildSystem/ModuleLinkModes/CMakeLists.txt` 和 `Tests/CMakeLists.txt` 中唯一的对应 `add_subdirectory`。保留消费夹具的 `enable_testing()` 和内部测试。更新 BuildSystem README 的预构建、独占和按需运行命令。
- [x] 按下节预备命令串行运行 Matrix、Switch。用当轮各自的 `commands.log` 确认使用两套预期生产根、消费夹具实际构建、正反例通过；核对生产 Ninja 日志在执行前后的 Runtime 对象编译记录，允许配置刷新。输入已就绪时预期新增 Runtime 编译为零。提交 `test: 链接模式专项复用预建引擎库`。

### 任务 4　三桌面验收与文档收尾

**接口**　以下为 Windows PowerShell 的完整命令。从仓库根运行。Ubuntu、macOS 使用相同预设后缀和相同 CMake 参数，分别将前缀换为 `linux`、`macos`，将 `$game` 设为 `$HOME/PanguEngineBuild/Linux/Game`、`$HOME/PanguEngineBuild/macOS/Game`。

```powershell
cmake --preset windows-game-modular
cmake --build --preset windows-game-modular --target PanguEngineTargets
cmake --preset windows-game-monolithic
cmake --build --preset windows-game-monolithic --target PanguEngineTargets
$game = 'D:/Git/PanguEngine/Build/Windows/Game'
$roots = @("-DPANGU_MODULAR_ENGINE_BUILD_ROOT=$game/Modular/Release", "-DPANGU_MONOLITHIC_ENGINE_BUILD_ROOT=$game/Monolithic/Release")
cmake @roots -P Tests/BuildSystem/ModuleLinkModes/ModeMatrixTests.cmake
cmake @roots -P Tests/BuildSystem/ModuleLinkModes/ModeSwitchTests.cmake
cmake --preset windows-tests
cmake --build --preset windows-full
ctest --preset windows-full -N
ctest --preset windows-full -R '^TestInfrastructure[.]TestClassification$' --no-tests=error --output-on-failure
```

- [x] 在 Windows、`ssh -o BatchMode=yes moozen-ubuntu`、`ssh -o BatchMode=yes moozen-macos` 的正式源码目录分别验收。POSIX 调用示例为 `cmake "-DPANGU_MODULAR_ENGINE_BUILD_ROOT=$game/Modular/Release" "-DPANGU_MONOLITHIC_ENGINE_BUILD_ROOT=$game/Monolithic/Release" -P Tests/BuildSystem/ModuleLinkModes/ModeMatrixTests.cmake`，Switch 使用同一对参数。依次运行本节命令和任务 1、2 的适用入口；同一提交及宿主已完成的定向验证可复用。
- [x] 核对外层完整 CTest 清单、Full 选择清单和分类检查。使用 `ctest --test-dir <平台 BuildRoot>/Tests/Engine -N` 核对无标签过滤的清单，旧五名及新专项名均应缺席。逐项核对内部有效覆盖和结果目录。临时诊断证据归入 `.superpowers/sdd/module-build-tests-on-demand/`。
- [x] 完善 `Tests/BuildSystem/README.md`、`Tests/Module/README.md`、`Tests/README.md`、`wiki/foundation/testing.md`。写明五项改动触发条件、正式版本锁、准备目标、宿主限制和结果位置；区分历史验收与当前命令。运行 `git diff --check`，并用 `rg -n 'ModuleRegression|ModuleSharedProject|PANGU_TEST_MODULE_MATRIX_CHILD' Tests wiki` 核对剩余引用的用途。
- [x] 在本计划记录实测提交、三宿主结果、复用证据、实际差异和遗留项，勾选已验收任务。提交 `docs: 更新模块构建专项运行与验收说明`。确认无运行任务依赖后清理本计划的临时 SDD 目录。


## 执行与验收记录

三桌面的正式验收以 `fee7280c508e948709f2591f188c8f6ea4353833` 为代码提交，Matrix 和 Switch 使用默认严格 Git 版本锁。

| 宿主 | Engine 无过滤 / Full 清单 | 分类 | Matrix 内部 CTest | Switch 内部 CTest | Game Modular / Monolithic | RuntimeDeployment |
| --- | ---: | ---: | --- | --- | ---: | --- |
| Windows | 325 / 325 | 1/1 | 4、1、1、4、4 项均通过 | 4、1、4 项均通过 | 13/13、135/135 | 返回预期平台诊断 |
| Ubuntu | 320 / 320 | 1/1 | 4、1、1、4、4 项均通过 | 4、1、4 项均通过 | 13/13、135/135 | 通过搬移执行与 RPATH 检查 |
| macOS | 321 / 321 | 1/1 | 4、1、1、4、4 项均通过 | 4、1、4 项均通过 | 13/13、135/135 | 通过搬移执行、Framework 资源更新与清理 |

三套 Engine Full 准备目标均构建成功。无过滤清单和 Full 清单均排除了五个专项及其旧注册名。三个宿主的 Monolithic 专项都执行并通过了 `ScopeDestructor`。macOS 在并发高负载时的 Modular 测试发现超时，随后复用同一已构建测试图重跑 13 项成功，并以两作业预算运行 Monolithic 专项。

每个宿主上，Matrix 和 Switch 的 `commands.log` 记录传入的两套生产根、消费图实际构建和二次构建 `no work to do`。分别对两个专项前后的两份生产 `.ninja_log` 比较 Runtime 对象记录，每个专项在两个生产根均新增 0 次 Runtime 对象编译。Windows 使用日常 Game 根，Ubuntu 和 macOS 使用各自本地文件系统上的 `Game/ModuleOnDemand/{Modular,Monolithic}/Release`。Ubuntu 的旧日常根有内核或目录所有权差异，macOS 的旧日常根有隐式头文件路径或目录所有权差异，专用根均按原宿主 preset 配置并构建 `PanguEngineTargets`。

Windows 反例覆盖缺参、目录缺失、模式互换、其他 checkout、路径重叠以及 Agility 入口误接到其他目标，验证错误发生时原专项结果目录未重置。严格模式拒绝脏 checkout，显式本地覆盖在同一 checkout 上完成 Matrix 和 Switch。Windows 的 Switch Modular 消费图需要为 `ModeConsumer` 编译每个宿主 EXE 自己的 `Win32Agility.cpp` 导出入口，图检查对这个目标和源文件采用精确匹配，其他 Runtime 源码仍拒绝进入消费图。Ubuntu 与 macOS 的 SSH 验收进程按 Windows checkout 规则对 CRLF 做 Git 正规化，保留实际 tracked 内容、HEAD 和子模块版本校验。

Ubuntu 的两项 CMake 入口及快照检查已通过。临时 SSH 包装脚本在结果输出后因运行中调整 macOS 并行预算而遇到尾部解析错误，随后使用独立只读命令复核两项命令日志和四组生产根快照。Ubuntu 的 BuildRoot 抗跨目标探针先复现了 Android 路径误选，再验证独立入口固定使用当前宿主。晚于正式验收的生产根检查补充要求缓存记录绝对源码路径，使用缺失 `CMAKE_HOME_DIRECTORY` 的缓存复现并验证拒绝，原专项日志保持一致。

### 补充 Full 执行

- Windows 首轮 324/325，`EngineHostDestructor` 的 `log-clean` 首次退出 `0xc0000409`，单独重跑通过。
- Ubuntu 319/320，`Renderer.DesktopFrame` 的 `grim` 取帧超时。按桌面指南唤醒和请求解锁后 Wayland 会话仍报告已锁定，未获得图形用例的通过结果。
- macOS 的补充 Full 在双核宿主高负载时出现 `LogAssertConfig` 配置超时，停止该轮以完成独立专项验收。Engine Full 准备、两种清单和分类测试均已验证。

### 整分支评审与复验

独立评审核对了生产根和消费图、部署断言、Git 锁以及分类约束。评审后的 `0179799b6363334b2cc0234fc37cf90b7f03d4a1` 补齐共享 checkout 的 POSIX 命令，并让 Windows 生产根校验复用正式构建入口的路径大小写规则。

Windows 测试夹具先复现了有效 owner 仅因大小写不同而被拒绝，修复后通过生产根校验，其他无效根及 Agility 目标检查继续通过。该提交上的 Windows 严格锁 Matrix 和 Switch 分别通过 14 项和 9 项内部测试，两套生产根均无新增 Runtime 对象编译。Ubuntu 和 macOS 均使用文档中的进程级 Git 设置核对了干净的 tracked 和子模块状态。
