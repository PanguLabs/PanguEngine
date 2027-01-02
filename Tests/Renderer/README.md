# Renderer 平台呈现验收

Windows 场景取色与[窗口专项](../Window/README.md)串行执行。两者共用 Win32 Job、进程归属校验及客户区取色工具，窗口专项另对比真实 HWND 尺寸、模式和恢复后的动作。

## OriginGame 资产副本

从仓库根执行以下两个独立脚本，或在桌面 Full 中分别选择 `OriginAssets.RelocatedGame` 与 `OriginAssets.RefreshAndReopen`。图形项需要配置 `PANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`。两项都使用 Python 3、正式宿主工具、独立 Engine 版本锁和各自的测试构建目录。

```sh
cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake
cmake -DverifyGraphics=ON -P Tests/BuildSystem/ProjectIntegration/Desktop/OriginAssetTests.cmake
```

普通项将 OriginGame 连同正式策略复制到用例目录。独立 Bundle 验证成功后为 Modular 和 Monolithic 分别构建 Development 与 Deploy。每次从回执根搬移完整包，断开作者树、工具、数据库与 DDC 的原路径，在单独的工作目录启动。错误 Bundle 入口必须在启动前被拒绝。空选择、未知名称及 `/Game/Scenes/origin.scene` 分别核对 Game 接收的值，后者按原 [门轨迹](../SceneGraph/OriginGameDoor.cmake)逐步验证 E 和 FaceSouth 的 12 个固定步。输入直接提交到游戏进程的 InputSystem，未覆盖实体设备。

图形项另验 `retained-scene` 手写路径和 right-panel 网格。主场景的两个 World 使用同一宿主及同一 RenderSession 上的不同 RenderScene。按初始、开门、tile 改色、第二场景拒绝、设备重开、同字节重包和回退顺序验证。重包将 brick 与伴随文件一同移动，禁用 DDC 后重新转换 wall。每次切换都要求同一窗口先出现白帧、再呈现期望的内部色块和边界。观察器校验本轮 PID、窗口、呈现进度、资源槽、上传次数、设备代次、Fence 与关停次序。

Windows 使用本轮 HWND 的 PrintWindow 和客户区坐标，检查遮挡与窗口归属。Ubuntu 使用私有嵌套 Sway，依赖见下文。macOS 需要 Metal、Shader 工具和屏幕录制授权，使用 ScreenCaptureKit 单窗捕获。设备不可用或缺乏授权时不能记作图形通过。每个用例的 `Run/Observe/<模式>/<配置>/` 保留游戏日志和像素采样，重跑会刷新该用例的运行目录。

## 网格转换

`PanguForgeCookTests.BuiltinCook.MixedPrimitives` 将点、线和三角形写入隔离的 glTF 副本，使用独立索引缓冲和交错的位置、UV 数据。测试核对 Forge 输出的 GeometryTF，确认仅保留两次三角形绘制，并逐项检查绘制参数、重定位索引、顶点位置和 half2 UV。`PanguForgeCookTests.BuiltinCook.Invalidation` 验证增量结果与干净构建一致。`OriginAssets.RelocatedGame` 核对最终分发包内的 Catalog 和产品摘要。

## 桌面常驻场景与组合 Shader

`Renderer.ScenePresentation` 按当前链接模式构建并部署 `Projects/OriginGame`。Modular 启动包内的 `PanguGame`，Monolithic 启动 `OriginGame`。同一包依次验证默认入口和五个显式场景。Win32 从所属进程的窗口采集客户区像素，Wayland 从嵌套 Sway 中按进程和当前焦点定位窗口后采集合成输出。两次运行 `--scene retained-scene`，通过工作目录中的 `reverse-order` 标记以相反顺序创建前后两个 World 实例，分别验证独占区、重叠区、UV 色块和背景。观察器检查错画和空场景，并拒绝真实采自第二个受控窗口的相同颜色与该窗口退休后的无图结果。

