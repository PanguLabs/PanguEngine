# ProjectIntegration 显式验收入口迁移实施计划

> **执行者**　使用 `superpowers:subagent-driven-development` 逐任务实施与评审，或使用 `superpowers:executing-plans` 在同一会话实施。用 `- [x]` 跟踪进度。

**目标**　将六个项目集成专项迁到 `Tests/BuildSystem/ProjectIntegration/`，用中性项目验证正式 Engine／Project 接入，并消除对三个示例项目的依赖。

**架构**　六个 `cmake -P` 脚本各自拥有工作目录。它们从共用模板准备内置项目 A 和外部项目 B，通过正式生产图、消费图和部署目标取得可观测结果。MyGame 的程序由脚本直接执行，测试注册归属另用隔离探针验证。

**技术栈**　CMake 4.0、C++23／Clang、Ninja、Python、GoogleTest、Android Gradle Plugin 和现有三桌面观察器。

**规格**　[ProjectIntegration 显式验收入口迁移](../specs/2026-12-08-project-integration-explicit-entrypoints-design.md)，计划编写基线 `5953093`。

## 全局约束

- 五个桌面入口保留原文件名和平台范围。Android 入口为 `Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake`。六个入口独立准备，用 `cmake -P` 显式执行，Engine Full 注册名称集合保持一致。
各平台的专项产物目录如下。

| 平台 | 目录 |
| --- | --- |
| Windows 桌面 | `Build/Windows/Tests/ProjectIntegration/GameEntry/` |
| Windows 桌面 | `Build/Windows/Tests/ProjectIntegration/BuildReuse/` |
| Windows 桌面 | `Build/Windows/Tests/ProjectIntegration/Deployment/` |
| Windows 桌面 | `Build/Windows/Tests/ProjectIntegration/ProjectBehavior/` |
| Windows 桌面 | `Build/Windows/Tests/ProjectIntegration/GameAcceptance/` |
| Linux | `$HOME/PanguEngineBuild/Linux/Tests/ProjectIntegration/<专项名>/` |
| macOS | `$HOME/PanguEngineBuild/macOS/Tests/ProjectIntegration/<专项名>/` |
| Android | `Build/Android/Tests/ProjectIntegration/AndroidPackage/` |

- 下文用 `<专项产物目录>` 表示上表中当前入口的输出目录。内置项目 A 位于 `<专项产物目录>/FixtureEngine/Projects/FixtureGameA/`，外部项目 B 位于 `<专项产物目录>/FixtureGameB/`，通过正式模板和 `<专项产物目录>/FixtureGameB/Engine.commit` 中的严格版本锁接入。兼容消费者共享物理生产根，各自持有消费根。可写源码、故障注入和有意验证的冷根归各自专项。
- 源码修改遵守仓库 C++／CMake 规范。三桌面用正式宿主、共享源码和各自的本地构建盘。运行要求 Git 锁的验收前提交本批变更。临时探针与日志放在 `.superpowers/sdd/2026-12-08-project-integration-explicit-entrypoints/`。

## 评审重点

1. 顶层脚本已经改名引用，共用 helper 仍复制或枚举真实示例项目。任务 2、4 在仅含中性输入的隔离 Engine 中验证。
2. B 的锁错误或 A/B 传反，宿主仍可能启动。任务 2 用错误修订、模块 ID 和资源标记区分来源。
3. 删除 CTest 注册后，GoogleTest 筛选为空也可能返回 0。任务 3 验证错误筛选失败，正确筛选实际通过指定用例。
4. 空 Ninja 日志或两个不同生产根可能报出“零重复”。任务 4 保留两个反例及真实同根正例。
5. 开发目录仍可见、邻居包或旧 Swappy 产物可用时，错误的包也可能通过。任务 5 隐藏原构建图，任务 6 比对实际 APK、链接输入和拒绝前后的发布状态。

---

## 文件与接口

下文的源码路径和命令均以仓库根目录为基准。生成文件使用上表中的平台产物目录。

