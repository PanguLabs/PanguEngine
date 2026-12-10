# PanguProject、宿主目标与构建树

2026-11-28 起草，2026-11-29 完成三轮设计确认。本文定义首版目标行为，实现基线见[构建系统](../../../wiki/foundation/build-system.md)和 [ADR-0014](../../../wiki/decisions/0014-source-plugins-project-build.md)。iOS 模板细节待专项设计。

## 项目与构建入口

PanguProject 是一个可由引擎打开、构建和运行的游戏项目。项目根的 `Project.toml` 标识该项目。场景属于项目内容，Game 和 Editor 是消费这些内容的目标。首版每个项目必须声明一个游戏模块，可以另声明一个编辑器扩展模块。

| 源码位置 | 用途 | 成功条件 |
| --- | --- | --- |
| `Projects/OriginGame/` | 正式渲染示例，收纳现有清屏、三角形、静态索引网格和逐帧变换 | 构建一次游戏后可以按场景分别运行和验收 |
| `Projects/X1Game/`、`Projects/X2Game/` | 最小 Native Projects，验证同树多项目 | 同一次 configure 后可分别选择目标，验证模块、插件及产物归属 |
| `../PanguProjects/RpgGame/` | 独立维护的外部游戏，验证外部接入 | 通过显式项目路径选择该工程，按用途和链接模式选择构建树 |

内部模式由 Engine 顶层一次 configure 纳入零到多个 Native Projects。构建引擎 Game 或 Editor 目标时，同时构建全部 Native Project 在该用途和链接模式下的产物。平台默认构建也遵循这一规则，例如 Windows 默认构建公共 Editor 宿主和三个项目各自的 Editor 模式产物。

同一张图也提供单项目目标。选择 OriginGame 的 Editor 目标时，一次备齐公共宿主、OriginGame 的游戏与编辑器模块及其依赖。X2Game 的普通源码编译失败会使引擎整体构建失败；只要配置成功，仍可单独构建 OriginGame。公共宿主只构建一次，单项目目标不引入其他项目的编译依赖。外部模式的一次配置包含一份 Engine 和一个指定 Project。内部与外部项目共用描述文件、模块约定和 Engine CMake 接口。

## 构建方式的取舍

采用**按用途分别配置构建树、按宿主和链接模式决定顶层**的方案。这样既能让多个内部游戏共用一组 Engine Target，又能让外部单体游戏拥有自己的最终链接和引擎修订。一次 configure 选择一个目标平台、用途、链接模式和编译配置，沿用现有单配置 Ninja 与统一 Module 链接策略。[统一链接模式](../../../wiki/decisions/0015-unified-link-modes-module-manager.md)

讨论过把所有外部游戏都作为独立顶层。这个方案适合单体游戏；外部 Modular 游戏若只构建模块并消费预编译引擎，还需要二进制 SDK 的导出和兼容契约。选定方案继续使用源码同图构建。另一个选择是在一棵树中同时提供默认的 Game Monolithic 和 Editor Modular，这会为同一 Engine Module 建立两套链接目标。分别配置用途后，每张图有确定的链接模式。

| 用途与链接模式 | 内部项目 | 外部项目 | 宿主 |
| --- | --- | --- | --- |
| Game + Monolithic | Engine 为顶层，树内有各游戏自己的最终链接目标 | Project 为顶层，选择并锁定 Engine 后调用现有源码接入入口 | 引擎可构建 `PanguGame`，项目静态集成业务模块并构建自己的 Game |
| Game + Modular | Engine 为顶层，纳入各内部项目 | Engine 管理的单外部项目树，以显式 Project 路径 configure | 通用 `PanguGame` 加载选中项目的游戏模块 |
| Editor + Modular | Engine 为顶层，纳入各内部项目 | Engine 管理的单外部项目树，以显式 Project 路径 configure | 通用 `PanguEditor` 加载选中项目的游戏模块和编辑器扩展 |
| Editor + Monolithic | 首版配置时报告不支持 | 同左 | 首版交付 Modular Editor |

