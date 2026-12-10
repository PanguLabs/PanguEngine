# CMake 测试脚本归属与基准输出断言

2026-12-10 已批准基准输出检查方案及五项脚本整理。执行与验收见[实施计划](../plans/2026-12-10-cmake-test-scripts.md)。

## 基准输出由谁检查

开发者增删 Module 基准场景时，只需在 `Benchmarks/CheckOutput.cmake` 维护一份预期场景清单。沿用[桌面基准设计](2026-12-10-benchmarks-layout-design.md)的两个运行入口。Engine Full 中的 `TestInfrastructure.BenchmarkIsolation` 在自己的夹具里实际构建并运行 Module 基准，验证隔离构建可用。桌面专项 `Benchmarks/RunAcceptance.cmake` 验收 Modular 和 Monolithic 的全部适用基准。

| 讨论过的方案 | 取舍 |
| --- | --- |
| 两个入口共用输出检查器（已选） | 在两个构建环境都保留真实运行。场景清单、错误和跳过标记由一个函数解释。 |
| 把真实运行集中到 Benchmarks 专项 | 可省去 CTest 中的一次 dry run，但日常 Full 会失去隔离夹具内可执行文件和输出的验证。 |

`BenchmarkIsolationTests.cmake` 将真实的 Module JSON 交给 `pangu_check_benchmark_output()`。它继续检查构建开关、目标和 CTest 注册集合，以及 JSON 中的 `iterations`、`time_unit` 和 `context`。共享检查器按完整场景集合匹配，因此额外或重复的场景也会导致该回归失败。

`Tests/BuildSystem/TestInfrastructure/BenchmarkOutputTests.cmake` 保留原名和位置，单独注册到 CTest。它以构造的输入验证正常、缺项、报错、跳过、畸形 JSON 和 Log 场景缺失六种情况。建议用例名为 `TestInfrastructure.BenchmarkOutput`，归入 `fast`、`area.testing`、`type.regression`，声明 `requires.subprocess`。它只启动 CMake 脚本子进程，可以在基准构建关闭时运行。

## 已批准的脚本整理

| 调整 | 归属与实现约束 |
| --- | --- |
| 将 `cmake/PanguBuildToolsTesting.cmake` 和 `cmake/Testing/RunBuildToolsTests.cmake` 移入 `Tests/BuildTools/` | 两者由 Engine 自测统一调度工具测试组。随迁移修正根测试入口、基础设施回归、公共测试模块和 Linux/macOS 工具链的引用。Engine、Project、Plugin 共用的测试 API 继续由 `cmake/` 提供。 |
| 将 `Tests/BuildSystem/ProjectContracts/CheckSharedEditorExtensions.cmake` 移入 `ProjectIntegration/Desktop/Behavior/`（相对于 `Tests/BuildSystem/`） | 唯一执行方是桌面 ProjectBehavior 的 Windows Editor 场景。 |
| 将 `Tests/BuildSystem/NativeEngineFixture.cmake` 移入同级 `Fixtures/` | 桌面、移动和 Project 契约共用该夹具。同步调整各调用方。 |
| 在 `BehaviorFixture.cmake` 提取插件增量断言 | `ProjectContracts/Incremental.cmake` 与桌面的 `CheckPluginBuildReuse.cmake` 共用预热、no-op 和私有源文件重编检查。各入口继续独立管理夹具及其后续的清单失效、构建工具失效或链接模式切换场景。 |
| 清理根 CMakeLists 对 `PanguBuildLayout.cmake` 的第二次引入 | 模块已有全局 include guard。保留原位置的布局初始化调用。 |

## 验收

- 在关闭基准构建的 Engine 测试图中核对新用例的名称、分层和资源标签，实际运行六种输入。运行原有 `TestInfrastructure.BenchmarkIsolation`，检查真实输出和配置隔离。
- 对纳入实施的目录调整，逐项核对旧路径引用并执行受影响的入口。BuildTools 覆盖组注册与失败传播，插件增量覆盖两个消费者，Windows Editor 通过 ProjectBehavior 入口验证。历史设计与验收记录保留当时路径。