| 位置 | 职责 |
| --- | --- |
| `Projects/OriginGame/Tests/Desktop/` → `Tests/BuildSystem/ProjectIntegration/Desktop/` | 移动桌面入口、`Tests/BuildSystem/ProjectIntegration/Desktop/Behavior/` 下的场景、辅助脚本和 `Tests/BuildSystem/ProjectIntegration/Desktop/README.md`。 |
| `Projects/OriginGame/Tests/Android/` → `Tests/BuildSystem/ProjectIntegration/Android/` | 移动 Android 打包入口、Python 辅助脚本和 `Tests/BuildSystem/ProjectIntegration/Android/README.md`。 |
| `Projects/OriginGame/Tests/Fixtures/BehaviorFixture.cmake` → `Tests/BuildSystem/Fixtures/BehaviorFixture.cmake` | 共用的夹具准备函数。 |
| `Projects/OriginGame/Tests/Fixtures/ProjectBehavior/` → `Tests/BuildSystem/Fixtures/ProjectBehavior/` | 现有宿主、插件、ECS 和移动链接夹具。 |
| 新 `Tests/BuildSystem/Fixtures/IntegrationProjectFixture.cmake`、`Tests/BuildSystem/Fixtures/IntegrationProject/` | 生成 A/B 的清单、模块身份、资源和可渲染入口。沿用已有 GameEntry 模板和 Engine Shader 输入。 |
| `Tests/BuildSystem/ProjectContracts/TestOwnership.cmake`、新 `Tests/BuildSystem/ProjectContracts/Fixtures/TestOwnership/` | 在该专项的既有隔离项目和插件上下文内准备最小注册探针。 |
| `Tests/README.md`、`Tests/BuildSystem/README.md`、`wiki/core/reflection-meta.md` | 现行命令、构建路径和夹具引用。历史规格及验收记录保留当时事实。 |

### 任务 1 — 移动入口和共用夹具，建立专项输出根

**接口**　`Tests/BuildSystem/ProjectIntegration/Desktop/DesktopTestSetup.cmake` 继续消费 `desktopTestName`，提供 `PANGU_ENGINE_SOURCE_DIR`、`PANGU_TEST_ROOT` 和共用 helper 路径。`Tests/BuildSystem/Fixtures/BehaviorFixture.cmake` 保留现有准备和配置函数签名。

- [x] 保存三桌面已配置测试图的 `ctest --preset <平台>-full -N` 名称集合。列出原目录下 Git 跟踪文件与活跃调用方，用新路径检查六个脚本，观察迁移前入口缺失。
- [x] 按文件表移动入口和共用夹具。修正桌面和 Android 的仓库根推导以及 `Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameReuse.py` 的 Python 导入。同步更新以下调用方的引用，按全局约束推导专项根，并复用 `_pangu_begin_test_run` 的所有权保护。

  - `Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake`
  - `Tests/BuildSystem/ProjectIntegration/Desktop/ProjectBehaviorTests.cmake`
  - `Tests/BuildSystem/ProjectContracts/Incremental.cmake`
  - `Tests/BuildSystem/ProjectContracts/Plugins.cmake`
  - `Tests/BuildSystem/ProjectContracts/TestOwnership.cmake`
  - `Tests/Toolchain/MobileLink/CrossCompileTests.cmake`
- [x] 更新文件表中的现行文档和移动后的 README。检查六个新入口均存在、旧目录已清空、仓库有效调用指向新位置。检查每个脚本的相对 include、各自的 Python 搜索路径和文档链接。以 `git diff --check` 核对本批，提交 `test: 迁移项目集成显式验收入口`。

### 任务 2 — 提供可独立消费的中性项目 A/B

**接口**　新函数 `_pangu_prepare_integration_projects(engine work outA outB)` 在已准备的隔离 Engine 和专项根中生成 A/B，通过两个输出变量返回项目绝对路径。所有可写 Engine 输入、插件和内置 A 准备完毕后由调用方固定夹具修订，再将该真实 SHA 写入 `<专项产物目录>/FixtureGameB/Engine.commit`。