Windows、macOS、Linux 默认 **Editor + Modular**，可显式选择 Game。Android、iOS 默认 **Game + Monolithic**，移动端首版用途为 Game。Game 的默认链接模式为 Monolithic，也可显式选择 Modular，移动平台范围见下文。外部 Modular 构建使用该项目选择并校验的 Engine 修订。兼容的外部 A、B 可以先后使用同一套引擎管理的树，切换时重新配置。各项目保有上一次成功构建的模块、资源和部署清单。在引擎修订、平台、工具链、用途和编译配置相同且共享宿主兼容时，构建 B 后仍可用通用宿主直接启动 A，无需再次配置或构建 A。

## 源码目录与描述文件

Engine 和 Project 根目录有相同的七个公共目录。Engine 另外保留工具链、构建工具、脚本和文档等专用目录。

| 目录 | 归属与用途 |
| --- | --- |
| `Assets/`、`Config/`、`Shaders/` | 各自持有的资源、配置和着色器源文件 |
| `Source/`、`Plugins/`、`Tests/` | 各自持有的源码、插件和测试 |
| `Build/` | Windows 宿主的本地输出入口；其他宿主使用下节指定的本地根 |

项目名作为构建和输出身份。OriginGame 在清单中显式声明游戏模块和编辑器模块，分别对应 `Source/OriginGame/` 和 `Source/OriginEditor/`。X1Game 和 X2Game 各自只声明一个最小游戏模块，Editor 仍可打开这两个项目。

```toml
[project]
name = "OriginGame"

[modules]
game = "OriginGame"
editor = "OriginEditor"
```

配置时枚举引擎 `Projects/` 的直接子目录，跳过没有 `Project.toml` 的目录。发现清单后必须验证必填字段、名字能否安全用作构建名和路径分量、声明的模块目录是否存在，以及同图项目或目标名是否冲突。校验失败立即终止配置，报告具体项目、路径和原因；名称冲突时报告两个来源。多个项目不得因大小写或同名而写入相同输出位置。项目增删和清单变更在重新配置时生效。外部入口接受显式项目根或描述文件。具体命令行参数与 CMake 函数拼写由实施者按仓库命名规范确定。

普通 Native Project 提供 `Project.toml` 和 `Source/<模块名>/` 下的模块源码即可构建。模块目录新增的普通 `.cpp` 在下一次构建时自动纳入，无需手工维护文件列表。外部项目模板额外提供薄顶层 `CMakeLists.txt`，供外部 Game + Monolithic 从自身顶层接入。两种入口都复用 Engine 的通用 `cmake/` 脚本。项目可在自身 `cmake/PanguProject/` 显式补充原生依赖或特殊构建步骤。项目清单负责身份和模块角色，原生依赖由 CMake Target 表达，插件用 `Plugin.toml` 声明身份。清单解析和发现逻辑优先复用 C++ 构建工具，CMake 负责接线。

外部项目由开发者或 CI 预先准备 Engine checkout，向构建入口提供本地路径，由入口校验项目锁定的提交。源码缺失或修订不符时，诊断给出期望提交、本地路径及能读取到的实际修订。团队可以用 Git submodule 提供该 checkout。内部项目与 Engine 同仓，由同一提交确定修订。

### 按项目和用途选择插件模块

项目在 `Project.toml` 的可选 `[plugins]` 表中声明要消费的插件模块。免写 CMake 的项目和带自定义构建脚本的项目使用同一入口。`game` 和 `editor` 分别列出该项目对应宿主显式选择的模块，省略某项或使用空数组都表示该用途没有额外选择。例如 X1Game 在自己的清单中加入以下片段，就可以只在 Editor 中使用检查工具。

```toml
[plugins]
editor = [
    { id = "x1.inspector", modules = ["X1Inspector"] },
]
```

