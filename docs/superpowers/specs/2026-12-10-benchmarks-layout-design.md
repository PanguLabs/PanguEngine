# 桌面性能基准的源码与构建目录

2026-12-10 已批准方案 A 及六项构建与验收决定。实现状态见[迁移计划](../plans/2026-12-10-benchmarks-layout.md)。

## 目标与边界

从根目录 `Benchmarks/` 能找到 Engine 维护的全部性能基准。开发者在 Windows、Linux 或 macOS 运行现有 `benchmarks` 命令时，使用独立的 CMake 构建目录，即使 `BUILD_TESTING=OFF` 且 `PANGU_BUILD_ENGINE_TESTS=OFF` 也能构建所选配置支持的全部基准。命令只负责构建，开发者通过各基准程序采样并指定输出文件。目录约定不包含按运行编号归档结果的机制。

本次迁移沿用现有目标名、负载、参数、采样方法和桌面平台范围。正确性回归 `TestInfrastructure.BenchmarkIsolation` 继续在原目录按原名注册到 Engine full，并在其自身夹具目录执行配置切换和 dry run。benchmark 程序不注册成 CTest 用例。

## 方案选择

| 方案 | 收益与代价 |
| --- | --- |
| A．Engine 根 CMake 按需接入 Benchmarks | 沿用现有工具链、Runtime 和 Meta 生成规则。需要拆开目前与测试注册混在一起的夹具接线，并为桌面脚本增加独立的配置根。 |
| B．独立的 benchmark CMake 工程消费 Engine 产物 | 可以针对外部已有 Engine 产物采样。需要另外维护导入目标、生成代码、夹具部署及其版本一致性。 |

已选 A。独立配置、独立输出即可满足需求，Engine 继续作为唯一配置入口。

## 源码与目标

| 根目录下的位置 | 目标 | 适用范围 |
| --- | --- | --- |
| `Benchmarks/Module/` | `PanguModuleBenchmarks` | 原生桌面，6 个场景 |
| `Benchmarks/Log/` | `PanguLogBenchmarks` | 原生桌面，6 个场景 |
| `Benchmarks/Meta/` | `PanguMetaAccessBenchmarks` | 原生桌面，3 个场景 |
| `Benchmarks/ECS/` | `PanguFlecsAssertBenchOn`、`PanguFlecsAssertBenchOff` | 原生 Monolithic Release，同一负载的两种断言配置 |

将基准专用源码、构建定义和采样说明放入对应目录。保留默认关闭的 CMake 开关：`PANGU_BUILD_BENCHMARKS` 控制 Module、Log 和适用的 ECS，`PANGU_BUILD_META_BENCHMARKS` 单独控制 Meta。桌面脚本的 `benchmarks` 操作开启两项；直接使用根 CMake 的调用者仍可单独选择。仅选择 Meta 也应能在关闭测试时配置、构建。测试和基准同时开启时，共享目标只定义一次，正确性测试集合与仅开启测试时一致。

共享支持按实际依赖接入。Module 复用 `PanguScopeTestSupport`，Log 复用 `ConsumerPause.h`。Meta 与集成测试共用宿主配置、`PanguHostTestSupport`、两个 Meta 模块、生成头和 Catalog。Modular 运行时加载模块、Monolithic 链接模块，两种模式均需从新构建根解析产物路径。将这些依赖的建立与 GoogleTest 接入、测试目标声明、CTest 注册拆开。具体辅助函数和共享文件的位置由实施者决定，维护一份实现。

## 构建与产物

桌面脚本通过正式平台 preset 配置 Engine，使用 `<平台 BuildRoot>/Benchmarks/<模式>/<配置>/` 作为 CMake binary directory。Windows 的平台根为仓库下的 `Build/Windows`，Linux 和 macOS 分别使用 `$HOME/PanguEngineBuild/Linux` 和 `$HOME/PanguEngineBuild/macOS`。各树的 `Bin/` 保存基准可执行文件，生成代码、缓存及该构建树拥有的夹具产物归属该树。三个平台遵循既有工具链和宿主文件系统约定。

日常 `benchmarks` 命令只构建当前配置的全部适用目标。默认 Modular 构建 Module、Log、Meta，Monolithic Release 还构建两个 ECS 目标。建议由 CMake 聚合这些目标，供 Bash 和 PowerShell 共用。脚本沿用现有的并行度、配置、链接模式、目标种类和 fresh 参数，显式目标参数仍限于 `build` 操作。要在已配置的基准树内单独重建一个程序，可运行 `cmake --build <基准构建目录> --target PanguLogBenchmarks`。Android/iOS 沿用原有范围。

配置启动器应识别并校验选中的 benchmark 根，在任何 fresh 操作之前完成目录认领与既有缓存检查。平台根推导与产物归属应识别新布局。Editor Modular 与 Game Modular 在相同配置下共用目录。三个桌面平台的仓库脚本均须将指向同一目录的两次 `benchmarks` 调用从配置开始到编译结束全程串行，确保每次编译使用该调用请求的目标种类。切换种类时在锁内刷新配置，同种类同配置可增量构建。不同目录可并行构建。直接调用 CMake 重建目标时，由调用者协调并发，确保构建期间没有其他进程重配该目录。产品树、`Tests/Engine` 和隔离测试的嵌套树各用自己的缓存。

采样沿用程序自身的输出约定，默认输出或显式指定的文件均可。Log 运行时生成的日志归其基准构建目录。更新桌面脚本帮助、Tests 和 benchmark 使用说明及现行 wiki 路径，保存历史规格与验收记录的原貌。

## 一键专项验收

提供独立命令，在当前桌面宿主上依次构建并运行 Modular Release 和 Monolithic Release 的全部适用基准。两个配置都运行 Module、Log 和 Meta，Monolithic Release 还须分别启动 ECS 的 On 和 Off 程序。两个 ECS 程序输出相同场景名，验收须分别核对各自输出。具体命令名由实施者决定，`Benchmarks/README.md` 记录三个平台的调用方式和通过条件。

验收按配置核对完整的预期场景集合。Module、Meta 和 ECS 使用 Google Benchmark dry run，检查程序退出状态、输出中的场景名、错误及跳过标记。Log 运行自身入口并检查六项采样名称。构建失败、程序失败、输出缺项、场景报错或跳过均使专项命令返回失败。通过条件与耗时数值无关，无需创建 `Results/<run-id>/`。

## 迁移验收与长期回归

1. 迁移验收时在 Windows、Linux 和 macOS 分别执行一键专项，覆盖全部 17 个展开场景及 Meta 模块加载。核对实际缓存中两个测试开关均为 OFF、CTest 枚举为零，且没有 GoogleTest/GoogleMock 目标。
2. 检查独立 Meta 开关、两个基准开关均关闭、测试与基准同时开启的组合。并开时夹具可共享、注册集合一致。切换开关后无过期注册，已有测试消费者仍能构建并运行。
3. `LocalBuildScripts` 核对桌面脚本选择的路径、参数边界及移动平台约束。验证同目录并发请求不同目标种类时，各自按请求完成构建。独立构建基准无需预先配置 `Tests/Engine`。
4. 日常 full 中的 `TestInfrastructure.BenchmarkIsolation` 验证开关隔离、当前配置的适用目标和 CTest 注册集合，并保留现有 Module dry run。Meta 的实际加载和 ECS 双程序运行归入一键专项。

实施时记录构建配置、实际目标与命令结果。规格覆盖源码整理和构建隔离，采样历史服务、性能阈值以及新增基准负载不在本次范围内。
