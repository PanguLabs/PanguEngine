# CMake 测试脚本整理实施计划

> 按勾选项跟踪进展。逐任务分派实施和评审使用 superpowers:subagent-driven-development，本会话直接实施使用 superpowers:executing-plans。

**目标**　让开发者在测试所属目录找到专用脚本，在一处维护基准场景和插件增量断言，并让 CTest 日常执行基准输出检查器回归。

**架构**　Engine、Project、Plugin 共用的测试 API 继续位于 `cmake/`。Engine 自测调度和夹具由 `Tests/` 持有，输出检查器由 `Benchmarks/` 持有。CTest 和独立基准专项各自运行真实程序并调用同一个检查器。

**工具**　CMake 4.0、CTest、Ninja、仓库根 preset 与既有脚本测试。

**规格**　[已批准的设计](../specs/2026-12-10-cmake-test-scripts-design.md)。四项改动及计划内定向验收已完成。

## 全局约束

- 保留两个 Module dry run、6 个预期场景、原有独立专项和 CTest 累计分层。新增的 CTest 用例只需宿主 CMake。
- 正式验证使用各宿主既有 BuildRoot。使用干净的已提交 checkout 执行要求 Git 版本锁的 Project 专项；同一构建根的测试会话串行。旧验收记录保留当时的路径。

## 评审重点

| 条件 | 对应检查 |
| --- | --- |
| fast 用例被 `TestInfrastructure.*` 前缀误判为嵌套构建 | 任务 1 检查分类、默认单处理器和三个累计集合 |
| 共用检查器后丢失 Module 特有的输出字段检查 | 任务 1 保留真实 JSON 的三项字段断言 |
| 工具测试从外部生成的 CMake 工程调用，或宿主为 Linux/macOS | 任务 2 检查生成的父工程、脚本定位与宿主工具链 |
| Native 夹具存在多种相对路径写法，Editor 分支只在 Windows 执行 | 任务 3 清点调用方并走 Windows ProjectBehavior |
| 抽取函数后局部变量被后续测试使用 | 任务 4 验证两个调用方各自的后半段 |

## 任务 1　统一基准输出断言，登记轻量回归

- [x] 修改 `Tests/BuildSystem/TestInfrastructure/TestClassificationTests.cmake`，将 `TestInfrastructure.BenchmarkOutput` 加入必需用例，检查 `run.fast`、`run.precommit`、`run.full`、`type.regression`、`requires.subprocess`、默认单处理器且无 `requires.nested-build`。区分此轻量用例与现有前缀预算检查，继续验证既有重型用例的处理器和命令行预算。先在原注册表运行该回归，预期报告新名称缺失。
- [x] 在同目录 `CMakeLists.txt` 的重型测试循环外调用 `pangu_register_test`。名称用上一步的全名，指定 `BOUNDARY unit AREA testing TIER fast TYPES regression REQUIRES subprocess`。命令为 `${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/BenchmarkOutputTests.cmake`。沿用脚本原名、位置和六种输入。
- [x] 修改同目录 `BenchmarkIsolationTests.cmake`，引入 `${PANGU_ENGINE_ROOT}/Benchmarks/CheckOutput.cmake`。在读取真实 JSON 后调用 `pangu_check_benchmark_output(PanguModuleBenchmarks "${json}")`，移除本地六场景循环和错误标记检查，保留对 `iterations`、`time_unit`、`context` 的断言以及全部构建开关检查。
- [x] 以 `cmake --preset windows-tests` 配置基准关闭的测试图，按已有准备状态使用 `cmake --build --preset windows-full`。执行 `ctest --preset windows-fast -R '^TestInfrastructure[.]BenchmarkOutput$' --no-tests=error --output-on-failure`，应恰好一项通过。执行 `ctest --preset windows-full -R '^TestInfrastructure[.](TestClassification|BenchmarkIsolation)$' --no-tests=error --output-on-failure`，应两项通过。提交 `test: 复用基准输出检查并登记检查器回归`。

## 任务 2　迁移 BuildTools 测试调度，清理根配置

- [x] 将 `cmake/PanguBuildToolsTesting.cmake` 和 `cmake/Testing/RunBuildToolsTests.cmake` 原名移入 `Tests/BuildTools/`。在 `Tests/CMakeLists.txt` 改为从当前测试源码目录引入。保持 `pangu_add_build_tools_tests(...)`、工具组、资源锁、预算和失败传递接口。
- [x] 调整两个脚本内相对路径。公共的 `PanguTesting.cmake`、`PanguTestBuildJobs.cmake`、`Testing/TestWorkDirectory.cmake` 和 Linux/macOS Toolchain 从定义文件位置推导至仓库 `cmake/`；runner 从函数定义所在目录定位。更新 `BuildToolsTestIntegrationTests.cmake` 中的存在性检查及生成的父工程文本，更新 `BuildToolsFailurePropagationTests.cmake` 的 runner 路径（两文件均位于 `Tests/BuildSystem/TestInfrastructure/`）。
- [x] 删除根 `CMakeLists.txt` 中紧邻 `pangu_initialize_build_layout()` 的第二个 `include(cmake/PanguBuildLayout.cmake)`。保留配置预检前的首次引入和原初始化调用。
- [x] 用各桌面宿主对应的 `windows-tests`、`linux-tests`、`macos-tests` preset 重新配置测试图并准备相应 full 目标。运行 `ctest --preset windows-full -R '^TestInfrastructure[.]BuildTools(TestIntegration|FailurePropagation)$' --no-tests=error --output-on-failure`，Linux/macOS 替换 preset 前缀。每个平台应匹配两项，覆盖外部父工程、工具组和失败传播。提交 `refactor: 将构建工具测试调度归入测试目录`。