`id` 引用插件在 `Plugin.toml` 中声明的稳定 `plugin.id`。`modules` 列出该插件提供、供当前宿主使用的模块名。同一插件提供多个模块时，项目可以为 Game 和 Editor 选择不同的集合。插件自身的 CMake 负责定义实际模块 Target 及其原生依赖。

Native 多项目同图时，引擎插件只扫描一次。解析每个项目的声明时，可见范围为引擎和本项目的 `Plugins/`。配置阶段校验插件可见、模块存在且归属于指定插件；失败时报告项目、用途、插件 ID 和涉及的模块名。沿用同图 `plugin.id` 全局唯一契约，不同来源的 ID 或实际 CMake 目标名冲突时列出两个来源。

通用构建脚本把选择落实到该项目、该用途的目标依赖，Monolithic 生成对应宿主的静态 Catalog，Modular 生成项目的动态部署清单。多个项目共用同一个插件 Target 时，各自的消费、部署和激活集合仍按项目及用途确定。[Plugin 构建与消费契约](../../../wiki/decisions/0014-source-plugins-project-build.md)

## 平台根目录和产物归属

下表是**平台输出根**。`<ProjectName>` 取自项目清单，内部和外部遵守同一规则。引擎托管构建树也按源码归属输出项目模块和生成文件。

| 目标平台 | 构建宿主 | Engine 平台根 | 每个 Project 的平台根 |
| --- | --- | --- | --- |
| Windows | Windows，NTFS | `<Engine>/Build/Windows` | `<Project>/Build/Windows` |
| Android | Windows，NTFS | `<Engine>/Build/Android` | `<Project>/Build/Android` |
| Linux | Ubuntu，ext4 | `~/PanguEngineBuild/Linux` | `~/PanguProjectBuild/<ProjectName>/Linux` |
| macOS | Mac，APFS | `~/PanguEngineBuild/macOS` | `~/PanguProjectBuild/<ProjectName>/macOS` |
| iOS | Mac，APFS | `~/PanguEngineBuild/iOS` | `~/PanguProjectBuild/<ProjectName>/iOS` |

Linux、macOS 和 iOS 的构建树、中间文件、可执行产物、动态模块及包均留在对应宿主本地磁盘。源码仍从既有共享挂载读取。以 macOS 的外部 Modular Editor 为例，引擎宿主从 `~/PanguEngineBuild/macOS` 下运行，RpgGame 的模块从 `~/PanguProjectBuild/RpgGame/macOS` 下定位。Windows/Android 同理按各源码所有者的 NTFS 平台根定位。[宿主文件系统约定](../../../wiki/decisions/0012-host-local-build-trees.md)

配置树的 `CMakeCache.txt` 和顶层 Ninja 图归配置发起者。平台根以下按用途、链接模式、编译配置及必要的构建上下文隔离。共享目标只在兼容的引擎修订与工具链上下文中复用。项目各自拥有业务对象、Meta/Catalog 生成物、模块、着色器和部署清单。Ninja 全图管理文件随顶层构建树保存。不同工作区若碰到同名项目的宿主本地目录，须识别已有源码归属并拒绝覆盖，给出两个源码路径。实施者确定平台根内的具体子目录拼写及已有缓存的迁移提示。

这里的所有权包括物理落盘位置。例如在 Linux 的 Native Editor 树中，OriginGame 业务目标的对象文件位于 `~/PanguProjectBuild/OriginGame/Linux` 下，Engine 自身的对象文件位于 `~/PanguEngineBuild/Linux` 下，两者接受同一张顶层 Ninja 图调度。验收从实际编译命令和产物路径核对这一点。

## 宿主与模块产物

以下文件名是 Windows 的验收实例。内部 OriginGame 和外部 RpgGame 采用同一命名规则，替换清单中的模块名即可。其他桌面平台沿用对应的程序、动态库后缀与平台惯用前缀。平台名只出现在目录层级。

