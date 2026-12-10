# 桌面性能基准迁移实施计划

> 执行者按任务勾选步骤。分任务实施与评审使用 superpowers:subagent-driven-development，本会话直接实施使用 superpowers:executing-plans。

**目标**　在三桌面独立构建和验收全部适用基准，关闭正确性测试仍可使用。

**架构**　Engine 根 CMake 按需接入 `Benchmarks/` 并复用共享夹具。桌面脚本选择独立构建树并持锁到编译结束。专项命令另行构建、运行和核对场景。

**工具**　仓库现有 CMake 4.0+、Ninja、C++23、Clang、Google Benchmark、PowerShell 和 Bash。

**规格**　[桌面性能基准的源码与构建目录](../specs/2026-12-10-benchmarks-layout-design.md)。三桌面迁移专项与全量补测已完成，macOS 有一项硬件条件跳过，详见末尾记录。

## 全局约束

- 两个基准开关默认 OFF。脚本开启两者并关闭两个测试开关。直接 CMake 用户可独立选择 Meta。
- 保留五个程序名、17 个展开场景、输入规模及采样行为。ECS 两个程序仅在原生 Monolithic Release 出现。基准目标不注册到 CTest。
- 正式目录为各宿主平台根下的 `Benchmarks/<模式>/<配置>/`，程序位于 `Bin/`。用户自行指定采样结果文件。保留 Android/iOS 的现有边界。
- 每项在当前功能分支独立提交，提交标题用英文操作和中文描述。按仓库规则维护 Tests、静态检查与验收记录。

## 评审重点

| 容易遗漏的情况 | 对应检查 |
| --- | --- |
| Meta-only 配置通过，运行时却找不到生成头对应的模块或 Catalog | 任务 1 构建独立 Meta；任务 4 在两个模式运行冷查询 |
| tests 与 benchmarks 并开时重复定义夹具，或在同目录关掉开关后仍有旧注册 | 任务 1 比较真实 CTest 名称集合，并检查来回切换 |
| 两个 Modular 调用选择不同 Kind，第二次配置插在第一次编译前 | 任务 2 正反两种 Kind 顺序和同步并发检查 |
| 程序退出成功，但只打印部分场景或 Google Benchmark 报告 skipped | 任务 3 用错误、跳过、缺项和旧结果样本检查退出码 |
| 把 ECS On 的输出重复算成 Off，或把带参数的场景名称匹配错 | 任务 3 分进程核对可执行路径及完整场景名称 |

## 任务 1　移动四组源码，拆开测试注册与共享夹具

**文件**　根 `CMakeLists.txt`；新建 `Benchmarks/CMakeLists.txt` 和四个领域子目录；迁移 `Tests/{Module,Log,ECS}/Benchmarks/` 及 `Tests/Meta/Benchmarks/` 的基准文件。调整 `Tests/{Module,EngineHost,Meta}/CMakeLists.txt`、`Tests/CMakeLists.txt`、`Tests/Meta/Fixtures/CMakeLists.txt`、`Tests/BuildSystem/TestInfrastructure/BenchmarkIsolationTests.cmake`。更新引用原 README 的现行文档。

**接口**　根 CMake 接受原有的两个基准开关。所选基准目标非空时提供聚合目标 `PanguBenchmarks`，仅依赖当前已启用的程序。

- [x] 在已有 BenchmarkIsolation 夹具中加入新场景：仅打开 Meta 基准且两个测试开关为 OFF。断言目标清单有 `PanguMetaAccessBenchmarks`、无 Module/Log 基准和 GoogleTest/GoogleMock，CTest 用例为零。使用旧实现运行该定向测试，确认缺失 Meta 目标。夹具构造调用要让独立源码根可以访问新 `Benchmarks/`。
- [x] 调整根 CMake 和四个领域的接线。Module 的 `PanguScopeTestSupport`、EngineHost 的 `PanguHostTestSupport` 及 Meta 模块由两侧按需引用，每个目标仅定义一次。将 `_pangu_configure_meta_fixture_host(target)` 的共享部分提取至 `Tests/Meta/MetaFixtureHost.cmake`，显式传递夹具生成头目录，消除对调用点 `CMAKE_CURRENT_BINARY_DIR/Fixtures` 的依赖。Meta-only 不引入手写模块等纯测试目标。Log 通过目标的私有包含目录找到原有 `ConsumerPause.h`。保持 Log 运行输出位于当前基准构建树。
- [x] 对同一夹具图检查两个基准开关均关闭、仅常规基准、仅 Meta、测试与基准并开，以及重新关闭测试后的目标和注册。并开与仅测试比较已构建条件相同的测试名称集合；Module 的现有六场景 dry run 继续执行。在独立 Meta-only 图真正构建 Meta 一次；完整双模式运行列入任务 4。
- [x] 使用 `cmake --preset windows-tests`、`cmake --build --preset windows-full` 准备测试图，运行 `ctest --preset windows-full -R '^TestInfrastructure[.]BenchmarkIsolation$' --output-on-failure`。定向运行现有 Meta 集成测试与 MetaLifetime 以验证原消费者，记录实际匹配数和退出码。提交 `refactor: 分离性能基准与测试夹具接线`。

