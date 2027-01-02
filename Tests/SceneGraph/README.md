# 桌面场景编辑器验收

多根作者索引以 `AssetStage.json` 声明的挂载为准。用 `AssetIndex[.]|AssetRegistryParity[.]` 检查未登记文档、重复身份、越界链接和受损来源。正式项目联调使用 `cmake -P Tests/SceneGraph/EditorAssetFlow.cmake`。

`PanguSceneEditorCoreTests.AssetRegistryParity.DiskView` 在每个桌面的 Engine 测试图中实际链接并调用只读 `AssetRegistryView`。用例在独立目录写出 OriginGame 同构的新版场景、Prefab、材质、纹理和输入映射，对照与宿主组共用的文件、身份、产品、边及错误位置预期，覆盖搬移、删除、错误覆盖与恢复，并核对每轮作者源及缓存目录。它可无 GPU 和无窗口运行。先构建对应的 `<platform>-full`，然后以 `-R '^PanguSceneEditorCoreTests[.]AssetRegistryParity[.]' --no-tests=error` 单独执行。

交互验收和 Wayland GPU 恢复均由 `cmake -P` 显式运行，不注册到 CTest，也不随 Full 执行。在已提交且干净的工作区设置 `LLVM_ROOT`，准备 CMake 4、Ninja 和对应平台工具链。两个入口各自复制 OriginGame、锁定当前提交并构建，无需预先运行 CTest。请与共享相同构建目录或桌面的其他任务串行执行。可在 `-P` 前传 `-DPANGU_TEST_BUILD_JOBS=4` 指定并行度，Windows 默认 4，Linux 默认 8。重复运行会刷新各自目录，请先备份要保留的证据。

## Windows

运行环境需要可交互的 Windows 桌面、D3D12 设备、Windows PowerShell 和 Windows 英语（美国）OCR 识别组件。观察器用客户区截图核对 Editor 中显示的文字和场景像素，通过 Win32 消息向自己启动且校验过所有权的窗口发送输入。该用例与其他独占 GPU 实窗测试串行。

实窗观察器向目标客户区发送鼠标移动、按下与释放，并使用 E 的物理扫描码 `0x12`。它对照面板拖拽、Escape、重新聚焦、关闭保存失败与取消、停止并重开后的场景。仅在编辑器项目副本中，当 `exit-pie` 标记存在时，门的交互动作改为提交 `ExitGame`，校验只结束试玩。构建独立 Game 前恢复原始源码。[联合运行命令](../Window/README.md)

```powershell
cmake -P Tests/SceneGraph/InteractiveEditor.cmake
```

以下 CTest 单独运行，包含进程所有权检查。

```powershell
cmake --preset windows-tests -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
cmake --build Build/Windows/Tests/Engine --target PanguProjectSceneTest
ctest --preset windows-full -R '^(SceneGraph[.]ProjectScene|Renderer[.]ScenePresentation)$' --no-tests=error --output-on-failure
ctest --preset windows-full -R '^SceneGraph[.]OriginGameDoor$' --no-tests=error --output-on-failure
ctest --preset windows-full -R '^SceneGraph[.]InteractiveEditorProcessOwnership$' --no-tests=error --output-on-failure
```

严格版本锁需要已提交且干净的工作区。驱动在 `Build/Windows/Tests/SceneGraph.InteractiveEditor/Project` 准备可写的完整 OriginGame 副本，通过 `Engine.commit` 固定当前提交。工作目录内独立的 `SceneGraph.InteractiveEditor/EditorEngine` 和 `SceneGraph.InteractiveEditor/GameEngine` 分别保存 Modular Editor 与 Monolithic Game 生产构建。截图、私有 `layout.ini` 和进程输出保存在 `SceneGraph.InteractiveEditor/Observe`，显式构建结束时间保存在 `SceneGraph.InteractiveEditor/build-times.log`。下次运行前复制要保留的证据。

实窗 PIE 和独立 Game 都执行 E 开门、途中反向、回到闭门和再次开门，观察器比较两者的画面位置。`SceneGraph.OriginGameDoor` 在项目消费图将同一正式场景分别经 GameEntry 载入 Cook Recipe、经 ScenePlaySession 启动 Play World。两个 World 执行相同的固定步长和 E 输入，逐步比较完整变换、检查反向与端点，并验证左侧参照不动。

