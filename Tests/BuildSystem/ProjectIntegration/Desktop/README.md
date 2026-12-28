# 项目集成桌面验收

从 Windows、Linux 或 macOS 的仓库根运行。

```sh
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/GameEntryTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectDeploymentTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectBehaviorTests.cmake
```

在 Windows 同时验收 Modular Game 的复用与部署时，运行 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameAcceptance.cmake`。联合入口共享两张独立消费图和同一个物理 Engine 生产根，以非空 Ninja 基线检查已有对象、归档和链接产物的重复动作数为零。

- **GameEntry** 用内置 FixtureGameA、外部 FixtureGameB 验证双模式启动、呈现请求及退出顺序，对启动失败、帧失败、入口缺失和重复执行拒绝检查。Editor Modular 检查 A 的编辑器模块、B 的选择隔离，并验证错误模块 ID、缺失文件和源码归属拒绝。Windows 额外验证同一输入的二次链接。
- **BuildReuse** 验证显式清单切换、相邻项目隔离、共享 Editor 和插件构建边界。Windows 额外检查可写公开头、工具、C++ 和 Shader 的独立失效，以及 Monolithic 的共享 Engine 归档、Catalog 和严格版本锁。
- **ProjectDeployment** 从正式 `DeployGame` 生成 A/B 包，核对旧模块清退、用户文件保留、资源和未改动文件的字节及时间。搬移包后隐藏开发构建，核对自定义 Shader 像素和实际加载路径。Modular 缺失业务模块及 Monolithic 身份错误均应拒绝启动。Windows 在 Modular 包内追加一次 resize 与像素采样。
- **AssetStage** 以独立 Project 消费图验证 Modular 和 Monolithic Game。每种模式配置一次，在构建之间增删和改名原件、修改初始映射，再将两种部署根搬移出构建图。两种模式都核对实际链接命令、Shipping 原件准入、失败后上次入口和用户文件保留。Windows 夹具向本进程原生窗口投递合成焦点和按键消息，并核对实际映射动作。
- **ProjectBehavior** 复用 Game Modular 图验证模块部署，复用启用测试目标的 Game Monolithic 图直接执行 MyGameProbe 和两个指定的 GoogleTest 用例。脚本用本轮 XML 验证用例确实执行。该入口还验证 Editor Modular、缺模块恢复和 ECS 双模式。

Windows 需要可用的图形设备和桌面会话。Linux 使用 [Wayland 桌面验收环境](../../../Renderer/README.md#linux-wayland-桌面验收)。macOS 在 Metal 不可用或缺少录屏权限时沿用观察器的降级判据。正式版本锁、插件与所有权注册由 [ProjectContracts](../../README.md#桌面-project-契约) 验证。

Windows 的产物根为 `Build/Windows/Tests/ProjectIntegration/`，Linux 和 macOS 分别为 `~/PanguEngineBuild/Linux/Tests/ProjectIntegration/` 和 `~/PanguEngineBuild/macOS/Tests/ProjectIntegration/`。各专项独立准备自己的夹具、日志、消费图和包。重跑会重置本专项的生成物。外部夹具的 `Engine.commit` 固定到本轮隔离 Engine 的真实 Git 提交。

BuildReuse 的命名边界用例在 `Native/<宿主类型>/` 下使用 `ProjectNameCollision`、`ModuleNameCollision` 和 `BooleanProjectName` 作为构建目录名。对应清单使用项目名 `A_B`、`A` 和 `OFF`。

## 桌面 Game 资产 Stage

在 Game 消费图设置 `PANGU_ASSET_STAGE_REQUEST:FILEPATH` 选择 Stage v1 策略文件。项目的 `Project.toml` 必须在 `[project]` 中声明持久、非零的 32 位十六进制 `id`。挂载等相对路径从策略文件目录解析。构建图提供项目身份、目标配置、宿主工具、支持文件和部署根。此开关默认留空。

构建 `<Project>ForGame` 发布到 `Development/`，构建 `<Project>DeployGame` 发布到 `Deploy/Stage/`。每轮成功后打印实际 Game 可执行文件路径，并在同一消费图的 `Generated/AssetStage/<Development 或 Deploy>/LatestReceipt.json` 记录批次、部署根和修订。开发与部署均可直接运行该可执行文件，通过 `--scene /Game/Scenes/origin.scene` 指定场景。支持文件变更时，生产者可能使用带摘要的同级部署目录。搬移时使用成功回执对应的完整目录。

macOS 将本地动态 Framework 作为完整原生支持单元交付，包括普通文件、目录和包内相对链接。工具在切换入口前复核整树，系统 Framework 由系统加载。POSIX 夹具对搬移包的同一份 Catalog 视图使用 Input API 重放按键并核对动作。macOS 在没有 Metal 设备时仍核对原生 Framework 装载、映射动作和正常清理。
