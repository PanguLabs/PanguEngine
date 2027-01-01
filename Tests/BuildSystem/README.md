# 构建系统集成测试

本目录验证 Engine 的构建接线、源码插件与独立 Project 集成、生成代码接线和测试基础设施。
目录名、CTest 名称和显式专项按被测职责命名。

正式 OriginGame 的 Desktop、Android 和 iOS 集成脚本都调用 `ProjectIntegration/VerifyAssetBoundary.py`。可用 `python -B Tests/BuildSystem/ProjectIntegration/VerifyAssetBoundary.py --self-test` 运行泄漏和旧回执负例。复核单次发布时传 `--receipt` 和 `--inventory`，两者必须属于同一批次，且实际部署目录或移动包尚未移走。加 `--previous-receipt` 可比较同目标两批次的 Catalog 和资产成员摘要，需保留上次的部署清单。完整编译、宿主验包和设备运行分别记录。

Windows 下的 `Window.IndependentProject` 使用独立 BuildRoot 验证 Modular 和 Monolithic 正式包，需要可用的 D3D12 桌面、Ninja 和 llvm-readobj。它在清空 PATH 的独立进程中验证窗口请求、实际模块加载、缺失 DLL 和输入资源损坏。后台窗口只有因失焦被拒绝的指针获取请求可不成功。配套的 `Input.IndependentProject` 和 `Renderer.Headless` 检查无窗口边界，`Input.Deployment` 检查 Stage 增量发布，该项只在 Full 集合运行，见[输入部署筛选命令](../README.md)。运行前保持 Engine 工作区干净，嵌套构建沿用 `PANGU_TEST_BUILD_JOBS`。

| 目录 / 文件 | 职责 |
| --- | --- |
| `ProjectIntegration/` | 桌面启动、构建复用、部署、项目行为与 Android 打包的显式验收 |
| `PluginIntegration/` | 源码插件构建接线、宿主工具引导、源码和文件链接变化引发的失效重建；登记 Engine 的三个插件回归 |
| `ProjectContracts/` | 桌面 Project 构建与消费的显式专项 |
| `Fixtures/` | 共享生产图、插件夹具和构建日志工具 |
| `TestInfrastructure/` | 测试注册、分类、依赖与基准隔离、构建工具测试准备及 workflow 完整性 |
| `ModuleLinkModes/` | Monolithic / Modular 配置与同目录切换、三个桌面平台的旧运行库清理和用户文件保护 |
| `MobileLink/` | Android 和 iOS 的 Engine 与独立 Project 最终链接、目标架构和 Query 检查 |
| `RuntimeDeployment/` | Linux 和 macOS 的运行库部署与搬移专项，包含 macOS Framework 资源和清理回归 |
| `PanguMeta/` | Meta 注册、增量、失败恢复、BuildRoot 归属与 Project 切换 |
| `DiagnosticsConfig/` | `DiagnosticsConfig.ConsumerMatrix` 验证 Engine 到 Project 的诊断配置传播、第三方宏隔离、Fatal 退出与 Log 零分配；`DiagnosticsConfig.InvalidLogLevel` 通过最小 CMake 工程验证非法日志级别的配置诊断 |
| `EnvironmentTests.cmake` | 工具链环境变量缺失时的配置预检 |

## 移动项目部署

Windows 在仓库根运行第一条命令。macOS 在共享源码根运行第二条。两项均使用正式 OriginGame 的独立副本，分别构建 Monolithic 和 Modular。原有同目录的 `AssetStageTests.cmake` 继续单独验证Stage 选择与发布。

```sh
cmake -P Tests/BuildSystem/ProjectIntegration/Android/OriginAssetTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/iOS/OriginAssetTests.cmake
```

Android 的结果位于 `Build/Android/Tests/OriginAssets`，iOS 位于 `$HOME/PanguEngineBuild/iOS/Tests/ProjectIntegration/OriginAssets`。每模式检查本轮回执、最终链接和原生依赖，从 APK 或 App 实读入口、Catalog、输入索引、KTX 和整体网格。共用校验器还注入重复路径、错误目标、同长错纹理及其他批次回执。iOS 缺少 Metal 编译器时要求包内没有残留字节码，并单列工具缺失。