`SceneGraph.InteractiveEditorProcessOwnership` 覆盖窗口出现前已退出的子进程和证据写盘失败。观察器在恢复产品线程前绑定私有 Win32 Job，关闭 Job 后才保存证据。该专项使用受控的无窗口进程。

## 无窗口门轨迹对照

`DoorParity.*` 在 Linux 和 macOS 的 Editor 测试图中验证 OriginGame 的正式场景与门逻辑。固定向量对照独立 World（Cook Recipe 和 Cook 输入映射）与 PIE（作者场景及源映射），覆盖键盘、手柄、主触点分组、同一步双击、系统取消与暂停清理。先构建 `PanguSceneEditorFrontendTests`，再按平台选择 CTest preset。

```sh
ctest --preset linux-full --no-tests=error --output-on-failure -R 'DoorParity[.]'
PANGU_DOOR_REPLAY=/absolute/path/to/door.tsv ctest --preset linux-full -V --no-tests=error -R 'DoorParity[.]TouchMatchesKeyboard'
```

回放从闭门状态按记录的步长运行。TSV 无表头，每行依次为从 1 开始的连续步号、正且有限的秒数、非负按下次数、是否按住（0 或 1）、有限世界 X。测试用次数和按住状态构造 E 键事件，每步比较提交后的世界 X，误差限为 `1e-6`。若路径无法读取或内容无效，回放失败。

## Ubuntu Wayland