| 选择 | Engine 所有的程序 | OriginGame 所有的主要产物 |
| --- | --- | --- |
| Editor + Modular | `PanguEditor.exe` | `PanguEditor-OriginGame.dll`、`PanguEditor-OriginEditor.dll` |
| Game + Monolithic | 可单独构建 `PanguGame.exe` | `OriginGame.exe`，游戏模块静态链接入项目宿主 |
| Game + Modular | `PanguGame.exe` | `PanguGame-OriginGame.dll` |

`PanguGame-` 和 `PanguEditor-` 前缀只用于 Project 模块的动态库文件名。Engine Runtime Module 沿用现有命名，例如 Renderer 的真实目标 `PanguRenderer`、别名 `Pangu::Renderer` 和 Windows Modular 产物 `PanguRenderer.dll`。Project 模块的逻辑名称和运行时 ModuleId 也独立于宿主前缀。

开发时，每次启动 Modular 宿主都可显式传入 `Project.toml`，由该项目及用途的部署清单提供模块 ID 和文件路径。同一个 `PanguEditor` 可先后打开三个 Native Project，无需重新构建。未指定项目时只启动引擎自身并支持正常退出。Game 激活游戏所需模块；Editor 激活游戏模块及项目声明的编辑器扩展。宿主报告所选项目和激活模块。OriginEditor 必须在实际执行 Module 生命周期回调时产生带项目名的事件，使验收能区分扩展已执行和仅找到其 DLL。首版 Editor 的交付边界是选择项目、激活模块并正常退出，编辑器 UI 留待独立设计。

桌面两种 Game 都提供可搬移的部署目录。Monolithic Game 随项目可执行程序带齐所需运行库、资源、着色器和配置。Modular Game 在显式部署时才组装，把通用 Game 宿主、引擎运行库、选中项目的业务模块、部署清单及运行所需内容收集到同一目录。部署后程序从包内定位依赖和数据，在无法访问 Engine 与 Project 源码及原构建目录时也能启动游戏。

### Game 从模块激活到执行游戏

Application 定义游戏模块与 Game 宿主共用的运行入口契约。项目清单的 `modules.game` 指定唯一提供者。游戏模块通过既有 Module 注册流程声明其宿主作用域的游戏入口；Game 宿主在 EngineHost 进入 Ready 后，按所选游戏模块的 ModuleId 取得该入口的受保护借用。缺少入口、同一游戏模块重复提供入口或获取失败时，启动失败并报告项目、模块和原因。Modular 的模块来自动态部署清单，Monolithic 的模块来自静态 Catalog；模块就绪后，两种宿主遵循同一调用顺序。[EngineHost 生命周期与借用](../../../wiki/core/engine-host.md)

1. **开始游戏。** 宿主向所选入口传入本次启动的项目和可选场景名，调用一次游戏启动逻辑。游戏模块选择场景并提供其业务状态及绘制所需的数据。开发态未选择项目时，维持引擎自身的最小启动行为。Editor 打开项目只执行既有的模块激活流程。
2. **执行帧。** 图形游戏由 Application 持有平台事件循环。在可绘制帧上，窗口线程将本帧借用的 `GraphicsContext` 交给所选游戏入口，由游戏返回继续、停止或错误。Android 窗口撤销期间暂停图形帧回调，新窗口就绪后恢复同一游戏会话。宿主可执行文件不直接引用任何项目的 `OnFrame` 或几何数据符号。[现有帧接口](../../../Source/Runtime/Application/Public/PanguApplication.h)
3. **结束游戏。** 启动成功后，无论游戏请求停止、窗口正常关闭还是帧执行失败，宿主都停止派发新帧，在仍持有有效借用时调用一次游戏结束逻辑，然后释放入口并关闭 EngineHost。启动失败则清理已取得的资源，跳过帧循环。模块卸载前必须完成所有在途回调。

### 项目着色器的运行时查找根