Wayland 三角形用例读取渲染器的交换链日志。初始窗口和调整尺寸各建链一次。只有后端因 `VK_SUBOPTIMAL_KHR` 请求重挂时，观察器才接受紧接着的一次同尺寸重建。常驻场景的主动 Reopen 需保持原窗口、恢复相同的三项网格登记并通过相机切换像素检查。编辑器连续重建与验证层跟踪见 [Wayland Vulkan 恢复专项](../SceneGraph/README.md#wayland-vulkan-设备与表面恢复)。

夹具调整尺寸时复测画面以及几何登记次数，显式重开后验证每项登记只恢复一次，再复测原始和平移视图。观察器移动同一前景实例并更换材质，在原相机和平移相机下检查前景、重叠与静止后景。再删除前景，在两个相机位置核对原覆盖区的背景或后景。后续画面还覆盖直接光栅小三角形、64 三角分派块末尾之外的遮挡、独立场景、旧三角形与矩阵索引网格绘制。每个进程至少发出 120 次呈现请求并正常关闭。

观察器在初始场景和窗口中采样。场景、绘制数据版本、相机、背景或尺寸在收集期间变化时，Renderer 丢弃该批次的预热和样本。预热 16 帧后，Renderer 通过 Forge 的图形队列时间戳读取 60 个有效样本并记录均值，并检查每帧的可见性起止点位于整帧时间戳内。`visibility_ms` 从可见性清理和过滤前到深度转换结束，包含分箱和光栅化。`frame_ms` 从交换链图像转为绘制目标之前到转回 Present 状态之后，包含清理、着色及帧内绘制相关的所有图形队列命令和屏障。计时查询的重置和解析、加载器传输队列、图形队列上的取图等待以及 Present 在区间之外。日志同时保留尺寸、单采样设置、适配器、驱动与频率。

Windows 下分别配置 `Modular` 和 `Monolithic` 并运行下列命令。两个专项在测试内构建并部署其 Project。

```powershell
cmake --preset windows-tests -DPANGU_TARGET_KIND=Game -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON -DPANGU_LINK_MODE=Modular
ctest --preset windows-full -R '^Renderer[.](ScenePresentation|ProjectShaders)$' --no-tests=error --output-on-failure
```

Ubuntu 真机从挂载的源码目录重复两种链接模式。Wayland 会话和依赖见下文。

```sh
cmake --preset linux-tests -DPANGU_TARGET_KIND=Game -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON -DPANGU_LINK_MODE=Modular
ctest --preset linux-full -R '^Renderer[.](ScenePresentation|ProjectShaders)$' --no-tests=error --output-on-failure
```

## 单行基本色纹理

Windows 宿主测试 `PanguRendererHostTests.Host.SingleRowBaseColorIsTwoDimensionalAndFileErrorsAreDistinct` 在 D3D12 设备上打开 8×1 纹理，并区分原始 PNG 和缺失成员的加载错误。测试输入 `Fixtures/SceneTexture/Textures/row.tex` 由固定 ForgeAssetPipelineCmd 用同目录的 row.png、`-pt --out-dds --force` 生成。文件加载器在成功返回之前查询实际 D3D12 资源维度。

## Android 真机验收

Android 的 `PanguAndroidJniThreadCheck` 目标生成可执行文件 `PanguJniThreadCheck`。它使用 NDK 的 JNI 调用表验证线程已附加、需要附加及两种失败路径。在 Android ARM64 设备上运行该检查可核对原始 JNI 状态码和线程分离责任。

Android 通过 `pangu_add_application(KIND GRAPHICS)` 构建 `PanguAndroidPresentationCheck`，经 `Pangu::Renderer` 使用 Forge 的 Vulkan 取图和呈现。
`agdkDebug` 使用 `FirstFrame` 打包 ARM64 清屏 APK，支持 Monolithic 和 Modular，链接 Swappy 2.1.3 并编译对应 Java 源码。清屏、三角形、索引四边形、逐帧变换和常驻场景的画面验收由同一 OriginGame APK 承担。[Android 真机验收](PresentationCheck/AndroidStudio/README.md)

安装对应链接模式的 APK 后，生命周期脚本在前台呈现后把 Activity 切到后台并恢复，核对窗口撤销、同一 Activity 的窗口重建、继续呈现和宿主主动关闭。[生命周期观察脚本](PresentationCheck/Observe.ps1)

常驻场景使用同模式下已安装的 OriginGame APK，和其余四个场景一起运行。构建、安装及五场景观测命令见 [OriginGame 五场景](PresentationCheck/AndroidStudio/README.md#origingame-五场景)。

脚本从 APK 解析验收 Activity。测试 Activity 通过公开的 PixelCopy 从自己当前的 Surface 拷贝 PNG，可按非全屏窗口的实际大小取色。脚本验证请求、PID、Surface 代次和 PNG 尺寸，并另用 SurfaceFlinger 核对两代实际呈现。第一代保留 GPU 计时，第二代检查原进程和几何登记，最后等待 Activity 与宿主结束。测试包须可调试，普通项目包仍可从原 NativeActivity 运行。

呈现采样脚本默认采集三轮 SurfaceFlinger 实际呈现时间，并检查 Swappy Java 类加载与正常退出。[呈现采样脚本](PresentationCheck/ObserveSwappy.ps1)

## Apple 常驻场景原生链接

macOS 的 `macos-tests` 注册 `Renderer.RetainedSceneLink`，它构建独立图形回调并检查常驻场景的 Application 和 Renderer 符号。iOS 通过 `cmake --preset ios-arm64 -DBUILD_TESTING=ON -DPANGU_BUILD_ENGINE_TESTS=ON -DPANGU_BUILD_FORGE_LINK_CHECK=ON` 注册 `PanguForgeLinkCheck`，使冷会话的常驻场景呈现入口进入最终链接。验收记录分别标明原生链接、Metal Shader 编译和设备画面。

## Linux Wayland 桌面验收

下列嵌套 Sway 取色用例属于自动化回归。真机最终验收时，直接在 GNOME 登录桌面启动部署包，核对实际显示器上的画面、调整尺寸后的新帧和正常退出。见 [Ubuntu Wayland 验收方法](../README.md#ubuntu-wayland-验收方法)。

Linux 首帧使用原生 Wayland 桌面。Ubuntu 构建依赖包括 `libwayland-dev`、`libdecor-0-dev`（0.2.2+）及 Forge 头所需的 `libx11-dev`。GNOME 上使用 `libdecor-0-plugin-1-gtk` 提供标题栏、拖动边框和窗口按钮。GPU 必须能够向目标窗口呈现。选卡时查询实际 Vulkan Surface 的队列族支持，再按 Forge 规则排序。在支持 xdg-shell v6 的 libdecor 和合成器上，收到 `suspended` 后暂停提交，恢复时采用最近协商的内容尺寸。

在 `moozen-ubuntu` 的共享源码根运行以下命令。桌面验收使用 Python 3、Sway（含 `swaymsg`）和 `grim`。通过 SSH 执行时，先按[桌面操作指南](../../docs/misc/unlock-ubuntu-screen.md)检查原会话，锁屏时先唤醒并解锁。确认原会话可用后，使用其实际的 `XDG_RUNTIME_DIR` 和 `WAYLAND_DISPLAY`。

```sh
cmake --preset linux-tests
ctest --preset linux-full --no-tests=error -R '^Renderer[.]DesktopFrame$' --output-on-failure
```

`Renderer.DesktopFrame` 构建、搬移并运行独立 Project。[Wayland 观察器](Acceptance/ObserveWayland.py) 清除 X11 显示入口，在隔离的嵌套桌面按 PID 定位窗口。它先采样 720×480 窗口的中心像素 `#3F99C8`，调整到 560×360 后触发换色，确认 `#FF0000` 与至少 120 次呈现请求，再由合成器关闭窗口并检查进程成功退出。该轮的像素与退出摘要保存在测试运行目录的 `deployment.log`，逐帧计数在 `Deploy/first-frame.stdout`。[Renderer 接入规格](../../docs/superpowers/specs/2026-11-20-renderer-forge-igraphics-design.md)

配置 `linux-tests` 时传入 `-DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON` 注册 `Renderer.DesktopTriangle`。它复用搬移部署和合成器关窗，在同一 Sway 窗口的四个采样点验证初始三角形、同交换链代次换位和 resize 后的绘制。`deployment.log` 记录三阶段尺寸、view ID、RGB 和呈现请求汇总，`Deploy/first-triangle.stdout` 保留原始交换链与逐帧记录。[首个三角形验收](../../docs/superpowers/plans/2026-11-25-renderer-first-triangle.md#首轮平台验收)

2026-11-23 在 `moozen-ubuntu` 验证了 `f2d551d` 加本轮未提交修复的 Release / Modular 工作区。独立 Project 使用本地源码锁覆盖。上述预览 CTest 在嵌套 Sway 中采到两种指定颜色和尺寸，并由合成器关闭成功。原生 Ubuntu v6 桌面运行了 120 次呈现请求，零跳帧。另用隔离的 Mutter 46 虚拟显示器最小化窗口，稳定后一秒内计数保持 98，恢复后增长至 160，随后收到关闭事件并正常退出。预览关闭的独立 Project 在无显示服务时通过 Open 拒绝检查。恢复预览和本地覆盖为 OFF 后，16 项 Renderer 单测及 Vulkan 导出符号检查通过，其中无可用呈现队列与查询失败由单测覆盖。

同日在 `789f662` 加窗口装饰修复的 Release / Modular 工作区复测。Ubuntu 的 libdecor 0.2.2 与 GTK 插件在原生 GNOME 会话协商 xdg-shell v6，完成 120 次呈现请求，零跳帧。独立 Mutter 46 会话中，鼠标拖动标题栏使窗口移动 65×38 像素，拖动右侧边框使窗口增宽 90 像素，最小化时呈现计数停止，恢复后继续增长，点击标题栏关闭按钮后进程成功退出。嵌套 Sway 的原有清屏像素、调整尺寸及关闭验收和 17 项 Renderer 定向 CTest 通过。关闭预览重新构建独立 Project 后，仍可在无桌面服务时返回呈现不可用。

2026-11-24 的干净提交双模式复验见 [Linux Wayland 双模式验收](../../docs/superpowers/plans/2026-11-20-renderer-forge-igraphics.md#linux-wayland-双模式验收)。

## 索引网格变换的 Linux 桌面验收

配置 `linux-tests` 时启用 `-DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`。`Renderer.ProjectShaders` 通过同一个 OriginGame 宿主运行 `indexed-mesh` 和 `mesh-transform` 场景，在嵌套 Sway 中取色。变换场景还验证透视除法、非等比缩放后的旋转、resize 后右移以及设备重开后回到原位。

若嵌套窗口长时间收不到呈现事件，先复查 `seat0` 的锁屏状态。锁屏时按[桌面操作指南](../../docs/misc/unlock-ubuntu-screen.md)解锁，在原会话重试。解锁失败或确认没有可用的本地桌面会话时，再按[虚拟显示指南](../../docs/misc/ubuntu-wayland-virtual-display.md)启动独立 Mutter，给验收命令指定对应的 `WAYLAND_DISPLAY`。画面证据按实际输出记录。

从共享源码目录运行 `WLR_RENDERER=vulkan ctest --preset linux-full -R '^Renderer[.]ProjectShaders$' --no-tests=error --output-on-failure`。见[网格变换实施与验收](../../docs/superpowers/plans/2026-11-26-renderer-mesh-transform.md)。

## Ubuntu Wayland 第三阶段复验

在 Ubuntu 真机的 Editor Modular 测试图运行 `cmake --workflow --preset linux-full`。再串行将同一图配置为 Game Modular 和 Game Monolithic，保持 `PANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`，每次重新构建并以 `-R '^Renderer[.](DesktopFrame|DesktopTriangle|ProjectShaders|ScenePresentation)$'` 筛选。最后恢复原测试图缓存。[第三阶段验收命令与逐轮结果](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#第三阶段验收结果)

Vulkan 结果需区分交换链像素、注入和验证层。`VulkanOverlayPresent` 相关定向用例检查图集上传和发布时序，以及呈现结果、退役和设备丢失的处理。`Renderer.DesktopFrame` 等实窗用例要求 Pangu 产品实际呈现。早先的 Mutter 虚拟输出轮次记录了 NVIDIA 队列不支持该 Wayland 表面、Intel DRM 渲染节点拒绝访问及 llvmpipe 上的 SDK 样例呈现。2026-12-22 在接有显示器的 GNOME Wayland 会话中检测到 Intel HD 630 与 GTX 1050 Ti 支持呈现。基于该会话的私有 Sway 中，`c0b8e39` 的 Editor Modular、Game Modular、Game Monolithic 测试图分别通过四项 Renderer 实窗检查。启用 Khronos Validation 的 GTX 1050 Ti 空场景 Overlay 通过可见画面、resize 与正常退出检查，日志零 `Validation Error`。[第三阶段定向补验](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机定向补验)

## macOS Metal 第四阶段复验

在 Metal 工具齐备的 Mac 上，依次配置 Release 的 Editor Modular、Game Modular、Game Monolithic，保持 `PANGU_BUILD_TRIANGLE_SHADER_CHECK=ON` 和正式版本锁。Editor 运行 `macos-full` workflow，检查 `Renderer.OverlayShaders` 是否实际执行。Game 图先构建，再列出和执行 `Renderer.TriangleLink`、`Renderer.IndexedMeshLink`、`Renderer.MeshTransformLink`、`Renderer.RetainedSceneLink`、`Renderer.DesktopFrame`，Modular 图加测 `Renderer.MetalAdapterSymbols`。macOS 项目 Shader 交付由 Overlay 和独立包用例覆盖。操作完成后恢复原图配置。[完整命令与结果](../../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录)

缺少 Metal 工具时可用 Shader 检查 OFF 构建原生目标和执行链接测试。合成图集用例检查空 drawable、提交失败和重开。GPU 回读与 `Renderer.DesktopFrame` 需实际设备，跳过原因分别记录。