- [x] 在隔离目录编写调用新接口的 CMake 探针，断言返回的两个绝对路径分别为 `<专项产物目录>/FixtureEngine/Projects/FixtureGameA` 和 `<专项产物目录>/FixtureGameB`，并核对两份模块 ID 和资源标记分别不同。用 `cmake -P .superpowers/sdd/2026-12-08-project-integration-explicit-entrypoints/CheckFixturePair.cmake` 观察新接口缺失，实施后用同一探针复验。
- [x] 在 `Tests/BuildSystem/Fixtures/IntegrationProject/` 提供参数化的模块头和入口、资源标记及最小绘图输入。复用 `Tests/BuildSystem/Fixtures/GameEntryModule.cpp.in`、`Tests/BuildSystem/Fixtures/GameEntryFixture.h` 的注册及生命周期接口，参考 `Tests/Renderer/Acceptance/ShaderFixtureGame.h` 的真实绘制。B 使用 `Templates/PanguProject/CMakeLists.txt`。将 `Tests/BuildSystem/Fixtures/BehaviorFixture.cmake`、`Tests/BuildSystem/Fixtures/ProjectBehavior/Project.toml`、`Tests/BuildSystem/Fixtures/ProjectBehavior/Source/FixtureGame/FixtureGameModule.h` 及 `Tests/BuildSystem/ProjectContracts/TestOwnership.cmake` 中的夹具名称、生成头标识和产物路径同步改为 `ProjectBehavior` 对应值。
- [x] 调整 `Tests/BuildSystem/Fixtures/SharedProjectFixture.cmake` 的准备接线，使迁入入口显式选择中性输入，包括 X1 专用目标、生成文件及外部构建函数中的硬编码。现有 `Tests/BuildSystem/ProjectContracts/BuildOwnership.cmake` 的独立调用仍按其原有接口工作。在隔离 Engine 中仅提供 A，显式选 B，分别配置并构建 `FixtureGameAForGame`、`FixtureGameBForGame`。B 锁错修订应先拒绝且保留 A 的已有产物，恢复后两个消费缓存须指向同一兼容生产根。
- [x] 核对两个目标的真实模块和资源身份。提交 `test: 提供内置与外部中性项目夹具`。

### 任务 3 — 直接运行 MyGame 的三个程序，隔离注册契约

**文件与接口**　`Tests/BuildSystem/Fixtures/ProjectBehavior/cmake/PanguProject/Project.cmake`、`Tests/BuildSystem/Fixtures/ProjectBehavior/Plugins/Gameplay/Tests/CMakeLists.txt` 生成三个目标的实际文件路径。`Tests/BuildSystem/ProjectIntegration/Desktop/Behavior/PluginCollaboration.cmake` 在现有 `Tests/BuildSystem/ProjectIntegration/Desktop/Behavior/CheckHostConsumption.cmake` 调用点使用这些路径。`Tests/BuildSystem/ProjectContracts/TestOwnership.cmake` 仅在自己的夹具副本中接入专用探针。

- [x] 取本次配置含 MyGame 测试目标的消费图构建目录，执行 `ctest --test-dir "<项目消费图构建目录>" --show-only=json-v1`。对 `MyGameProbe`、`MyGameGameplayPluginTests.GameplayPlugin.DependsOnPhysics`、`MyGamePluginCollaborationTests.ProjectPluginCollaboration.RegistersProviderFirst` 断言匹配数均为 0，先观察旧注册使检查失败。
- [x] 移除三处 MyGame 注册。保持原有测试开关、显式可构建目标和链接／运行库准备。由脚本通过 CMake 生成的目标文件路径运行 `MyGameProbe`，在既有 Game Monolithic 图构建两个 GoogleTest 程序。分别按 `GameplayPlugin.DependsOnPhysics`、`ProjectPluginCollaboration.RegistersProviderFirst` 过滤，检查退出码并核对结果中恰有指定的一项执行成功。以不存在的用例名验证空选择会被脚本拒绝。

  每次调用在当前专项产物目录内分配新的 XML 报告路径，并将其绝对路径传给 `--gtest_output=xml:<本次运行的报告绝对路径>`。同一个断言用于正例和空筛选反例，其中 `expected_name` 是上述完整用例名。

  ```python
  cases = ElementTree.parse(report).findall(".//testcase")
  assert exit_code == 0 and len(cases) == 1
  case = cases[0]
  assert f"{case.get('classname')}.{case.get('name')}" == expected_name
  assert case.get("status") == "run" and case.get("result") == "completed"
  assert all(case.find(tag) is None for tag in ("failure", "error", "skipped"))
  ```