构建时，`Shaders/` 提供源码；运行时，Renderer 使用**本次启动所选项目、用途、配置和图形后端**对应的编译产物。所需的引擎着色器也显式纳入该项目使用的着色器集合。宿主在打开 Renderer 前确定查找根，并在设备重开或窗口重建时沿用。此约定只调整项目着色器的定位，Forge 的 GPU 配置等其他资源仍按各自的部署规则加载。[渲染与 Forge 资源约定](../../../wiki/runtime/rendering.md)

| 运行方式 | 如何定位所需着色器 |
| --- | --- |
| 桌面开发态 | 从选中项目及用途的部署清单取得其 Project 平台输出根内的着色器目录。即使 `PanguGame` 位于 Engine 输出根、工作目录另在他处，也从该项目的 `CompiledShaders/<Forge平台>/` 读取。 |
| 桌面可搬移部署 | 部署时把所选集合放入包内，清单以包内相对路径定位 `CompiledShaders/<Forge平台>/`。整个目录搬移后从新位置解析。 |
| Android APK | 打包所选项目及 Gradle 变体生成的 `CompiledShaders/ANDROID_VULKAN/`，由 Forge 的 `PathStatement.txt` 挂载 APK 资源。恢复绘制时使用同一 APK 内的集合。[Android 打包约定](../../../Tests/Renderer/PresentationCheck/AndroidStudio/README.md) |

两个项目可以拥有同名、不同内容的着色器。所选项目缺少本次绘制必需的字节码时，报告项目、后端和缺失的相对路径，按渲染错误处理；即使公共宿主目录或另一个项目有同名文件，也不得用它补齐。iOS 模板中的包内布局随该模板确定。

## OriginGame 与移动平台

OriginGame 默认展示逐帧变换的索引网格。清屏、三角形、静态索引网格和逐帧变换均可单独启动。桌面通过启动参数指定场景名，Android 启动 Activity 时传入相同的场景名。画面验收复用一次构建的应用及资源包，逐场景检查并报告结果。保留对最小着色器部署、无图形消费、窗口恢复等独立契约的等效覆盖后，再合并重复夹具。X1Game 和 X2Game 只需能证明独立构建、加载和归属。[现有渲染项目](../../../Tests/Renderer/Project/CMakeLists.txt) · [测试维护约定](../../../Tests/README.md)

Android 使用从现有 NativeActivity Android Studio 工程提取的 PanguGame 模板。构建引擎 Android Game 目标时，全部 Native Project 按该配置完成原生编译和链接。打包是单独的项目操作，例如选定 OriginGame 后，模板仅组装该项目的 APK。模板负责 Gradle、Manifest、NativeActivity、原生目标连接及资源打包，保留现有 AGDK 与 Vulkan 接线。默认打包 Monolithic Game，NativeActivity 按 Android 约定加载 APK 内的原生库。保留 Android Modular 显式配置的包内容、窗口重建和恢复绘制验证。Gradle/CMake 缓存及 APK 按所有权、平台和配置存放。[现有 Android Studio 工程](../../../Tests/Renderer/PresentationCheck/AndroidStudio/README.md)

iOS 同样需要用于构建 PanguGame 的平台模板，默认 Game + Monolithic，按上表在 Mac 的 APFS 上生成产物。**模板的具体形态待定**，包括宿主入口、工程生成方式、签名和设备交付流程。已有 iOS 原生编译与链接可作为基线，模板完成、应用签名及设备运行分别记录验证状态。

## 验收

