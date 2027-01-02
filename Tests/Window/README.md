# 窗口与输入验收

## Windows

使用 Windows Clang、Ninja、Windows PowerShell、交互桌面与 D3D12。独立项目锁定当前干净的 Git 提交，不能在该测试期间改动源码。编辑器另需 en-US OCR。先配置 `windows-tests` 并构建 `PanguTestsFull`，再从仓库根执行：

```powershell
cmake -P Tests/SceneGraph/InteractiveEditor.cmake
ctest --preset windows-full -j 1 -R '^(Window[.]GameAcceptance|SceneGraph[.]InteractiveEditorProcessOwnership|Renderer[.]ScenePresentation)$' --no-tests=error --output-on-failure
```

- `Window.Settings` 检查项目配置，`Window.IndependentProject` 检查两种部署、链接边界与失败行为。宿主单测以伪驱动覆盖失效会话、迟到回执与模式切换失败。
- `Window.GameAcceptance` 独立构建两种 WindowProject 包。两个 Engine 生产构建分别位于工作目录内的 `EngineModular` 与 `EngineMonolithic`。仅验收工作目录创建 `observe-window` 和各步标记。观察器实测标题、逻辑尺寸对应的物理客户区、系统调整、无边框显示器范围、原位置恢复、最小化与关闭，同时取左上、中心、右下三处像素核对红、绿、蓝三阶段呈现。全屏及返回确认前均须拒绝调整尺寸。前台必须实际取得捕获与裁剪，后台必须明确返回失焦拒绝且未取得指针。后台通过不代表已验证前台成功路径。
- `SceneGraph.InteractiveEditor` 使用 OriginGame 场景核对运动和作者文档，`Renderer.ScenePresentation` 独立检查 D3D12 目标、纹理和重新打开。只有启动进程、Job 与目标 HWND 归属明确时才操作，禁止全局发送输入。系统不允许前台授权时，编辑器可向自己的窗口投递激活消息。

证据位于 `Build/Windows/Tests/Window.GameAcceptance/Observe` 与 `Build/Windows/Tests/SceneGraph.InteractiveEditor/Observe`。下一轮会重建工作目录。手工项目须单独记录有效 DPI、硬件型号、驱动与原始值，见[手工矩阵](../../docs/superpowers/plans/2026-12-19-windows-window-input-d3d12.md)。禁止保存用户剪贴板或桌面截图。

## Ubuntu Wayland