## 任务 2　独立构建目录与整次调用互斥

**文件**　`Scripts/build.ps1`、`Scripts/build.sh`、`cmake/ConfigureEngineRoot.cmake`、`cmake/PanguBuildLayout.cmake`、`Tests/Scripts/BuildScriptsTests.cmake`。沿用 `cmake/PanguBuildLock.cmake` 的目录锁及子进程凭据。

**接口**　两个脚本的 `benchmarks` 操作沿用原参数，配置后构建 `PanguBenchmarks`。显式 target 仍限 `build`。独立重建通过 `cmake --build <已配置基准树> --target <程序名>`。

- [x] 改写 LocalBuildScripts 的 dry-run 断言。检查两种模式、Debug/Release 的路径，检查两个测试开关 OFF、两个基准开关 ON、聚合目标、并行度和 fresh。保留产品、测试、移动入口断言；`benchmarks -Target` 或 `benchmarks --target` 返回 2。先运行 `ctest --preset windows-precommit -R '^LocalBuildScripts$' --output-on-failure`，应在旧测试目录或旧开关断言处失败。
- [x] 两个桌面脚本为 benchmarks 选平台基础 preset 和独立目录。扩展配置启动器的 benchmark 分支，在同一个父进程中校验规范根、认领、持锁，完成配置和构建后才退出。把并行度传到实际构建命令。沿用既有继承凭据处理再生成和 Ninja 子进程，避免重复等待自身持有的锁。独立配置路径也进入正式根识别规则。保留产品根原有的 `config-root` 校验以及测试根原有的 fresh 语义。
- [x] 各脚本 dry run 通过后，实跑同一 Modular 根从 Editor 切到 Game 再切回，核对每次编译的 Kind 与缓存、产物路径。用两个独立脚本进程和可观察的阶段屏障，让第二个请求在第一个编译结束前到达；断言第二次配置发生在首次编译结束之后、两次均成功。探针放入计划的临时工作区，正式验收保留可复用的并发验证入口或夹具。不同模式运行可分别取得各自的目录锁。
- [x] 重跑 LocalBuildScripts；从已配置的基准根单独构建 `PanguLogBenchmarks`。核对 `Tests/Engine` 与产品缓存未被切换。同步脚本帮助与 `Scripts/README.md` 后提交 `build: 隔离桌面基准构建目录与配置锁`。

## 任务 3　独立的一键验收命令

**文件**　新增 `Benchmarks/RunAcceptance.cmake`、`Benchmarks/CheckOutput.cmake`、`Benchmarks/README.md`。输出解析的正反例随验收工具维护。更新 `Scripts/README.md`、各领域 README、`Tests/README.md` 和 `wiki/foundation/testing.md`。

**接口**　在任一桌面宿主从仓库根运行 `cmake -P Benchmarks/RunAcceptance.cmake`。脚本调用该宿主的正式 `benchmarks` 构建入口，按 Modular Release、Monolithic Release 顺序验收。任何构建、启动或契约检查失败即返回非零，并报告模式、程序和失败场景。

- [x] 为输出校验准备最小固定样本。完整样本通过，缺少场景、非法 JSON、`error_occurred=true`、`skipped=true`、Log 缺少一行均失败。用 `cmake -P` 运行这些样本；实现前记录校验入口缺失，随后实现基于 CMake JSON 解析的逐行检查。只消费本次进程产生的输出，不复用上轮成功文件。
- [x] Module 精确检查 `ModuleIdentityParse`、`ModuleIdentityFormat`、`ScopeAccessBorrowRelease`、`CatalogCreate/{1,8,32}`；Meta 检查 `DirectAccess`、`GeneratedAccess`、`DescriptionColdQuery`。Google Benchmark 运行 `--benchmark_dry_run` 并采集 JSON。ECS 分别启动 On、Off，各自在自己的输出中匹配 `FlecsProgressAndTypedQuery` 及框架实际生成的迭代后缀。Log 检查成功退出与六条 `BENCH` 记录的名称：Disabled、Accepted、FullDrop、ContentionDrop、FailureReport、DualOutputAndFlush。
- [x] 在当前桌面运行一键入口。Modular 应启动 3 个、Monolithic 应启动 5 个程序；单个模式中缺少适用程序即失败。记录 15 和 17 个场景的逐配置通过数。用失败样本核对诊断和返回码；日常脚本、full 均不调用这个专项。
- [x] 在新 README 给出三平台入口、实际路径、单目标重建、手动采样命令及并发边界。迁移 Module/Meta 的既有采样说明，保留既有性能数据的原始上下文，修复现行链接。提交 `test: 增加桌面性能基准一键验收`。

## 任务 4　三桌面验收与归档