1. **发现与源码。** 在隔离夹具中，用清单和约定目录构建最小游戏；向模块目录加入一个实现文件，在下一次构建验证其已参与编译。无清单目录被跳过。分别制造缺少游戏模块字段、缺少声明的模块目录及目标重名，核对配置失败及路径诊断。
2. **全部与单独构建。** 在 Native Editor Modular 和 Native Game Monolithic 两棵树中，分别构建引擎用途目标并检查三个项目的对应产物。在同一次配置下依次单独构建 A、B、再回到 A，验证产物归属和无变化增量。用夹具给 X2Game 的普通源码引入编译错误，验证全部构建失败而单独构建 OriginGame 成功。
3. **Editor 激活。** 用同一份 Editor 程序分别启动 OriginGame、X1Game 和 X2Game。OriginGame 验证游戏与编辑器模块均已激活，并观察 OriginEditor 回调产生的项目事件。另两个项目验证仅声明游戏模块也能打开并退出。无项目启动时验证引擎自身的最小生命周期。
4. **外部项目切换。** RpgGame 以独立顶层构建 Monolithic Game，以引擎管理的单外部项目树分别构建 Modular Game 与 Modular Editor。覆盖显式 checkout、缺失和修订不符诊断。在兼容的外部 A、B 夹具上执行“构建 A → 构建 B → 直接运行 A”，检查实际选择的项目、模块路径和资源；B 的部署只包含 B 的依赖。
5. **桌面交付。** 分别移动 Monolithic Game 和显式组装的 Modular Game 部署目录，在无法访问源码和原产物目录的环境里启动指定场景。对 Modular 额外核对业务模块和引擎运行库实际从搬移后的目录加载。
6. **五平台。** 核对各平台默认用途、链接模式和输出根。Windows 检查表中精确文件名，Linux/macOS/iOS 核对中间与最终产物的物理路径。验证不同配置共存，以及重名项目和不支持用途的配置诊断。
7. **渲染与移动。** 直接启动 OriginGame 观察网格变换，在同一桌面程序上按名字分别验收四个场景。Android 先同步构建三个游戏的原生目标，再只为 OriginGame 生成并安装 APK。通过同一 APK 验证默认场景、按同名参数选择四个场景、窗口重建和恢复绘制。Apple 平台按实际证据分别记录交叉链接、打包和设备运行，iOS 模板依其后续设计验收。
8. **插件选择与隔离。** 仅在 X1Game 的 `plugins.editor` 中选择 `x1.inspector` 的 `X1Inspector` 模块。检查 X1Game 的 Editor 部署清单并观察该模块实际激活；确认 X2Game 的 Editor 及 X1Game 的 Game 均未部署或激活它，X1Game 的 Monolithic Game Catalog 也不含该模块。在隔离夹具中把同一选择改到 `plugins.game`，验证 Monolithic Game Catalog 收录该模块且运行时激活。分别引用不可见插件、不存在的模块以及属于其他插件的模块，核对配置失败和归属诊断。
9. **同一 Game 宿主执行不同业务。** 用同一份 Modular `PanguGame` 分别启动 A、B。由各自游戏模块的启动、帧和结束逻辑记录可区分的结果，核对调用顺序及一次结束。另用入口缺失和帧失败用例分别验证启动拒绝与有序退出；只看到模块加载或激活日志不足以通过。
10. **同名着色器隔离。** 两个渲染夹具在相同相对路径提供会绘出不同颜色的着色器。在兼容的外部 Modular 树中构建并运行 A，再构建并运行 B，最后从无关工作目录直接运行 A，依次核对 A、B、A 的实际取色。另在隔离副本中移走 A 的必需字节码，同时保留 B 的同名文件，确认 A 报告缺失。桌面部署搬移后重复取色；Android 在窗口重建后核对所选项目的画面。

RpgGame 实仓承担外部接入验收。建议先在 Engine 仓库用受版本控制的独立夹具验证公共接入接口与原有 `find_package` 消费路径，再在 RpgGame 仓库添加 `Project.toml`、锁定支持该入口的 Engine 提交，运行三种支持的组合并记录两个仓库的修订。已有独立项目可继续使用原先锁定的 Engine 版本。正式 Engine 测试可使用夹具在单独检出的仓库中重现。

正式实施时同步更新受影响的构建、目录、宿主、平台及测试规范，并记录对既有单 Project 构建布局的扩展。
