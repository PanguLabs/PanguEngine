# 项目集成桌面验收

从 Windows、Linux 或 macOS 的仓库根运行。

```sh
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/GameEntryTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectDeploymentTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectBehaviorTests.cmake
```

在 Windows 同时验收 Modular Game 的复用与部署时，运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameAcceptance.cmake`。联合入口共享两张独立消费图和同一个物理 Engine 生产根，以非空 Ninja 基线检查已有对象、归档和链接产物的重复动作数为零。

- **GameEntry** 用内置 FixtureGameA、外部 FixtureGameB 验证双模式启动、呈现请求及退出顺序，对启动失败、帧失败、入口缺失和重复执行拒绝检查。Editor Modular 检查 A 的编辑器模块、B 的选择隔离，并验证错误模块 ID、缺失文件和源码归属拒绝。Windows 额外验证同一输入的二次链接。
- **BuildReuse** 验证显式清单切换、相邻项目隔离、共享 Editor 和插件构建边界。Windows 额外检查可写公开头、工具、C++ 和 Shader 的独立失效，以及 Monolithic 的共享 Engine 归档、Catalog 和严格版本锁。
- **ProjectDeployment** 从正式 `DeployGame` 生成 A/B 包，核对旧模块清退、用户文件保留、资源和未改动文件的字节及时间。搬移包后隐藏开发构建，核对自定义 Shader 像素和实际加载路径。Modular 缺失业务模块及 Monolithic 身份错误均应拒绝启动。Windows 在 Modular 包内追加一次 resize 与像素采样。
- **ProjectBehavior** 复用 Game Modular 图验证模块部署，复用启用测试目标的 Game Monolithic 图直接执行 MyGameProbe 和两个指定的 GoogleTest 用例。脚本用本轮 XML 验证用例确实执行。该入口还验证 Editor Modular、缺模块恢复和 ECS 双模式。

Windows 需要可用的图形设备和桌面会话。Linux 使用 [Wayland 桌面验收环境](../../../Renderer/README.md#linux-wayland-桌面验收)。macOS 在 Metal 不可用或缺少录屏权限时沿用观察器的降级判据。正式版本锁、插件与所有权注册由 [ProjectContracts](../../README.md#桌面-project-契约) 验证。

Windows 的产物根为 `Build/Windows/Tests/ProjectIntegration/`，Linux 和 macOS 分别为 `~/PanguEngineBuild/Linux/Tests/ProjectIntegration/` 和 `~/PanguEngineBuild/macOS/Tests/ProjectIntegration/`。各专项独立准备自己的夹具、日志、消费图和包。重跑会重置本专项的生成物。外部夹具的 `Engine.commit` 固定到本轮隔离 Engine 的真实 Git 提交。

BuildReuse 的命名边界用例在 `Native/<宿主类型>/` 下使用 `ProjectNameCollision`、`ModuleNameCollision` 和 `BooleanProjectName` 作为构建目录名。对应清单使用项目名 `A_B`、`A` 和 `OFF`。