- [x] 在 Windows 仓库根执行 `cmake -P Benchmarks/RunAcceptance.cmake`。Linux 执行 `ssh -o BatchMode=yes moozen-ubuntu 'cd /home/moozen/WindowsGit/PanguEngine && cmake -P Benchmarks/RunAcceptance.cmake'`。macOS 执行 `ssh -o BatchMode=yes moozen-macos 'cd /Users/moozen/WindowsGit/PanguEngine && cmake -P Benchmarks/RunAcceptance.cmake'`。核对各自的 BuildRoot、实际缓存、GoogleTest/GoogleMock 目标缺席，`ctest --test-dir <基准根> -N` 应枚举零项。
- [x] 三桌面在已准备的测试图按平台前缀运行 `ctest --preset <平台>-full -R '^(LocalBuildScripts|TestInfrastructure[.]BenchmarkIsolation)$' --output-on-failure`。确认注册与预期相符，并按仓库正式验收规则准备和运行桌面 full。已有对同一 Git tree、同平台与配置的完整结果可复用。对改动的 C++ 源文件按仓库规则做定向静态检查。
- [x] 已归档任务状态、关键提交、三平台验收及重试结论。最终补测完成后已清理本计划的临时工作区 `.superpowers/sdd/benchmarks-layout/`。


## 实施与验收记录（2026-12-10）

实施提交为 `d51eae6`（源码与夹具）、`5e5df6a`（配置根与脚本）、`8ef1747`（一键验收）。整体评审后在 `a27f1e2` 修正配置目录重定向检查、Windows 大小写兼容、Engine 输出根绑定和并发观测，并补全各开关组合的目标集合断言。此提交为最终迁移专项验收版本。

### 迁移专项

三台宿主分别从正式源码根执行 `cmake -P Benchmarks/RunAcceptance.cmake`，并执行 `Tests/Scripts/BenchmarkConcurrency.py` 验证同一 Modular 构建树的竞争请求。Windows、Ubuntu 和 macOS 均通过。每个平台 Modular Release 启动 3 个程序，验证 15 项；Monolithic Release 启动 5 个程序，验证 17 项，两个 ECS 程序分别取证。六个构建树的两个测试开关均为 OFF，CTest 枚举为零，目标清单中没有 GoogleTest/GoogleMock。三个并发探针均观察到第二个请求在第一次编译完成前到达，随后按各自请求完成 Game 和 Editor 构建。未创建按运行编号的结果目录。

独立 Meta-only 在迁移前报未知目标，迁移后 Windows 实际编译并链接成功。修正后的 `LocalBuildScripts` 与 `TestInfrastructure.BenchmarkIsolation` 在三个桌面均通过。Windows 用正式编译数据库验证单目标重建及六个基准源码的格式和静态检查。Module 的头文件诊断已修复并复查；ECS 的两条 `clang-analyzer-core.StackAddressEscape` 出自 Flecs 上游头文件。验收器的完整、缺项、错误、跳过和无效 JSON 样本均得到预期退出状态。

Ubuntu 首次非登录 SSH 配置缺少 `LLVM_ROOT`。显式选择宿主 LLVM 后重新配置并通过，移除本次失败的临时预检备份。macOS 首轮在编译期间碰到夹具头文件与包含目录正在调整，最终源码的重新配置、编译和运行均通过。

### 正式 full 与复验

| 平台 | 首轮 | 补测结果 |
| --- | --- | --- |
| Windows | 322/325 通过 | 两项 Renderer 在修订期间触发 Git 脏树锁；EngineHostDestructor 的 log-clean 子进程退出 0xc0000409。干净提交上三项均通过，最终定向检查 2/2 通过。 |
| Linux | 318/320 通过 | 两项 Renderer 初次触发脏树锁；Headless 在干净源码上通过，DesktopFrame 在已锁物理桌面上取帧超时，通过仓库指南的独立 Mutter/Wayland 显示补测通过，最终定向检查 2/2 通过。 |
| macOS | 318 通过，2 失败，1 跳过（共 321） | MetaClang 单独复验通过（391.91 秒）。LogAssertConfig 两次触发内部 30 秒超时后，正式定向重跑通过（376.34 秒）。累计 320 通过、1 跳过、0 失败。Renderer.DesktopFrame 按既有规则跳过，部署日志显示无物理 Metal 设备。 |

macOS 的 LogAssertConfig 前两次在无效日志级别 `-1` 的冷配置阶段超时。使用相同父工具链参数和独立冷缓存重放，33 秒后正常返回非零并报告 `PANGU_LOG_COMPILED_MIN_LEVEL must be an integer from 0 to 4`。诊断发生在根 CMake 引入 BuildOptions 时，早于基准开关与子目录接线。先前的[桌面验收记录](2026-12-08-project-integration-explicit-entrypoints.md)也记录过该用例在 Mac 上配置超时。

2026-12-10 在干净提交 `0c86600` 上，通过 Mac 的正式共享源码目录执行 `ctest --preset macos-full -R "^LogAssertConfig$" --no-tests=error -j1 --output-on-failure`。保持原有超时，CTest 返回 0，选中 1 项、通过 1 项；用例耗时 376.34 秒，总计 377.00 秒。