仅在已授权的 Android 真机上执行下列命令。按[真机操作指南](../../docs/misc/unlock-android-screen.md#选择设备)选择设备并确认已解锁。下例适用于单个在线连接。多个连接时，给选择脚本传入 `-Serial` 和完整设备标识。两模式先核对 APK 摘要，再依次安装、启动并关闭测试包 `org.panguengine.originassets`。以启动标记和 PID 隔离日志，用 ADB 合成触摸，核对 SurfaceFlinger 呈现、后台恢复、同一窗口中的设备重开与关停。此流程不验证实体触摸或像素。

```powershell
$serial = .\Scripts\resolve-android-serial.ps1
cmake -DverifyDevice=ON "-DANDROID_SERIAL=$serial" -P Tests/BuildSystem/ProjectIntegration/Android/OriginAssetTests.cmake
```

### 手动安装后续验

若 ADB 安装失败，按[真机操作指南](../../docs/misc/unlock-android-screen.md#adb-安装失败后手动安装)复制本轮已验包的 APK 到 Download，等待用户手动安装。保留原构建回执，避免重跑构建覆盖当前批次。仅在对应模式已通过验包后，从仓库根执行以下命令。脚本核对本地和已安装 APK 的完整摘要，随后执行相同的呈现与生命周期检查。

```powershell
# 复用上一步选择的 $serial。重新连接后先重新选择设备。
$mode = 'Monolithic'
$root = 'Build/Android/Tests/OriginAssets'
$receipt = Get-Content -Raw "$root/Copy/Build/Android/Gradle/$mode/Verified/agdkDebug/LatestReceipt.json" | ConvertFrom-Json
$run = [guid]::NewGuid().ToString('N').Substring(0, 24)
.\Tests\Renderer\PresentationCheck\Observe.ps1 -Serial $serial -UseInstalledApk `
    -ProjectPackage $receipt.applicationId -StageRun $run -Apk $receipt.apk `
    -ApkHash $receipt.apkSha256 -LogPath "$root/$mode-$run.log"
```

如果设备拒绝 ADB 模拟触摸（`INJECT_EVENTS`），在上述命令末尾加 `-ManualTouch`。看到提示后在 90 秒内手动点一下游戏画面，等待脚本自动切换前后台、重开渲染设备并退出。仍需通过按下、抬起和触摸后呈现检查，记录时注明手动触摸。

记录 `verified` 输出后，再安装另一个模式的 APK，修改 `$mode` 并重新执行。两种模式各自保留日志和启动标记。

## 桌面 Project 契约

从仓库根运行 `cmake -Dcase=<名称> -P Tests/BuildSystem/ProjectContracts/Run.cmake`。
在关闭本地版本覆盖的正式 checkout 上执行，使用宿主的正式工具链与环境。
工作目录为 `<平台 BuildRoot>/Tests/BuildSystem.<名称>/`，有阶段或模式时追加相应后缀。
脚本重置各自的工作目录，单项构建预算使用 `PANGU_TEST_BUILD_JOBS`。

| 名称 | 参数及运行范围 | 覆盖 |
| --- | --- | --- |
| EngineEmbedding | 三桌面 | 仓库外父项目嵌入完整 Engine 时拒绝并指出正式入口 |
| Manifest | 三桌面 | 项目清单、身份、JSON 和错误输出，Ubuntu 含非法 UTF-8 文件名 |
| EngineRevision | 三桌面 | Git 修订、子模块、覆盖、外部模板和索引只读 |
| Layout | 三桌面 | CLI 路径规范化、`--fresh`、旧 cache、所有权与拒绝后的文件 |
| ConsumerConfigure | 三桌面 | 冷配置、Meta、ABI、原生导入、SDK 和默认生产根 |
| Plugins | 三桌面 | 插件选择、依赖、Catalog、Meta 能力和发布回滚 |
| Incremental | 三桌面 | 工具失效、禁用输入与 0/10/100 插件规模 |
| TestOwnership | `-DPANGU_OWNERSHIP_STAGE=All`（Windows/Ubuntu）；macOS 分别运行 Base、Project、Engine、Provider | 测试发现、准备和实际执行 |
| BuildOwnership | Windows，要求图形设备和桌面会话 | 构建、部署、重配、清理、失败与取消的所有权屏障 |

`ConsumerConfigure` 复用的 Modular Engine 图位于对应测试单元的 `EngineBuild/`。
`TestOwnership` 的 macOS Engine 准备预算为 1500 秒，其余阶段为 900 秒。
`BuildOwnership` 的最终绘制从生成的包实际运行。各平台的实测证据及旧注册去向见[迁移计划](../../docs/superpowers/plans/2026-12-05-project-integration-retirement.md)。

Engine Full 调度 `PluginIntegration.BuildToolConfigure`、`PluginIntegration.DiscoveryFileLinks` 和
`PluginIntegration.DiscoveryDirectoryLinks`。上述 Project 契约通过显式命令独立运行。

## ProjectIntegration 显式验收

从仓库根用 `cmake -P` 运行所需专项。

### 桌面

以下命令适用于 Windows、Linux 和 macOS。

```sh
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/GameEntryTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/BuildReuseTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectDeploymentTests.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/ProjectBehaviorTests.cmake
```

Windows 同时验收 Modular Game 构建复用和部署时，可用联合入口跑一次共用阶段。

```powershell
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/WindowsGameAcceptance.cmake
```

桌面专项使用内置 `FixtureGameA` 与外部 `FixtureGameB` 验证 Game 入口、Editor 激活、构建复用和可搬移部署，并用共享 `ProjectBehavior` 夹具验证插件协作与 ECS。图形用例需要可用的桌面会话。Linux 使用 Wayland，macOS 无 Metal 设备时走降级检查。[桌面验收说明](ProjectIntegration/Desktop/README.md)

### Android 打包

在已配置 Android SDK、NDK、JDK、Ninja、Python 和 LLVM 的 Windows 宿主运行。

```powershell
cmake -P Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake
```

专项验证 CLI 与 AGP 原生产物复用、Swappy 和 APK 内容。[Android 打包说明](ProjectIntegration/Android/README.md)

各入口在对应平台 BuildRoot 的 `Tests/ProjectIntegration/<专项名>/` 下准备自己的夹具和产物。旧 `ProjectIntegration.*` CTest 注册已于 2026-12-05 退役，这六个入口由脚本独立运行。[迁移验收记录](../../docs/superpowers/plans/2026-12-08-project-integration-explicit-entrypoints.md#执行与验收记录)

## 模块链接模式专项

修改链接模式选择或同目录模式切换时，在 Windows、Linux 或 macOS 运行 Matrix 和 Switch。先使用宿主的 `*-game-modular` 和 `*-game-monolithic` configure preset 分别准备 Game Release，并在两个根构建 `PanguEngineTargets`。以下是从 Windows 仓库根运行的命令。

```powershell
cmake --preset windows-game-modular
cmake --build --preset windows-game-modular --target PanguEngineTargets
cmake --preset windows-game-monolithic
cmake --build --preset windows-game-monolithic --target PanguEngineTargets
$game = (Resolve-Path Build/Windows/Game).Path
$roots = @("-DPANGU_MODULAR_ENGINE_BUILD_ROOT=$game/Modular/Release",
           "-DPANGU_MONOLITHIC_ENGINE_BUILD_ROOT=$game/Monolithic/Release")
cmake @roots -P Tests/BuildSystem/ModuleLinkModes/ModeMatrixTests.cmake
cmake @roots -P Tests/BuildSystem/ModuleLinkModes/ModeSwitchTests.cmake
```

Linux 和 macOS 分别使用 `linux` 和 `macos` 预设前缀。用同样的 `-D` 参数传入 `$HOME/PanguEngineBuild/Linux/Game` 或 `$HOME/PanguEngineBuild/macOS/Game` 下的 `Modular/Release` 和 `Monolithic/Release`。使用专用验收根时，给 configure preset 加 `-B <目录>`，再运行 `cmake --build <目录> --target PanguEngineTargets`。生产根和消费图须使用当前宿主的同一构建环境。

两套生产根须属于同一 Engine checkout，由当前会话独占。两个专项共用生产根时串行运行。正式验收使用干净 checkout 和默认 Git 版本锁，开发时可显式传入 `-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=ON`。现有 Project 启动器负责刷新生产图和增量更新。消费图、部署夹具、`commands.log` 和 `command-times.tsv` 分别写入 `<平台 BuildRoot>/Tests/ModuleLinkModeMatrix/` 和 `ModuleLinkModeSwitch/`。

Ubuntu 和 macOS 通过 SMB 使用启用了 `core.autocrlf=true` 的 Windows checkout 时，在运行专项的进程中采用相同的换行规则。如果子模块仅因换行差异被报告为修改，可用以下命令运行严格版本锁验收。macOS 将示例中的 `Linux` 改为 `macOS`，专用验收根则传入实际路径。

```sh
game="$HOME/PanguEngineBuild/Linux/Game"
(
    export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=true
    cmake "-DPANGU_MODULAR_ENGINE_BUILD_ROOT=$game/Modular/Release" \
        "-DPANGU_MONOLITHIC_ENGINE_BUILD_ROOT=$game/Monolithic/Release" \
        -P Tests/BuildSystem/ModuleLinkModes/ModeMatrixTests.cmake &&
    cmake "-DPANGU_MODULAR_ENGINE_BUILD_ROOT=$game/Modular/Release" \
        "-DPANGU_MONOLITHIC_ENGINE_BUILD_ROOT=$game/Monolithic/Release" \
        -P Tests/BuildSystem/ModuleLinkModes/ModeSwitchTests.cmake
)
```

## 移动端最终链接专项

Android 和 iOS 从共享源码根用 `cmake -P` 运行 `MobileLink/CrossCompileTests.cmake`。先按目标平台 preset 配置对应的 `Game/<模式>/Release` 生产根，并构建宿主 `PanguMetaToolHost` 及目标平台编译探针。验收覆盖真实 Runtime 与业务 Module 的最终链接、架构、Query 和动态依赖。

以下命令在 Windows 宿主验收 Android Monolithic。

```powershell
$source = (Get-Location).Path.Replace('\', '/')
$mode = 'Monolithic'
$producer = "$source/Build/Android/Game/$mode/Release"
cmake --preset android-arm64 -B "$producer" "-DPANGU_LINK_MODE=$mode" `
    -DBUILD_TESTING=ON -DPANGU_BUILD_ENGINE_TESTS=ON
cmake --build "$producer" --target PanguMetaToolHost
cmake --build "$producer"
cmake "-DPANGU_ENGINE_SOURCE_DIR=$source" `
    "-DPANGU_TEST_ROOT=$source/Build/Android/Tests/ModuleLinkModes/$mode" `
    -DPANGU_TARGET_PRESET=android-arm64 "-DPANGU_LINK_MODE=$mode" "-DPANGU_ENGINE_BUILD_ROOT=$producer" `
    -P Tests/BuildSystem/MobileLink/CrossCompileTests.cmake
```

以下命令在 macOS 共享源码根验收 iOS Monolithic。

```sh
source_root=$(pwd -P)
mode=Monolithic
platform_root="$HOME/PanguEngineBuild/iOS"
producer="$platform_root/Game/$mode/Release"
cmake --preset ios-arm64 -B "$producer" "-DPANGU_LINK_MODE=$mode" \
    -DBUILD_TESTING=ON -DPANGU_BUILD_ENGINE_TESTS=ON
cmake --build "$producer" --target PanguMetaToolHost
cmake --build "$producer"
cmake "-DPANGU_ENGINE_SOURCE_DIR=$source_root" \
    "-DPANGU_TEST_ROOT=$platform_root/Tests/ModuleLinkModes/$mode" \
    -DPANGU_TARGET_PRESET=ios-arm64 "-DPANGU_LINK_MODE=$mode" "-DPANGU_ENGINE_BUILD_ROOT=$producer" \
    -P Tests/BuildSystem/MobileLink/CrossCompileTests.cmake
```

验收 Modular 时设置 `mode` 为 `Modular`。各模式的夹具和日志放在对应的测试工作目录。

## 运行库部署专项

修改运行库部署、搬移或清理时，在 Linux 或 macOS 从仓库根运行以下命令。

```sh
cmake -P Tests/BuildSystem/RuntimeDeployment/RuntimeDeploymentTests.cmake
```

夹具、`commands.log` 和 `command-times.tsv` 位于 `<平台 BuildRoot>/Tests/RuntimeDeployment/`。三个专项的嵌套构建预算均可通过 `-DPANGU_TEST_BUILD_JOBS=<数值>` 指定。

## 路径迁移

以下表格记录 2026-11-14 从 `Tests/CMake/` 迁往 `Tests/BuildSystem/` 时使用的名称。现行入口见上文。

| 原子目录 | 当时的目标子目录 |
| --- | --- |
| `SourcePlugins/` | `PluginIntegration/` |
| `SourcePluginProject/` | `ProjectIntegration/` |
| `Testing/` | `TestInfrastructure/` |

历史设计和验收保留当时的路径及 CTest 名称。下表记录后续命名变化。迁移后的现行入口见上文。

## 文件与 CTest 名称迁移

| 目录 | 原文件名 | 当时的目标文件名 |
| --- | --- | --- |
| PluginIntegration | `BuildToolInvalidationTests.cmake` | `PluginDiscoveryInvalidationTests.cmake` |
| ProjectIntegration | `RunIntegration.cmake` | `ProjectIntegrationTests.cmake` |
| TestInfrastructure | `BuildToolsTests.cmake` | `BuildToolsTestIntegrationTests.cmake` |
| TestInfrastructure | `TestingTestHelpers.cmake` | `TestInfrastructureHelpers.cmake` |
| ProjectIntegration | `StaticCatalogIntegrationTests.cmake` | `HostModuleConsumptionTests.cmake` |
| TestInfrastructure | `ScriptClassificationTests.cmake` | `TestClassificationTests.cmake` |

| 原 CTest 名称 | 当时的目标 CTest 名称 |
| --- | --- |
| `SourcePluginBuildTool` | `PluginIntegration.BuildToolConfigure` |
| `SourcePluginBuildToolInvalidation` | `ProjectIntegration.IncrementalBuild`（普通文件失效与恢复） |
| `SourcePluginBuildToolFileLinks` | `PluginIntegration.DiscoveryFileLinks` |
| `SourcePluginBuildToolDirectoryLinks` | `PluginIntegration.DiscoveryDirectoryLinks` |
| `SourcePluginBuildToolSourceChange` | `ProjectIntegration.IncrementalBuild`（工具源码失效；Windows 编译失败与恢复） |
| `SourcePluginEngineRevision` | `ProjectIntegration.EngineRevision` |
| `SourcePluginProject` | `ProjectIntegration.Base` |
| `SourcePluginEmbeddedEngine` | `ProjectIntegration.EmbeddedEngine` |
| `SourcePluginEnable` | `ProjectIntegration.PluginEnable` |
| `SourcePluginStaticCatalog` | `ProjectIntegration.HostModuleConsumption` |
| `SourcePluginSharedDeploy` | `ProjectIntegration.SharedDeploy` |
| `SourcePluginIncremental` | `ProjectIntegration.IncrementalBuild` |
| `SourcePluginTestOwnership` | `ProjectIntegration.PluginTestOwnership` |
| `SourcePluginTestOwnershipProject` | `ProjectIntegration.PluginTestOwnership.Project` |
| `SourcePluginTestOwnershipEngine` | `ProjectIntegration.PluginTestOwnership.Engine` |
| `SourcePluginTestOwnershipProvider` | `ProjectIntegration.PluginTestOwnership.Provider` |
| `SourcePluginCollaboration` | `ProjectIntegration.PluginCollaboration` |
| `TestingRegistration` | `TestInfrastructure.Registration` |
| `TestingDependencyIsolation` | `TestInfrastructure.DependencyIsolation` |
| `TestingBenchmarkIsolation` | `TestInfrastructure.BenchmarkIsolation` |
| `TestingBuildToolsTests` | `TestInfrastructure.BuildToolsTestIntegration` |
| `TestingBuildToolsFailurePropagation` | `TestInfrastructure.BuildToolsFailurePropagation` |
| `TestingScriptClassification` | `TestInfrastructure.TestClassification` |
| `TestingWorkflowCompleteness` | `TestInfrastructure.WorkflowCompleteness` |
| `ProjectIntegration.StaticCatalog`（第一轮命名） | `ProjectIntegration.HostModuleConsumption` |
| `TestInfrastructure.ScriptClassification`（第一轮命名） | `TestInfrastructure.TestClassification` |

按前缀筛选可使用 `ctest --preset windows-full -R '^(PluginIntegration|TestInfrastructure)[.]'`；
精确筛选时用 `[.]` 表达名称中的点，例如 `-R '^TestInfrastructure[.]TestClassification$'`。
先按下文准备对应测试构建。名称派生的工作目录位于同一宿主平台构建根的 `Tests/<用例名>`。

## 执行与产物

`Fixtures/FixtureEnginePlugins/Physics` 与 `Fixtures/ProjectBehavior/Plugins` 下各插件拥有各自的 `Public/`
接口、身份和 Query 声明。插件实现及自身测试不读取 `ProjectBehavior/Source`。`FixtureEnginePhysicsHeaders`、
`MyGameGameplayHeaders`、`MyGameEditorExtrasHeaders`、`MyGameSharedProbeHeaders` 只传递公开头文件及 Runtime 使用要求，
Modular 宿主读取身份和 Service 类型不会因此直接链接业务库。Query 导出声明由实际 Module 目标提供。
`Pangu::` 别名仅由 `Source/Runtime/` 定义；测试和 Project 自身使用普通目标名。模拟 Engine 的 Physics
Module 使用 `FixtureEnginePhysics`，MyGame 的 Module 使用 `MyGameGameplay`、`MyGameEditorExtras`、
`MyGameSharedProbe`，对应头文件辅助目标按同一来源命名。
`ProjectBehavior/Source` 保存宿主、运行断言、候选装配和清单所声明的游戏模块。

Physics 夹具的 Plugin ID 为 `fixture.physics`，与实际库目标 `FixtureEnginePhysics` 分别表示插件身份和构建身份。
Engine/Project 来源由发现根决定，测试归属仍为 `owner.engine`；启用列表、访问记录和插件标签使用同一 ID。
Physics 自身测试目标为 `FixtureEnginePhysicsPluginTests`，对应 CTest 名称前缀与构建、发现及归属筛选一致。

`TestOwnership` 在自己的夹具副本中安装独立注册探针，分别核对消费图的项目测试及生产图的 Engine 插件测试。Provider 场景使用
`PluginIntegration/Fixtures/PhysicsConsumer` 独立消费 Physics，检查从冷图单独构建并运行该工具时的产物边界。
项目行为验收位于 [项目集成桌面专项](ProjectIntegration/Desktop/README.md)。

`EngineEmbedding` 从仓库外的父工程验证完整源码嵌入的拒绝诊断。正式清单消费入口为
`cmake/ProjectConsumer` 和 `Templates/PanguProject`，单模块隔离测试继续接入所需模块源码。

`ModularGameNativeModuleLibrary` 在独立的 Game Modular 图中构建并运行原生模块库测试，Shared 目标定义位于
`Tests/Module/Fixtures/Shared/`。[运行 Module 专项](../Module/README.md#game-模块与宿主专项)

通过 [Tests/CMakeLists.txt](../CMakeLists.txt) 注册到 Engine 的用例随根 CTest 执行。先用相应宿主的 build preset 准备所选集合。[Tests 维护规范](../README.md)

桌面根 CTest 图位于 `<平台构建根>/Tests/Engine`，用例工作目录及生成夹具位于 `<平台构建根>/Tests/<用例名>`。
Project / Full 的 Git 锁校验保持原策略；正式验收记录固定源码版本、override 状态和实际执行范围。

Project、ModuleLinkModes、DiagnosticsConfig.ConsumerMatrix 和 TestInfrastructure 的共享命令辅助函数还会在本轮夹具根写入 `command-times.tsv`，按 `configure`、`build`、`discovery`、`test`、`run` 记录命令壁钟耗时（微秒）、退出结果及原命令，不改变捕获输出与失败判断。配置耗时可能包含宿主工具准备，构建耗时可能包含嵌套工具构建，不能将这些阶段当作纯 CMake 或纯编译 CPU 时间。比较时保持相同源码、平台、配置及夹具准备条件。

已有嵌套夹具的 CMake Cache 若记录原源码目录，迁移后需重新生成该夹具缓存；只处理受影响的
隔离测试构建目录，不复用旧源码路径的 Cache，也不清空整个宿主 BuildRoot。
