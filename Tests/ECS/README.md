# ECS 测试与基准

## 桌面运行

- `PanguEcsWorldTests.*` 覆盖原生类型身份、显式组件绑定、推进、World 隔离和借用释放。
- `PanguEcsWorldTests.WorldRenderScene.*` 使用替身 Renderer 后端，覆盖首次同步、共享逻辑资源、最终变换、部分更新、场景级绘制门控、实体代际复用和帧外 World 退休。测试也覆盖跨视图使用同一同步结果、资源释放失败后的重试、设备重开和关闭。通过 OriginGame 使用的文档帧路径验证部分同步失败和设备恢复暂停后从最新 World 继续。
- `SceneGraph.ProjectScene` 构建独立 Docking 工程，从隔离的实际部署包加载并呈现一帧。移开夹具的源 Assets 后，对照 Game、无 GPU World 和 Editor 的预览及试玩中七个稳定节点的字段、引用和变换。Windows 和 Linux 需要桌面窗口与 GPU。macOS 若报告无渲染设备，仍在启动阶段校验部署包和 World。
- `FlecsMissingComponentRegistration` 以隔离进程执行登记成功和遗漏登记对照，检查上游诊断及失败退出。Release 和 Debug 均可运行。
- `ProjectContracts` 的 `EcsWorld` 从独立 Project 构建并运行 `MyGameEcsHost`，覆盖 Gameplay/Consumer 的组件和枚举绑定、推进、多宿主、单关与回滚。Modular 检查实际 flecs 导入、加载路径与 Gameplay 原生卸载顺序，Monolithic 检查最终链接的 Query 与 flecs。
- 父 Scope、宿主整体关闭与外部 Pin 的回归在 `Tests/EngineHost` 和 `Tests/Module`。

在 Windows 使用以下命令，Ubuntu 真机和 macOS 分别换为 `linux` 和 `macos`。正式 Project 回归使用干净 Git 提交且关闭本地锁覆盖。分别按 `Monolithic` 和 `Modular` 配置。

```powershell
cmake --fresh --preset windows-tests -DPANGU_LINK_MODE=Modular -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
cmake --build --preset windows-full
ctest --preset windows-full -R '^(PanguEcsWorldTests\.|FlecsMissingComponentRegistration$)' --no-tests=error --output-on-failure
ctest --preset windows-full -R '^SceneGraph[.]ProjectScene$' --no-tests=error --output-on-failure
ctest --preset windows-full -L '^area\.(engine-host|module)$' --no-tests=error --output-on-failure
cmake -Dcase=EcsWorld -DPANGU_LINK_MODE=Modular -P Tests/BuildSystem/ProjectContracts/Run.cmake
cmake -Dcase=EcsWorld -DPANGU_LINK_MODE=Monolithic -P Tests/BuildSystem/ProjectContracts/Run.cmake
```

## 移动最终链接

在 Windows 验收 Android，在 macOS 的正式挂载路径验收 iOS，各运行 Monolithic 和 Modular 的 `cmake -P` 专项。Android 实际链接导出入口及 caller，iOS 链接同源可执行程序。检查由宿主执行，移动设备运行、打包和签名单独验收。[移动端最终链接专项](../BuildSystem/README.md#移动端最终链接专项)

## Release 断言对照基准

Windows 示例使用根 Monolithic Release 配置。两份程序使用同一源码并各静态链接一份 flecs。On 使用生产目标，Off 仅去掉 `FLECS_KEEP_ASSERT`。每个样本建立 10,000 个已登记组件实体，预热 128 帧，计时 8,192 帧。每帧进行一次 `progress(0.016)`、一个更新组件的 System 和一次遍历实体的 typed query。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/build.ps1 benchmarks -LinkMode Monolithic
./Build/Windows/Benchmarks/Monolithic/Release/Bin/PanguFlecsAssertBenchOn.exe --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
./Build/Windows/Benchmarks/Monolithic/Release/Bin/PanguFlecsAssertBenchOff.exe --benchmark_repetitions=5 --benchmark_report_aggregates_only=true
```

断言策略与实测数据分别见 [ECS 规格](../../docs/superpowers/specs/2026-11-17-ecs-world-design.md#7-执行线程和错误边界)及[最终验收](../../docs/superpowers/plans/2026-11-18-ecs-world.md#ecs-交付验收)。
