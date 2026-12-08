# ProjectIntegration 显式验收入口迁移

> 设计已确认。

迁移 `Projects/OriginGame/Tests` 内的通用项目集成验收。六个专项保留独立的 `cmake -P` 入口。原 MyGame 夹具中的三个用例改由脚本显式构建并执行。

## 方案

- **采用 `Tests/BuildSystem/ProjectIntegration`。** 用户选择复用原目录，以项目集成命名这组验收。桌面和 Android 脚本分别保留在 `Desktop/`、`Android/`，沿用原文件名与相互引用。
- `Tests/BuildSystem/ProjectContracts` 也可容纳这些脚本。采用该目录会将启动、部署和打包验收与现有清单、版本锁及归属检查并列。现有 `ProjectContracts/Run.cmake` 继续调度原有专项。

这次复用目录名，旧 `ProjectIntegration.*` 注册仍保持退役。六个专项继续从仓库根用 `cmake -P` 加完整脚本路径执行。

## 配置与运行

| 内容 | 位置与接口 |
| --- | --- |
| `GameEntryTests.cmake`、`BuildReuseTests.cmake`、`ProjectDeploymentTests.cmake`、`ProjectBehaviorTests.cmake`、`WindowsGameAcceptance.cmake` 及各自专用的辅助与场景脚本 | `Tests/BuildSystem/ProjectIntegration/Desktop/`，保留 `Behavior/` 下的场景脚本 |
| `AndroidPackageTests.cmake` 和对应 Python 辅助脚本 | `Tests/BuildSystem/ProjectIntegration/Android/` |
| `BehaviorFixture.cmake`、`ProjectBehavior/` | `Tests/BuildSystem/Fixtures/`，与现有共享宿主和 Physics 夹具同级 |

`BehaviorFixture.cmake` 提供项目夹具准备函数，供桌面验收、`TestOwnership`、`Plugins` 和 `Incremental` 共用。`ProjectBehavior/` 提供 MyGame 的模块、插件、宿主与测试源码，`mobile-link` 也从这里取用移动宿主和 ECS 夹具。

## 移除示例项目耦合

- 从迁入的测试中删除针对 `OriginGame`、`X1Game` 和 `X2Game` 的专属场景与断言，包括项目身份、特定 Editor 扩展、实际游戏画面、资源内容和 APK 名称。
- 通用的启动、项目切换、独立消费、引擎复用、部署和打包契约用中性夹具表达。迁入脚本及其调用的准备代码不得从这三个示例项目读取或复制源码、清单、资源和构建产物。
- 同一套最小源码模板在专项产物目录下生成 `FixtureEngine/Projects/FixtureGameA/` 和 `FixtureGameB/`。A 是隔离 Engine 的内置项目，B 使用正式外部项目模板和严格的 `Engine.commit`。两者使用不同的模块 ID、资源标记和消费根，以验证切换、隔离和兼容产物复用。业务宿主、插件和 ECS 场景继续复用共用的 `ProjectBehavior`。
- 夹具身份、日志标识和产物期望使用中性名称。示例项目自身的源码与构建目录保留原有归属。

脚本根据迁移后的位置定位仓库根，再选择隔离夹具。同步更新活跃脚本的 include、Python 导入和现行文档。历史方案和验收记录保留当时的路径及名字。现有 `mobile-link` 的交接范围是共用夹具引用。

六个外层入口不登记到 CTest。移除 MyGame 的三处注册，保留 `MyGameProbe`、Gameplay 依赖检查和插件协作检查的可执行目标。调用脚本检查程序的退出状态。两项 GoogleTest 以原用例名筛选，要求选中并通过指定用例。

模块部署继续使用 Game Modular 图，插件协作继续使用 Game Monolithic 图。`TestOwnership` 在自己准备的隔离工程内使用最小探针验证项目测试的启停、`owner`、插件归属、准备目标和实际执行。探针使用独立名字，复用该专项原有的夹具准备和构建图。

## 运行验收与复用

- Game Modular 和 Monolithic 的正式部署包搬移后各验证一次真实首帧、包内项目 Shader 与加载来源，并保留身份和模块缺失的拒绝检查。Windows Modular 包额外保留一次自定义 Shader 首帧后的窗口调整检查。其余重复的窗口调整和重绘由 Renderer 验收覆盖。macOS 沿用设备或录屏权限不可用时的现有判据。
- Android 保留通过 `:app:assembleAgdkDebug` 生成的两种链接模式的实际 ARM64 Debug APK。检查 CLI 与 AGP 的原生产物复用、项目与资源隔离和删除、缓存与 ABI 拒绝、Swappy 变体及清理。重叠的 Gradle 打包轮次可合并，按各项独立断言验收。
- Windows 同时验证构建复用和部署时，优先用 `WindowsGameAcceptance` 跑共用阶段。它核对两个消费图指向同一个物理 Engine 生产根、Ninja 基线非空，以及已有产物的重复编译、归档和链接动作均为零。`BuildReuse` 的 Editor 与单体归档场景各自保留。六个入口仍可独立准备并执行。

## 构建产物目录

Windows 桌面产物放在仓库的 `Build/Windows/Tests/ProjectIntegration/`。

```text
Build/Windows/Tests/
├── Engine/
└── ProjectIntegration/
    ├── GameEntry/
    ├── BuildReuse/
    ├── Deployment/
    ├── ProjectBehavior/
    └── GameAcceptance/
```

`Tests/Engine/` 继续承载 Engine Full。每个专项在自己的目录下准备生成的夹具、构建图、部署包和日志。兼容的消费者共享该专项内的物理 Engine 生产根，保留各自的消费根。`GameAcceptance` 共用 Game Modular 生产根，`ProjectBehavior` 保留已合并的宿主构建图。

Linux 和 macOS 在各自的本地 BuildRoot 下使用 `Tests/ProjectIntegration/<专项>/`。Android 打包夹具、APK 和日志归 `Build/Android/Tests/ProjectIntegration/AndroidPackage/`。

## 验收

- 核对迁移后六个显式入口及所有共享夹具调用方。旧项目测试源码路径的有效引用为零。
- 检查迁入的入口、场景和夹具准备调用，确认三种示例项目的专属断言与有效依赖均已移除。通用断言从中性夹具的实际行为和产物取得证据。
- 核对各专项的构建根、部署包和日志均位于约定的宿主或目标平台目录。
- 核对 Engine Full 名称集合。MyGame 的三个旧 CTest 名称从其项目消费图移除，原三个程序通过显式入口实际执行。
- 实跑受影响平台上的显式桌面、Android 和移动链接专项。Windows 重叠阶段走联合入口，其余独有场景各验证一次。Engine Full 以注册名称集合核对为准。
- 对照物理生产根、Ninja 实际动作和运行结果，核实六个入口能够独立准备，并确认模块部署与插件协作沿用已合并的宿主图。