- [x] 在 `TestOwnership` 的夹具副本安装仅该专项使用的项目和插件探针，用独立注册名核对 owner、插件标签、关闭测试时零发现、Fast／Precommit／Full 的准备依赖以及实际执行。保留 Engine Physics 和独立 Provider 的检查，沿用现有 Base／Project／Engine／Provider 图和平台预算。
- [x] Windows/Linux 执行 `cmake -Dcase=TestOwnership -DPANGU_OWNERSHIP_STAGE=All -P Tests/BuildSystem/ProjectContracts/Run.cmake`，macOS 分别传入四个阶段。执行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectBehaviorTests.cmake`，核对三个程序、缺模块恢复、ECS 双模式及复用的 Game 图。Windows 的 Editor 扩展中性化随任务 4 验收。提交 `test: 直接执行项目行为检查并隔离注册探针`。

### 任务 4 — 解耦桌面启动、Editor 激活与构建复用

**涉及文件**

- `Tests/BuildSystem/ProjectIntegration/Desktop/GameEntryTests.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckEditorActivation.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckNativeProjectTargets.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckSharedEditorBuild.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckWritableEditorBuild.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckMonolithicReuse.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckGameBuildInputs.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/PrepareWindowsGameFixture.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/MonolithicReuse.py`
- ProjectBehavior 调用 `Tests/BuildSystem/ProjectContracts/CheckSharedEditorExtensions.cmake` 检查 Editor 扩展。

- [x] 先在仅有中性项目的隔离 Engine 中运行现有准备过程，观察硬编码读取失败或从真实仓库取错输入。特别检查 `Tests/BuildSystem/ProjectIntegration/Desktop/CheckSharedEditorBuild.cmake` 的项目枚举根、`Tests/BuildSystem/Fixtures/SharedProjectFixture.cmake` 间接复制、Editor 扩展、Shader 源及归档名。
- [x] 将上述脚本改用任务 2 的 A/B 绝对路径、清单和模块身份。`Tests/BuildSystem/ProjectIntegration/Desktop/PrepareWindowsGameFixture.cmake` 为复用与部署提供同一组生产根、A/B 消费根和基线日志，调用方从该准备阶段接收路径。
- [x] Game 双模式保留启动和帧回调失败、退出清理、缺失／重复入口。Editor Modular 用中性声明验证选中项目、错误模块 ID、缺文件与来源归属拒绝。BuildReuse 保留显式清单切换、无关项目隔离、工具与公开头失效范围、单体 Catalog／归档复用、失败重配与严格版本锁。
- [x] 在 Windows 联合入口使用两个独立消费缓存和同一非空 Ninja 基线。接受 `samefile(rootA, rootB) && before && repeated == 0`，复用已有 Monolithic 生产根验证根不同必败，再用空日志验证基线缺失必败。新增模块与有意修改源码或 Shader 的动作单列。
- [x] 三桌面运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/GameEntryTests.cmake`。Linux/macOS 再运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake`。Windows 在本计划的临时验收驱动中沿用 BuildReuse 的准备步骤，执行 Native、插件、Editor 和 Monolithic 子阶段；Modular Game 的共用阶段用任务 5 的联合入口取证。复验中性 Editor 扩展的独有失败路径。提交 `test: 使用中性项目验证宿主切换与构建复用`。

### 任务 5 — 验证真正搬移的中性桌面包

**涉及文件**

- `Tests/BuildSystem/ProjectIntegration/Desktop/ProjectDeploymentTests.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/PrepareWindowsDeployment.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/CheckDeploymentFiles.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameAcceptance.cmake`
- `Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameReuse.py`
- `Tests/Renderer/Acceptance/ObserveWin32.ps1`
- `Tests/Renderer/Acceptance/ObserveWayland.py`
- `Tests/Renderer/Acceptance/ObserveMac.sh`

- [x] 对 Modular／Monolithic 的 `DeployGame` 包做失败对照。分别移走 Modular 清单指定的模块、篡改单体包的项目名和链接模块 ID。要求启动拒绝并定位相应路径或身份，恢复后才能继续。
- [x] 从真实部署目标生成 A/B 包，移走包、隐藏原构建图、从独立目录启动。读取实际加载路径并核对包内项目 Shader 的首帧像素。Windows Modular 在原观察进程内追加一次自定义 Shader 下的 resize 和像素检查。沿用 Renderer 的独立窗口更新用例，以及 macOS 无 Metal 或无录屏权限时的已有判据；修改观察器时保留原调用方默认行为。
- [x] Windows 执行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameAcceptance.cmake` 一次验收复用与部署的共同阶段。Linux/macOS 执行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectDeploymentTests.cmake`。核对独立 Deployment 脚本与 Windows 联合入口调用同一准备及部署逻辑，独立启动无需另一个专项留下的文件。提交 `test: 验证中性项目搬包后的图形与加载`。

### 任务 6 — 使用中性项目生成和验证 Android APK

**涉及文件**

- `Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake`
- `Tests/BuildSystem/ProjectIntegration/Android/AndroidPackage.py`
- `Tests/BuildSystem/ProjectIntegration/Android/AndroidSwappyVariants.py`
- `Tests/BuildSystem/ProjectIntegration/Android/README.md`

**接口**　复用任务 2 的模板，两个 Python 驱动消费调用方传入的项目名、项目目录、生产根和消费根。在隔离 Engine 中准备正式 `Scripts/build.ps1` 与 `Templates/Android`，从该模板运行 Gradle 并显式设置 `panguProject`。`Templates/Android/app/build.gradle.kts` 从 Android 模板根目录向上两级定位隔离 Engine 根目录。

- [x] 在只有 A/B 的工作目录运行入口，记录旧硬编码导致的准备或内容检查失败。
- [x] 用 A/B 的资源标记、模块 ID 和清单名派生 Python／CMake 期望，检查 `<项目名>-<模式>-Debug.apk` 及包内实际业务模块。
- [x] 使用 `:app:assembleAgdkDebug` 取得实际 Modular 和 Monolithic ARM64 Debug APK，核对 JNI 入口、所选业务库、Shader、资源哈希和 APK ELF Build ID。用新增／修改／删除资源验证邻居 APK 及另一模式 APK 的隔离。检查 CLI／AGP 的物理生产根、真实链接输入与已有 Ninja 输出。
- [x] 保留错误缓存目录、不兼容 ABI、损坏 AAR 的失败和恢复，以及等价 AAR 复用、归档变化的允许范围、Gradle clean 后保留生产者产物的断言。合并构建前列出每个 APK 的输入和使用它的断言，共享输入与产物一致的成功轮次。
- [x] 在 Windows 执行 `cmake -P Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake`。确认工作文件归 `Build/Android/Tests/ProjectIntegration/AndroidPackage/`，A/B 身份和两个 APK 均有实际证据。提交 `test: 使用中性项目验收 Android 打包`。

### 任务 7 — 核对六个入口、依赖闭包与注册集合

- [x] 用 `git grep` 检查迁移目录和它们实际调用的夹具准备代码，并检查新生成的清单、缓存、编译命令、包清单和日志中的源路径。预期对三个示例项目的有效读取为零。单独核查历史文档和外部专项自身原有的引用，核对 `Projects/OriginGame/Tests/` 下已无跟踪文件。
- [x] 在 Windows 执行 `Scripts/build.ps1 mobile-link -Platform android -LinkMode Modular` 和 Monolithic；在 macOS 执行 `bash Scripts/build.sh mobile-link --platform ios --link-mode Modular` 和 Monolithic。预期迁移后的共用宿主与 ECS 夹具完成实际 ARM64 最终链接。
- [x] 各宿主执行 `cmake --preset <平台>-tests`，按需准备发现所需程序，再用 `ctest --preset <平台>-full -N` 比对任务 1 保存的完整名称集合。差集应为空。按六个入口记录平台、独立准备、执行结果和共用阶段证据，复用已在相同实现上取得的结果，保留降级或跳过原因。
- [x] 按仓库规范更新本计划的完成状态、关键提交和遗留问题。执行 `git diff --check`，提交 `docs: 归档项目集成显式入口迁移验收`，完成评审后清理 `.superpowers/sdd/2026-12-08-project-integration-explicit-entrypoints/`。

## 执行与验收记录

本计划在既有分支 `feat/origin-game-acceptance` 上实施。迁移实施从 `7277c92` 开始，首轮验收归档提交为 `d453892`。

| 任务 | 实现提交 | 已核实的结果 |
| --- | --- | --- |
| 1 入口与夹具迁移 | `d2e731d` | 迁移前六个入口缺失，迁移后均存在，原目录下的跟踪文件为零。 |
| 2 中性 A/B | `ec2be6d` | Ubuntu 构建了 A/B 的实际模块。错误 B 锁被拒绝并保留 A 清单，恢复后消费图引用同一物理生产根。Windows 原有 BuildOwnership 独立入口通过。 |
| 3 行为与测试归属 | `d4ceac7` | Windows、Linux 的归属契约通过，三个 MyGame 程序已直接执行，两项 GoogleTest XML 各含一个匹配成功的用例，空筛选被拒绝。三桌面已完成 ECS 双模式，Windows 的 Editor 独立负例已复验。macOS 四个归属阶段已验证，Engine 冷构建超时后沿用其原图完成 PanguTestsFast 和 Physics 实跑。 |
| 4 入口与构建复用 | `557a85a` | 三桌面的 GameEntry 通过，macOS 验证无 Metal 设备的启动与关闭路径。Linux 和 macOS BuildReuse 通过。Windows Native、插件、可写 Editor、Monolithic 已逐阶段验证。A→B→A 保持 90 个已有对象和 10 个归档的 Ninja 记录。 |
| 5 移动部署 | `7bcec11` | Windows 单独 Deployment 和联合 GameAcceptance 通过。联合入口已有 113 个产物，新增 13 个，重复 0，并拒绝不同生产根及空基线。Linux 两份包实际搬移、隐藏开发构建后，通过独立 Mutter Wayland 会话取色和加载检查。macOS 双模式搬包执行了真实 dyld 检查，Metal 设备不可用时验证 Open 失败与退出。 |
| 6 APK | `84fbae4` | A 的两种 Android APK 已核对所选 Shader 散列、业务库、入口和 ELF Build ID。Monolithic 保留 78 个共同对象和 9 个归档，Modular 保留 84 个共同对象和 3 个归档，重复均为 0。B 的初始包、资源新增／修改／删除和 A 两个 APK 的隔离检查通过。ABI 拒绝、等价和损坏 AAR、归档替换及 Gradle clean 已实跑通过。 |
| 7 注册和链接 | 本归档提交 | Windows、Linux、macOS Full 注册名称集合分别为 329、325、326，前后差集为空。Android 和 iOS 双模式的真实 ARM64 最终链接通过。 |

整分支评审修复见 `4c0b412` 和 `3128ab7`。冷隔离 Engine 先准备实际 Meta 宿主工具。Android 通过 Gradle 初始化脚本缩短原生 staging 目录，保持 APK 布局及 CLI 与 AGP 的物理身份检查。macOS 的 Metal Shader 工具探针显示不可用，部署采用原有降级判据。

生成物依赖审计覆盖 Windows、Linux、macOS 和 Android。六个显式入口的生成清单、CMake 缓存、编译命令与运行日志均未引用三个示例项目路径。定向 clang-format 和 Git 空白检查通过，clang-tidy 保留了夹具原有的尾逗号与 getenv 告警。