`Window.GameAcceptance` 用嵌套 Sway 做自动化回归。真机最终验收时，在 GNOME 登录桌面直接启动两种 Game 包，分别核对焦点、捕获、系统最小化与恢复。环境与证据要求见 [Ubuntu Wayland 验收方法](../README.md#ubuntu-wayland-验收方法)。

在 Ubuntu 真机从共享源码配置 Editor Modular 测试图。按[桌面操作指南](../../docs/misc/unlock-ubuntu-screen.md)检查原会话，锁屏时先唤醒并解锁。运行原生窗口用例时设置该会话的 `XDG_RUNTIME_DIR` 和 `WAYLAND_DISPLAY`。解锁失败或确认没有可用的本地桌面会话时，再按[验收方法](../README.md#ubuntu-wayland-验收方法)切换至独立 Mutter 虚拟显示，用 `dbus-run-session` 为测试进程创建私有总线。

`Window.GameAcceptance` 在所选输出上创建私有 Sway，要求可呈现的 Vulkan 设备。虚拟键盘和截图只用于观察器启动且确认归属的窗口。

```sh
cmake --preset linux-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON
cmake --build --preset linux-full
dbus-run-session -- ctest --preset linux-full -j 1 --no-tests=error --output-on-failure \
    -R '^(PanguWindow(Native)?Tests[.]|PanguDesktopHostTests[.]|Window[.](Settings|HeadlessProject|IndependentProject|GameAcceptance)$)'
```

原生 Window 用例检查窗口打开、关闭、断开和控制请求。合成用例覆盖焦点、模式回执、输入、缩放及设备状态。

`Window.HeadlessProject` 独立检查 Game 和 Editor 的无窗口消费者、头文件与链接边界、动态加载、Cook、Input、ECS 和 Editor 专用 Overlay Shader。它不需要图形会话，可单独运行 `ctest --preset linux-full --parallel 1 --no-tests=error --output-on-failure -R '^Window[.]HeadlessProject$'`。`Window.IndependentProject` 检查双模式包、版本锁、搬移、增量 Cook、窗口启动及损坏输入拒收。两项均为 Full 专项，各用独立工作目录和 2400 秒时限，串行运行。

`Window.GameAcceptance` 检查两种链接模式下的配置覆盖、窗口切换、场景呈现和退出。实窗失败时保留各包的日志。2026-12-22 的真机定向补验通过原生 GNOME 的窗口用例和嵌套 Sway 中的双模式实窗验收。GNOME 遮挡探针记录了挂起与恢复。[第三阶段定向补验](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机定向补验)

续验在原生 GNOME xdg-shell v6 上对 `c0b8e39` 的正式 Modular Game 夹具发起系统最小化请求，观测到同一窗口隐藏和激活恢复。两次试验的隐藏期采样计数均未推进，一轮在恢复后处理挂起和恢复通知，另一轮全程未见通知。[真机补验续记](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机补验续记)

[原生 GNOME 专项](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#原生-gnome-桌面与生命周期专项)中，双模式 Game 通过窗口、全屏、指针及恢复后新帧检查。修复前，最小化时主线程在 NVIDIA Vulkan 呈现调用内等待，已读入的挂起事件延至恢复后才分派。复验应对照 Wayland 收包、主线程调用栈与应用事件，不能只检查静止画面或计数。

[修复复验](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#wayland-呈现阻塞修复复验)覆盖两种 Game 包。原生 GNOME 下分别验证可见失焦、短暂最小化和持续最小化。短时隐藏未收到 `suspended` 时核对恢复首步的实际时间差。持续隐藏时在恢复前确认 `window-suspended`，再对照模拟与呈现计数、`window-restored` 和恢复后的新材质。`WaylandGameHost.FrameWaitPumpsUntilReadyOrClosed` 检查等待期间的关闭与唤醒，`WaylandMetrics.LastOutputLeaveDoesNotSynthesizeSuspension` 检查多输出边界。

## macOS AppKit

使用 `macos-tests` 的 Editor Modular 图构建原生窗口及观察器。以下选择分别核对尺寸与关闭状态、键鼠与文本路由、标准手柄、图形启动及独立包。窗口相关用例的真实 AppKit 验证需要已登录的桌面。

```sh
cmake --preset macos-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular
cmake --build --preset macos-full
ctest --preset macos-full -j 1 --no-tests=error --output-on-failure -R 'Mac(Metrics|Control|Native|Host|Input|Text|Gamepad)[.]|^Window[.](GameAcceptance|IndependentProject)$'
```

`Window.GameAcceptance` 准备 Modular 与 Monolithic 项目包，并记录 PID、窗口号、焦点、真实尺寸、普通失焦和最小化恢复。在具备图形登录、Metal 工具与设备、辅助功能以及屏幕录制权限的会话中执行。缺前置条件时 CTest 会报告跳过。观察器限定本轮窗口，程序驱动与合成输入应分别记载。用实体键鼠和手柄取得的证据单独登记。[第四阶段验收记录](../../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录)

## Android 真机触摸与 Vulkan 恢复

从 Windows 使用 SDK 37、NDK `30.0.16248370`、`arm64-v8a` 和 `agdkDebug`。先按[真机指南](../../docs/misc/unlock-android-screen.md)确认设备已解锁，再逐模式运行普通包和观察包。每次安装后立即核对包成员并启动采集，独立输出目录保留当轮 APK、SHA-256、设备信息、截图与日志。

```powershell
python -B -m unittest discover -s Tests/Window/Android -p test_door_trace.py
adb devices -l
$env:ANDROID_SERIAL = '<唯一授权设备序列号>'
$project = (Resolve-Path Projects/OriginGame).Path
foreach ($mode in 'Monolithic', 'Modular') {
    foreach ($observe in $false, $true) {
        $out = "Build/Android/Tests/Window/$mode/Observe-$observe"
        $probe = $observe.ToString().ToLowerInvariant()
        .\Templates\Android\gradlew.bat -p Templates/Android :app:installAgdkDebug "-PpanguProject=$project" "-PpanguLinkMode=$mode" "-PpanguPresentationProbe=$probe"
        if ($LASTEXITCODE) { throw "APK installation failed $mode" }
        .\Tests\Window\Android\CheckPackage.ps1 -Mode $mode
        if ($LASTEXITCODE) { throw "APK member verification failed $mode" }
        .\Tests\Window\Android\ObserveDoor.ps1 -Mode $mode -Serial $env:ANDROID_SERIAL -Output $out -Observe:$observe
        if ($observe) {
            python Tests/Window/Android/CheckDoorTrace.py --log "$out/device.log" --out "$out/door.tsv"
            if ($LASTEXITCODE) { throw "Door trace verification failed $mode" }
        }
    }
}
```

脚本启动 `/Game/Scenes/origin.scene`，由操作者实体按住、拖动、增加手指、执行系统手势与切换前后台。普通包用前台实屏截图。观察包还核对 PixelCopy 来源和 SurfaceFlinger 两代窗口的时间戳。测试 Activity 仅在同一 Activity 和同代窗口内有界重取当前 Surface。原生 `ACTION_CANCEL`、步序和上下文只从观察包证据判断。`-Automatic` 可单独验证 ADB 前后台与两代画面，实体触摸覆盖须由交互轮次补齐。使用 `-AdbLifecycle` 时，操作者确认实体步骤完成后才由 ADB 切换前后台，确认恢复后才结束采集。

将校验成功的每模式 TSV 交给 Ubuntu 的 `DoorParity.TouchMatchesKeyboard`，通过 `PANGU_DOOR_REPLAY` 指向 SMB 共享上的当轮路径。CTest 应实际打印文件与步数。严格覆盖未通过时，`--partial` 可将同轮已经逐步校验的样本导出到文件名以 `partial-door.tsv` 结尾的独立回放产物。记录严格失败原因与部分回放结果。图形回归沿用 [Android Vulkan 真机验收](../Renderer/PresentationCheck/AndroidStudio/README.md)。各项结果与待验范围见[第五阶段验收记录](../../docs/superpowers/plans/2026-12-24-android-window-input.md#第五阶段验收记录)。

## iOS UIKit 与设备目标链接

Windows 宿主按 `MobileInput[.]`、`IOSWindow[.]|AndroidTouch[.]`、`MobileSession[.]`、`MobileSurface[.]`、`Touch|Lifecycle` 筛选 CTest。这些用例覆盖包内映射读取、逻辑点与像素度量、触点流、输入取消、模拟推进和表面恢复。

在 Mac 上从共享源码按 `ios-arm64` 构建 Release Monolithic `PanguGame` 和项目消费图的 `OriginGameForGame`。用 CMake 4.0 或以上版本显式检查 App，预期输出 `iOS OriginGame native link verified`。

```bash
app="$HOME/PanguEngineBuild/iOS/Tests/Stage6/OriginGameMonolithic/Bin/OriginGame.app"
cmake -DappRoot="$app" -P Tests/Window/CheckIOSBundle.cmake
```

脚本检查设备 Mach-O、UIKit 入口、渲染框架、实例方法定义与 App 内的场景和输入成员。设备安装、签名、触摸投递、Metal 着色器字节码和实际呈现均待真机验收。[第六阶段构建命令与结果](../../docs/superpowers/plans/2026-12-24-ios-window-input.md#第六阶段验收记录)

显式设置 `PANGU_ASSET_STAGE_REQUEST` 的 iOS Game 每次构建都生产独立资源批次。通过终验后，项目把完整 App 原子交付到消费图的 `Bin/`，并在 `Generated/AssetStage/LatestReceipt.json` 记录 App、成功回执、批次、请求与宿主工具路径。

如果辅助回执写入失败，可在清除该目录的写入障碍后运行 `"$tool" recover-ios-receipt "$app"`。宿主工具依据交付路径上实际 App 的目录身份重建辅助回执。

在 Mac 上可将回执记录的 `appRoot`、`receipt`、`batch`、`request` 和 `tool` 分别传给以下入口。脚本核对 UIKit 入口、原生动态库以及同批清单中的全部包资源。

```bash
cmake -DappRoot="$app" -DstageReceipt="$receipt" -DexpectedBatch="$batch" \
    -DstageRequest="$request" -Dtool="$tool" -P Tests/Window/CheckIOSBundle.cmake
cmake -P Tests/BuildSystem/ProjectIntegration/iOS/AssetStageTests.cmake
```