真机最终验收时，在 GNOME 登录桌面直接启动 `PanguEditor`，重点复核输入法候选窗、跨应用剪贴板及 PIE 失焦后的指针释放。见 [Ubuntu Wayland 验收方法](../README.md#ubuntu-wayland-验收方法)。

交互验收脚本和独立 CTest `Window.GameAcceptance` 通过私有嵌套 Sway 连接运行。准备可呈现的 Vulkan 设备，以及 Sway、swaymsg、grim、wtype、wayland-info、zenity 和可显示中文的系统字体。Sway 观察器从自己的 socket 取窗口树和截图，输入目标是本轮启动的前台进程。

优先从原 GNOME Wayland 会话启动嵌套 Sway。锁屏时先按[桌面操作指南](../../docs/misc/unlock-ubuntu-screen.md)唤醒并解锁。解锁失败或确认没有可用的本地桌面会话时，再按[验收方法](../README.md#ubuntu-wayland-验收方法)改用独立 Mutter，给验收进程指定相应的 `WAYLAND_DISPLAY`。

```sh
dbus-run-session -- cmake -P Tests/SceneGraph/InteractiveEditor.cmake
```

以下 CTest 独立于交互验收。

```sh
cmake --preset linux-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON
cmake --build --preset linux-full --target PanguSceneEditorFrontendTests
ctest --preset linux-full -j 1 --no-tests=error -V -R 'DoorParity[.]|^SceneGraph[.]InteractiveEditorProcessOwnership$'
ctest --preset linux-full -j 1 --no-tests=error -V -R '^(Window[.]GameAcceptance|Renderer[.]DesktopFrame)$'
```

证据位于 Linux BuildRoot 的 `Tests/SceneGraph.InteractiveEditor/Observe` 和 `Tests/Window.GameAcceptance/Observe`。两个实窗用例使用相互隔离的项目副本。所有权反例及固定步长 DoorParity 可以在没有可呈现 GPU 的环境运行。实窗的 FaceSouth 用例需要分配物理手柄，设置 `PANGU_WAYLAND_PHYSICAL_GAMEPAD=1` 后按观察器提示驱动手柄，未分配设备时日志记录未验收。

2026-12-22 在 Ubuntu 真机分轮补验，`53e19dd` 的 `SceneGraph.ProjectScene` 和 `c0b8e39` 的 `SceneGraph.InteractiveEditor` 均为 1/1。GNOME 承载的私有 Sway 中，两档缩放验证启动后的可见画面、保存重开、PIE 与独立 Game 的 E 键门位、面板拖靠、取消关闭，以及 Escape 和失焦后的光标恢复。虚拟键盘覆盖中文字形和裁剪。此前隔离 Mutter 上的 `kOpen/kNoDevice` 与旧版 Editor 崩溃各自留档。[第三阶段定向补验](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机定向补验)

续验的 `390dcbc` 以严格 Git 版本锁重建及运行 `SceneGraph.InteractiveEditor`，1/1，耗时 711.43 秒。随后用该正式部署启动隔离项目副本，在独立 GNOME 上用 IBus libpinyin 验证中文预编辑、候选定位、提交和取消，在私有 Sway 中核对 Fcitx5 预编辑选区、组合期间 Ctrl+S 与 Esc，以及 GTK3 剪贴板往返。输入均为合成事件。该轮未覆盖 Sway 候选窗。[真机补验续记](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机补验续记)

### Fcitx 5 拼音候选窗

[候选窗专项](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#sway-候选窗复验)通过 `PANGU_WAYLAND_FCITX5=1` 启用。默认流程只检查合成字符、字形和裁剪，不要求安装 Fcitx 5。专项另需 Sway 1.10 或更新版本、`dbus-daemon`、`fcitx5`、`fcitx5-remote`、Classic UI 和拼音插件。详见 [Fcitx 的 Sway 配置说明](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland#Sway)。使用 Sway 1.9 时，能输入和提交中文仍可能没有候选弹窗。

从仓库根目录运行。下例使用 `moozen-ubuntu` 上为本轮准备的独立工具目录。其他环境若已有合适版本，可省略 `PATH` 设置。

```sh
PATH="/opt/sway-1.10.1/bin:$PATH" \
  PANGU_WAYLAND_FCITX5=1 dbus-run-session -- cmake -P Tests/SceneGraph/InteractiveEditor.cmake
```

观察器在私有 Sway 席位中启动独立 D-Bus 和 Fcitx 5，使用测试目录内的配置与词库。两档缩放都由虚拟键盘逐键输入拼音。观察器依据 Editor 上报的逻辑光标矩形检查浅色横排候选面板的边界与文字像素，验证提交后消失、再次输入后跟随光标移动、取消后不重复提交。显式启用后，缺少依赖或无法看到候选窗会使验收失败。

证据在 Linux 测试根的 `SceneGraph.InteractiveEditor/Observe/candidates-1.0/`、`SceneGraph.InteractiveEditor/Observe/candidates-1.25/` 及 `SceneGraph.InteractiveEditor/Observe/fcitx5/`。本专项不验证用户自定义主题或实体键盘。

### Wayland Vulkan 设备与表面恢复

准备上述 Wayland 环境及 Vulkan SDK 的 Khronos Validation 和 LunarG API dump 层。脚本使用 `linux-tests` 配置并显式构建独立宿主，只为恢复专项准备自己的 Editor 项目副本，无需运行交互验收，也不构建独立 Game。

宿主入口位于 [WaylandRecoveryHost.cpp](WaylandRecoveryHost.cpp)，探针位于 [WaylandRecoveryProbe.h](WaylandRecoveryProbe.h)。两个宿主复用 ProjectHost 的启动代码和同一份 `EditorRuntime` 实现，各自链接自己的帧循环。测试标记文件只由独立宿主读取。启用测试的构建图也不会把探针链接进 `PanguEditor`。

```bash
PATH="/opt/sway-1.10.1/bin:$PATH" dbus-run-session -- cmake -P Tests/SceneGraph/WaylandRecovery.cmake
# 只跑一轮 PIE 重建
dbus-run-session -- cmake -Drounds=1 -P Tests/SceneGraph/WaylandRecovery.cmake
```

`-Drounds` 指定 PIE 连续重建次数（1–100），默认 50 次。旧环境变量 `PANGU_WAYLAND_GPU_RECOVERY` 不再生效。编辑态另重建一次。观察器检查同一进程和主窗口、世界标识、图集重传、中文字形、未保存编辑、撤销重做、试玩门位和输入、保存及退出。随后核对主动撤销附件后的重挂、尺寸与全屏切换，以及同一设备上两个临时原生窗口的呈现请求和退役。独立 Game 由 `Renderer.ScenePresentation` 验证主动 Reopen。

Linux 测试根的 `SceneGraph.WaylandRecovery/Gpu/Recovery/` 保存编辑器日志和画面，`SceneGraph.WaylandRecovery/Gpu/api.log.txt` 记录 Vulkan 调用。逐项核对设备、表面与交换链创建和销毁计数，单独统计驱动返回值。受控重启和重挂不能证明驱动丢失设备或原生表面后的自动恢复。本测试不复位 GPU。

## macOS AppKit 与 Metal

在 `macos-tests` 的 Editor Modular 图中构建 `PanguSceneEditorFrontendTests`、`PanguEditorAcceptanceObserver` 及编辑器。用 `ctest --preset macos-full --no-tests=error -R 'MacEditor[.]|DoorParity[.]|^SceneGraph[.]InteractiveEditorProcessOwnership$'` 核对关闭、保存、焦点、固定步门轨迹和观察器所有权。DoorParity 对照生产项目门逻辑、作者输入映射与 Cook Recipe。

在登录的 AppKit 会话单独运行 `cmake -P Tests/SceneGraph/InteractiveEditor.cmake`，记录用时及部署版本。预检要求 Metal 编译器、可呈现设备、辅助功能和屏幕录制权限。保留两档缩放、真实中文候选与提交、跨应用粘贴、拖拽、保存重开、PIE、关闭取消及实体手柄记录。预检失败保留证据，并登记缺失条件。[第四阶段验收记录](../../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录)

## 正式项目副本实窗验收

干净提交且本地覆盖关闭时从根目录执行 `cmake -P Tests/SceneGraph/EditorAssetFlow.cmake`。Windows 使用 PowerShell，Linux 使用既有私有嵌套 Sway，macOS 需要已授权的活跃 AppKit 会话和 Metal 工具。Python 3.10+，Windows 与 macOS 的原生 PNG 读取还需 Pillow。所有构建和观察均归属平台 BuildRoot 下的 Tests/SceneGraph.EditorAssetFlow。预览开发包按项目与批次保存在 EditorPreview。

`python -B Tests/SceneGraph/EditorAssetEvidence.py --self-test` 执行反例。保留该轮 Run、重定位交付物及对应预览包后，运行 `python -B Tests/SceneGraph/EditorAssetEvidence.py --check <Run/Observe>` 离线重验。

作者会话保存后先对照 inputs.json 的场景源摘要、产品接纳批次与 GPU 同步状态，再从同一进程启动 PIE。保存重开另行验证。恢复组从未打开过的 Recovery-<随机值> 工程及专用 HOME 启动，使用独立消费图，按物理项目路径核对 DDC 与分析数据库。保留两份原始工程、各自缓存目录与 Game 的 Stage 清单。

Editor 截图底部编码该次呈现帧号。截图请求期间逐帧记录状态，重试须使用图中对应的帧回执。独立 Game 先预热 120 帧，白帧实际可见后收取截图摘要，继续呈现一次场景并保持到观察器交回场景图摘要。离线校验核对两个摘要、两次确认间的唯一场景帧和正常关停。

Game 消费图与部署入口位于当轮受管目录 `Run/Game`。重跑时只复用 `Graph/EditorEngine` 和 `Graph/GameEngine` 两个 Producer。旧 `Graph/Game` 中断现场不再参与构建，支持文件的身份保护保持不变。

观察器仅在隔离图编入控件定位和 ImGui 合成输入、并排观察、受控重开及 Forge 第二场景失败。Editor 截图通过子进程、窗口号、图中实际呈现帧号和该帧回执关联。Linux 沿用 InteractiveEditor 的私有 Sway 和虚拟键盘，使用 1 倍输出及原生 PPM 取图。E 和 FaceSouth 使用两次独立 PIE 的固定步回放，实体设备需单列验收。原生路由及项目编辑交互执行 InteractiveEditor.cmake，双模式搬移及 Game 轨迹仍执行 OriginAssetTests.cmake 的 verifyGraphics 专项。