## 任务 3　按使用方归位 Native 夹具与 Editor 行为检查

- [x] 将 `Tests/BuildSystem/NativeEngineFixture.cmake` 移入同级 `Fixtures/`，保留接口 `_pangu_prepare_native_engine_fixture(engine fixture outToolArgs ...)`。在 `Tests/BuildSystem/` 核对并修改十个调用方：`Fixtures/{BehaviorFixture,SharedHostFixture}`、`MobileLink/CrossCompileTests`、`ProjectContracts/{Layout,CheckProjectPluginSelection}`、`ProjectIntegration/Android/AndroidPackageTests`、`ProjectIntegration/Desktop/{CheckNativeProjectTargets,GameEntryTests,ProjectDeploymentTests}`、`TestInfrastructure/BenchmarkIsolationTests`（均为 `.cmake`）。
- [x] 将 `Tests/BuildSystem/ProjectContracts/CheckSharedEditorExtensions.cmake` 移至 `Tests/BuildSystem/ProjectIntegration/Desktop/Behavior/`。在 `ProjectBehaviorTests.cmake` 的 Windows 分支用当前列表目录定位它，保留独立 Editor 工作目录和共享工程夹具初始化。
- [x] 用 `rg -n 'NativeEngineFixture[.]cmake|CheckSharedEditorExtensions[.]cmake' Tests` 核对每处调用解析到新位置。Windows 运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectBehaviorTests.cmake`，确认 Windows Editor 扩展检查与整体专项通过。用任务 1 的 BenchmarkIsolation 定向测试验证 Native 夹具的另一个调用入口。提交 `refactor: 按使用方归位构建夹具与编辑器检查`。

## 任务 4　抽取插件增量检查并验收两个入口

- [x] 在 `Tests/BuildSystem/Fixtures/BehaviorFixture.cmake` 增加无返回值的 `_pangu_check_plugin_build_reuse()`。在调用方完成 Modular 配置后读取已有 `source`、`producer`、`binary` 与预算。抽取宿主工具预热、首次构建和消费检查、再次构建 no-op，以及修改 EditorExtras、SharedProbe、Gameplay 后的全部原断言。
- [x] 在 `Tests/BuildSystem/ProjectContracts/Incremental.cmake` 和 `Tests/BuildSystem/ProjectIntegration/Desktop/CheckPluginBuildReuse.cmake` 调用该函数。前者在后续首次读取共享插件清单前自行设置 `unused` 路径，保留私有工具镜像和清单失效检查；后者继续在自己的消费树验证 Monolithic → Modular 往返。保持操作顺序和两套独立测试根。
- [x] 从仓库根串行运行 `cmake -Dcase=Incremental -P Tests/BuildSystem/ProjectContracts/Run.cmake` 和 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake`，二者均应退出 0。提交 `refactor: 复用插件增量构建断言`。
- [x] 回填各任务状态、关键提交、实际平台、定向验证结果和未验证项。若执行期间使用了 `.superpowers/sdd/cmake-test-scripts/`，在评审和验收通过、结论归档且无运行任务使用后清理。

## 实施与验收记录

| 提交 | 实际验证 |
| --- | --- |
| `6da9640` 复用基准输出检查 | Windows 分类回归先报告缺少新名称，登记后 TestClassification 与 BenchmarkIsolation 均通过。Windows、Ubuntu、macOS 的 fast preset 各选中一项 BenchmarkOutput 并通过，均包含六个输入场景。 |
| `e628d14` 迁移 BuildTools 测试调度 | Windows 先验证两个调用方均因新路径缺失而失败。迁移后，三个桌面平台的 full 准备目标均构建成功，BuildToolsTestIntegration 与 BuildToolsFailurePropagation 各通过 2/2。同步更新了 BuildTools README 中的路径。 |
| `afc2b63` 归位共享夹具及 Editor 检查 | Windows BenchmarkIsolation 在夹具新路径缺失时失败，移动后通过。Windows ProjectBehavior 通过，覆盖 Modular/Monolithic ECS 和共享 Editor 扩展。 |
| `bbfdd05` 抽取插件增量检查 | 在干净的共享 checkout 上，Ubuntu 串行运行 Incremental 和 BuildReuse，均退出 0。前者覆盖工具失效恢复及 0/10/100 插件规模，后者覆盖同一消费图中的链接模式往返。 |

独立评审覆盖整个代码变更，未发现待修项。Ubuntu 的旧 Incremental 结果缺少归属标记，核对目录与锁后将其整体保存在同级 `BuildSystem.Incremental.backup-before-cmake-test-scripts-20261210`，本轮使用新结果目录。验收范围为上表所列的桌面构建、定向 CTest 和显式专项；本轮未运行完整 CTest 集合或 Android/iOS 专项。
