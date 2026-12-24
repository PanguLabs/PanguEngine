# Ubuntu Wayland / Vulkan 窗口、输入与场景编辑器第三阶段 Implementation Plan

> **归档说明**　任务 1–13 的实现已完成。下文保留原实施清单和历史轮次，复选框不再跟踪进度。当前结论见[任务 14 验收汇总](#验收汇总)，复验入口见[场景编辑器测试说明](../../../Tests/SceneGraph/README.md#ubuntu-wayland)。

**目标**　让 Ubuntu 真机上的 OriginGame 独立 Game 与 `PanguEditor --project <Project.toml> --edit-scene [场景键]` 共用桌面窗口和输入，在 Vulkan 上完成编辑、保存重开、试玩和恢复。

**架构**　将现有 Wayland 图形入口的连接、libdecor 配置和消息泵迁入 Window。Application 沿用第二阶段的 DesktopGame、DesktopInput、WindowController 和 DesktopSurface，Frontend 沿用同一套 ImGui 绘制数据。Renderer 在 Forge 内共用 Overlay 绘制流程，将纹理局部复制和呈现结果处理限制在后端。

**技术栈**　C++23、Clang 23 / libc++、CMake 4.0+、Ninja、Wayland、libdecor ≥ 0.2.2、The Forge、Vulkan、Dear ImGui、GoogleTest、CTest。下文新增依赖和私有接口属于实施建议，未冻结。

**规格**　[跨平台窗口、输入系统与 SceneEditor 设计](../specs/2026-12-16-window-input-scene-editor-design.md)第 3 阶段，承接[第二阶段](2026-12-19-windows-window-input-d3d12.md)与 [ADR-0028](../../../wiki/decisions/0028-desktop-window-routing.md)。

**状态**　2026-12-23，第三阶段已合入 `main`，任务 14 的验收记录已归档。[手柄按住重连误触发和 Vulkan 原生异常恢复](#遗留问题与补验条件)分别保留为未通过和未验收，不阻塞第四阶段 macOS / Metal。

**合入核对**　远端 `main` 从 `9598813` 更新至 `0de364a`。该提交与功能分支 `feat/window-input-scene-editor` 的 `5e17888` 具有相同的 Git tree `e9707e80c8251f1afb91d9e47f193a784976d348`。归档前工作区干净。最后一次[手动脚本复验](#改为手动脚本后的复验)对应 `7f3ad52`，其后至 `5e17888` 仅更新本计划。本次归档未重跑全量测试。

## 全局约束

- 只接入 Ubuntu 原生 Wayland。禁止用 X11 句柄替代 Wayland 表面。保留 Forge 编译所需的 X11 头文件。macOS、移动端、多窗口、独占全屏及 Windows 手柄重连行为调整均不在本阶段。
- 主线程唯一泵送。Window 不依赖 Input 或 Renderer。Application 在回调返回前复制临时数据，按接收顺序排队，在安全点分发。每个宿主一个 InputSystem，编辑器和 PIE 各有上下文。Game 读部署 Recipe，PIE 每次 Play 读源映射。
- 图形宿主私有链接平台依赖。Headless Game、Headless Editor、Cook、Input 单测和 ECS 保持原有依赖边界。Editor 只交付 Modular，Game 验收 Modular 与 Monolithic。构建产物名不加平台名，协议生成代码只进构建树。
- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[构建规范](../../../wiki/foundation/build-system.md)、[CMake 命名](../../../wiki/foundation/cmake-naming.md)和[测试规范](../../../Tests/README.md)。改动的 CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)` 并校验目标编译器。正式测试保留在 Tests，临时材料限 `.superpowers/sdd/2026-12-21-ubuntu-wayland-vulkan/`。
- 以下路径简写以仓库根为起点。W = `Source/Runtime/Window`，D = `Source/Runtime/Application/Private/Desktop`，P = `Source/Runtime/Application/Private/Platform`，R = `Source/Runtime/Renderer/Private/Backends`，F = `Source/Editor/SceneEditor/Frontend`，T = `Tests/Window`。新建文件在各任务列出，同时接入所属 CMakeLists.txt。

## 评审重点

1. 失焦后同批收到按键、最小化和恢复，既不能补发新按下，也不能覆盖原取消原因。任务 4、8。
2. Escape 后立即重新捕获，旧原生锁的迟到通知不能释放新锁。任务 5。
3. 中文组合中切走焦点，旧批次提交不得进入下一个编辑框或游戏。任务 6。
4. 分数缩放与尺寸变化同帧到达，字体、裁剪、视口与鼠标只能换算一次。任务 3、11。
5. 字体图集更新已经提交但呈现失败，下一帧不得读到未发布的版本或提前销毁在途资源。任务 9、10。

## 实施前检查与运行约定

2026-12-21 在 `moozen-ubuntu` 首次检查，共享源码 HEAD 为 `9598813`。检测到 wayland-client / wayland-cursor 1.22.0、wayland-protocols 1.45、libdecor 0.2.2、Vulkan pkg-config 1.4.363、wayland-scanner、Sway、grim、zenity、Noto Sans CJK SC。当时 GNOME 的 `wayland-0` 公布了 xdg_wm_base v6、wl_seat、data-device、viewporter、fractional-scale、relative-pointer、pointer-constraints 和 text-input-v3。

**安装后复核（2026-12-21，`d19905f`）**　`moozen-ubuntu` 上以下五个包均已安装。版本为本机实测值，不作为最低版本要求。

| Ubuntu 软件包 | 已安装版本 | 用途 |
| --- | --- | --- |
| `libxkbcommon-dev` | `1.6.0-1build1` | 键盘布局与修饰键 |
| `libfontconfig-dev` | `2.15.0-1.1ubuntu2` | 编辑器字体发现 |
| `libudev-dev` | `255.4-1ubuntu8.19` | 手柄枚举与热插拔 |
| `libevdev-dev` | `1.13.1+dfsg-1build1` | 手柄事件与状态同步 |
| `wtype` | `0.4-3` | 嵌套 Wayland 会话的键盘输入测试 |

`pkg-config` 已识别四个开发库。使用 Clang 23.1.0、C++23 和 libc++ 编译包含四组头文件的最小程序并链接四个库，检查通过。尚未构建引擎目标。非登录 SSH 命令中 `LLVM_ROOT` 为空，登录 shell 已配置为 `/opt/llvm-23.1.0`，批量执行时使用 `bash -lc` 加载环境。

**实窗条件**　`/usr/bin/wtype` 可执行并输出用法。复核时 `/run/user/1000/` 下没有 Wayland socket，尚未验证输入注入及隔离性。任务 13 前需在嵌套 Sway 中复查协议与输入目标。GPU 呈现、中文输入法和实体手柄仍待实测。无设备访问权时记录阻塞项，禁止放宽整个 `/dev/input` 的权限。

从 Windows 使用 `ssh -o BatchMode=yes moozen-ubuntu`，以下 shell 命令在该 SSH 会话内执行。首次配置前记录 `$HOME/PanguEngineBuild/Linux/Tests/Engine/CMakeCache.txt` 是否存在及原有目标、模式、Shader 检查选项。按[解锁指南](../../misc/unlock-ubuntu-screen.md)准备桌面，解锁失败时按[虚拟显示指南](../../misc/ubuntu-wayland-virtual-display.md)更换 socket，记录使用的输出。不得复制源码或混用宿主构建树。

```bash
cd /home/moozen/WindowsGit/PanguEngine
export XDG_RUNTIME_DIR="/run/user/$(id -u)"
export WAYLAND_DISPLAY=wayland-0
git rev-parse HEAD
cmake --list-presets=all
wayland-info
pkg-config --modversion wayland-client wayland-cursor libdecor-0 wayland-protocols vulkan
command -v wtype
"$LLVM_ROOT/bin/clang++" --version
pkg-config --modversion xkbcommon fontconfig libudev libevdev
cmake --preset linux-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON
```

**每项执行顺序**　先注册用例和断言，运行本项末尾列出的命令或下列函数确认因预期缺口失败。缺依赖、空筛选或 SSH 故障不算红灯。实现后以同一命令重跑，要求选中全部预期用例、零失败、零跳过。修改构建图后先重配。每项用仓库配置检查改动的 C++，运行 `clang-format --dry-run --Werror <文件>` 及 `clang-tidy -p "$HOME/PanguEngineBuild/Linux/Tests/Engine" <文件>`，其他目标选其实际编译数据库。每项勾选前核对 `git diff --check`，只暂存该项文件，以所列标题提交并登记短 SHA 与结果。

```bash
check_group() {
    cmake --build --preset linux-full --target "$1" &&
    ctest --preset linux-full -j 1 --no-tests=error --output-on-failure -R "$2"
}
```

任务 1–8 按序接通 Game。任务 9–10 可独立准备，任务 11 需要 8 和 10，任务 12–14 完成部署与实窗验收。任务 1–7 不提前删掉当前可用的 Linux 图形入口。

## 任务 1　分离可复用的桌面事件队列

**文件**　改 D/`DesktopEvents.h`、`Win32Keyboard.cpp`、`Win32Input.h`、`Win32Text.cpp`、`Win32Gamepad.cpp`、`GamepadSource.h`、`DesktopGame.h`、F/`SceneEditorWindow.cpp` 和 `cmake/PanguApplication.cmake`。新增 D/`DesktopEvents.cpp`、`DesktopDevice.h`、`GamepadPump.cpp`、`Win32KeyboardState.h`、T/`DesktopOrderTests.cpp`。

- [ ] 在 Windows 的 PanguDesktopHostTests 增加 `DesktopOrder.MixedBatch`。依次投递失焦、按键、确认，断言 `Drain()` 保序、再次读取为空。用同一假手柄对照连接快照和下一次边沿。先用仅含平台中立字段的测试适配器暴露 BYTE、XInput 常量依赖。
- [ ] 将 `void DesktopEvents::Push(DesktopEvent)`、`std::vector<DesktopEvent> Drain()`、`Status OnWindow(const window::WindowEvent&)` 及共享的 `AppendInput` 移出 Win32Keyboard。把键鼠设备 ID 和 AppendInput 声明移到 DesktopDevice.h。按私有 include 路径选择平台键盘状态和 NativeView。保留 `Status OnMessage(const window::detail::NativeMessage&)`。把 XInput 按钮转换到内部统一位表，公共 `GamepadPump::Poll` 不读系统宏。用私有 `PlatformGamepadSource` 别名替换两处具体成员类型。
- [ ] Windows 根目录运行 `cmake --build --preset windows-full --target PanguDesktopHostTests PanguSceneEditorFrontendTests` 和 `ctest --preset windows-full -R '^(PanguDesktopHostTests|PanguSceneEditorFrontendTests)[.]' --no-tests=error --output-on-failure`。保持现有文本、设备与路由断言。提交 `refactor: 分离桌面事件队列与平台设备样本`。

## 任务 2　建立 Wayland 窗口与唯一事件泵

**文件**　改根 `CMakeLists.txt`、`cmake/Platform/Linux/WaylandDependencies.cmake`、`Source/ThirdParty/WaylandWindow/CMakeLists.txt`、W 和 Tests、T 的 CMakeLists.txt。新增 W/`Private/Wayland/{WindowState.h,NativeView.h,Window.cpp,MessagePump.cpp}`、T/`WaylandWindowTests.cpp`。

- [ ] 新增 `WaylandWindow.OpenClose`、`NoDisplay`、`SeatRemoved`。配置前不发布可绘制尺寸，断连有诊断，关闭请求可取消，移除 seat 后不再回调旧接收者。实窗测试单列 PanguWindowNativeTests，纯状态测试进 PanguWindowTests。把 Windows 专用 HeadlessObserver、LoadFixture 和 PowerShell 注册留在 WIN32 下。
- [ ] 用现有 `_pangu_require_wayland()` 复用依赖，按需以 wayland-scanner 从系统 XML 生成私有 client-header 和 private-code，声明输入输出及并行构建依赖。Linux 图形和测试图按需注册 Pangu::Window。私有 `NativeView` 借出 display、surface，`NativeEventSink` 沿用同名回调且不含 Input 类型。
- [ ] 从 P/`Wayland.cpp` 迁入 RAII 资源顺序和 libdecor 回调，实现 `Status Window::Open(const Settings&, Role, EventSink&)`、`Pump()`、`Wait(std::chrono::milliseconds)`、`Close()` 与状态查询。等待有界，检查分派和连接错误，C 回调只记录错误。释放顺序为输入对象、frame、surface、装饰上下文、连接，部分创建失败同样回收。
- [ ] `check_group PanguWindowNativeTests 'PanguWindowNativeTests[.]WaylandWindow[.]'`，`check_group PanguWindowTests 'PanguWindowTests[.]WaylandWindow[.]'`，两组各注册至少一项。提交 `feat: 接入 Wayland 窗口与主线程事件泵`。

## 任务 3　确认窗口状态、全屏与缩放

**文件**　新增 W/`Private/Wayland/{Configuration.h,Metrics.cpp,WindowCommands.cpp}`、T/`WaylandMetricsTests.cpp`。迁移 P/`WaylandConfiguration.h` 的配置语义，保留 `Tests/Renderer/WaylandConfigurationTests.cpp` 原断言至任务 8 完成切换。

- [ ] `WaylandMetrics.Configure` 输入 720×480、比例 180/120，断言逻辑尺寸不变、物理 1080×720。交换 scale/configure 到达顺序结果一致。对照零建议尺寸、挂起期间 resize、恢复、输出移除、无分数协议和溢出。
- [ ] `WaylandMetrics.ModeAck` 注入全屏请求、无关 configure、实际全屏、退出全屏、恢复确认。检查请求 token、实际尺寸和窗口化尺寸保存，切换中改尺寸被拒，未获确认的请求有失败或取消终态。
- [ ] 实现 `Status Window::Apply(std::uint64_t, const Control&)` 的标题、尺寸和模式分支。libdecor commit 后发布 Metrics。优先 fractional-scale + viewporter，否则使用整数 buffer scale，统一像素取整。普通失焦与 suspended 分开，未提供可靠挂起信号时报告限制。合成器管理绝对位置，不承诺恢复坐标。
- [ ] `check_group PanguWindowTests 'WaylandMetrics[.]'`。提交 `feat: 同步 Wayland 显示模式与帧缓冲尺寸`。

## 任务 4　接入键盘、座席焦点和有序样本

**文件**　新增 W/`Private/Wayland/Seat.cpp`、D/`WaylandKeyboard.cpp`、`WaylandKeyboardState.h`、T/`WaylandKeyboardTests.cpp`。修改 W 的 Wayland 私有消息和 T 的测试接线。

- [ ] `WaylandKeyboard.LayoutAndFocus` 用两份布局输入相同物理位置，检查 PhysicalKey 不变、逻辑键随布局改变。按住进入、重复、失焦后同批按键、seat 能力消失均不得重复激活。检查损坏的 keymap、替换和 fd 回收。
- [ ] Window 管理 wl_keyboard 生命周期和原生 keymap 样本，Application 用 xkbcommon 解释修饰键与布局，区分 evdev 物理编号和 xkb keycode。通过 `DesktopEvents::OnMessage` 排队，按获焦时的按住集合抑制至释放。重复计时纳入 Wait 上限，失焦取消重复。只在未启用系统文本通道时产生普通文本。
- [ ] Linux 复用 PanguDesktopHostTests 名称，按平台选择源文件，先只链接已完成的适配单元。此时实现焦点重置回调及空组合状态清理，任务 6 再扩展组合事件，确保虚表可链接。`check_group PanguDesktopHostTests 'WaylandKeyboard[.]|DesktopOrder[.]'`。提交 `feat: 转换 Wayland 键盘与焦点事件`。

## 任务 5　接入指针、约束与异步捕获

**文件**　新增 W/`Private/Wayland/PointerControl.cpp`、D/`WaylandPointer.cpp`、T/`WaylandPointerTests.cpp`。复用 D/`WindowController.cpp` 和 `RequestQueue.cpp`。

- [ ] `WaylandPointer.Coordinates` 对照 1×、1.5×、2× 的同一逻辑点击和相对增量，核对滚轮方向、同帧离散与连续值只计一次、跨面板拖动后释放给原接收者。
- [ ] `WaylandPointer.LateLock` 覆盖请求执行前 Escape 再获焦为 Rejected，已发出后 Escape 为 Canceled，随后新锁成功，旧 locked/unlocked 回调不得改写新状态。测试缺协议、Stop 后重开及座席移除。
- [ ] 实现 `Window::SetCursor(CursorShape, bool)`，按 enter serial 设置光标，使用 wayland-cursor。按 Capture/RelativeMouse 组合维护单个有效的 confined 或 locked 对象，锁定时取相对运动，撤销时恢复光标。仅在原生确认后更新状态，协议缺失返回 Unsupported，不能用绝对坐标差伪造相对输入。
- [ ] `check_group PanguDesktopHostTests 'WaylandPointer[.]|WindowControl[.]|WindowRequests[.]'`，将兼容的控制器测试接入 Linux。提交 `feat: 实现 Wayland 指针控制与捕获撤销`。

## 任务 6　交付中文组合、剪贴板和关闭确认

**文件**　新增 W/`Private/Wayland/{TextInput.cpp,Clipboard.cpp,Dialogs.cpp}`、D/`WaylandText.cpp`、T/`WaylandTextTests.cpp`、`WaylandClipboardTests.cpp`。

- [ ] `WaylandText.Batch` 以“中文”预编辑、选区字节范围 0–3、提交、空组合和焦点切换构造两批 done。核对首字选中、提交一次、失焦清空、旧批作废。覆盖无选区、非法 UTF-8 边界、缺 text-input-v3、组合中按 E、Escape 和 Ctrl+S。
- [ ] `WaylandClipboard.Transfer` 用隔离管道验证 UTF-8、自有内容、对端关闭、部分读写和超时。验证取消、保存、放弃、不存在对话框工具和保存失败均不静默丢失文档。
- [ ] `Status Window::SetTextInput(bool, Point, float)` 对焦点变化启停 text-input-v3，按内容区逻辑坐标更新候选框，按 done 和焦点代次划分批次。接入 `DesktopEvents::OnTextInputReset` 和 `ClearPreedit`，禁用重复文本来源，组合期抑制快捷键。缺协议时保留基础键入并明确标记中文能力缺失。
- [ ] 用 wl_data_device 实现 `Result<std::string> ReadClipboard()` 与 `Status WriteClipboard(std::string_view)`。泵内非阻塞传输、限时等待、无递归业务分发。正常关闭沿用 ImGui 弹窗。图形不可用时 `ConfirmUnsaved`、`ShowError` 可通过独立参数启动 zenity，禁止拼接 shell，失败保留文档并报告错误。
- [ ] `check_group PanguDesktopHostTests 'Wayland(Text|Clipboard)[.]'`。提交 `feat: 接入 Wayland 中文输入与编辑器系统交互`。

## 任务 7　接入 Linux 标准手柄

**文件**　新增 D/`LinuxGamepad.cpp`、`LinuxGamepad.h` 和 T/`LinuxGamepadTests.cpp`，修改 D/`GamepadSource.h` 与 `cmake/PanguApplication.cmake`。

- [ ] `LinuxGamepad.Snapshot` 用录制格式的合成样本验证两台设备、FaceSouth、十字键、双摇杆、两扳机与厂商信息。按住 A 或偏轴重连时第一次快照不激活，释放或回中后再按只触发一次。E 同时按住时断开手柄不取消 Interact。
- [ ] `LinuxGamepad.Resync` 覆盖同一路径换设备、热拔、权限拒绝、SYN_DROPPED、轴范围异常和同一轮按下再释放。禁止只读帧末快照而丢失边沿，不能把普通键盘当手柄。
- [ ] 用 libudev 枚举和监控标记的手柄，以 libevdev 非阻塞读取，按设备能力映射按钮与轴，方向、范围转换后交给共享死区逻辑。沿用 `Result<PadSample> Read(std::uint32_t slot)`，为有序报告增加内部批次读取入口，Windows 默认单快照。维护槽位与设备身份，替换前先发布断开，重同步基线不得伪造按下。每轮只轮询一次。
- [ ] `check_group PanguDesktopHostTests 'LinuxGamepad[.]'`。提交 `feat: 接入 Linux 标准手柄与热插拔`。

## 任务 8　切换独立 Game、共享宿主和图形夹具

**文件**　改根 `CMakeLists.txt`、`cmake/PanguApplication.cmake`、`cmake/PanguSharedHost.cmake`、`Source/Runtime/ProjectHost/{CMakeLists.txt,ProjectLaunch.cpp}`、P/`Wayland.cpp`、D/`DesktopGame.cpp`。将 D/`Win32Drawable.h` 改为 `DesktopDrawable.h` 并更新引用，新增 D/`WaylandDrawable.cpp`、T/`WaylandHostTests.cpp`。

- [ ] `WaylandHost.PauseAndRetire` 注入捕获丢失、失焦、挂起和恢复，验证上一模拟步的持续动作只收到一次原原因取消。普通失焦保留待交付按下和 Delta，挂起丢弃积压，恢复首步不补时。对照零尺寸、过期代次、Busy、重试和取消关闭。
- [ ] `Result<Drawable> BorrowDrawable(const window::Window&) noexcept` 只借出有效的 `renderer::WaylandSurface` 和物理像素。复用 `DesktopSurface::Sync`、`TryClose` 和 `Retire`，先退役后销毁。P/`Wayland.cpp` 对齐 Win32 夹具的 `RunFixtureGraphics` 与 Window 查询。将原配置测试指向任务 3 的实现并移除旧类，禁止第二个泵。
- [ ] 接通 GAME、FIXTURE、GameHostSupport、导出模块和 `PG_PROJECT_DESKTOP_SETTINGS` 条件。覆盖静态目录及动态宿主，确认 ProjectLaunch 进入 DesktopGame、每个入口只编译一份适配器。保留 Apple、Android、Win32 专属编译和运行库处理。
- [ ] `check_group PanguDesktopHostTests 'PanguDesktopHostTests[.]'`，再运行 `ctest --preset linux -R '^Renderer[.]DesktopFrame$' -V --no-tests=error`。沿用 720×480 到 560×360、换色、至少 120 次呈现与合成器关闭检查。提交 `feat: 统一 Linux 游戏与图形夹具的桌面宿主`。

## 任务 9　编译 Vulkan UI Shader 并实现图集上传

**文件**　改 `cmake/PanguTriangleShaders.cmake`、`Shaders/FSL/Editor/Overlay.srt.h`、`Source/Runtime/Renderer/CMakeLists.txt`、R/`ForgeOverlay.{h,cpp}` 和 `Tests/Renderer/CMakeLists.txt`。新增 R/`ForgeOverlayUpload.h`、`ForgeOverlayVulkan.cpp`、`ForgeOverlayD3D12.cpp` 与 `Tests/Renderer/OverlayUploadTests.cpp`。

- [ ] `OverlayUpload.Rectangles` 检查 RGBA8 全图和偏移 (3,5) 的 7×2 子矩形，行有效字节 28，检查连续多块、边界、越界和乘加溢出。比较未覆盖区域，确保无整图覆盖。构建 `PanguOverlayShaderCheck` 复现 Windows 门控。
- [ ] 复用 Editor/shaders.list 和 Linux FSL 编译链生成 Vulkan 字节码，SRT 与资源槽位和现有着色器对应。分离 D3D12 头、对齐和复制调用。保留 `ForgeOverlay::Prepare`、`RecordUploads(Cmd&) const noexcept` 的调用约定。
- [ ] 本地 Forge 的 `cmdUpdateSubresource` 对单平面纹理固定从原点复制整级。全量采用共享路径，局部按 CopyRect 生成 Vulkan buffer-to-image 区域，检查 offset、rowLength 单位、mapped 内存刷新、复制前后资源屏障。共用顶点索引、Alpha、裁剪和描述符生命周期。
- [ ] `cmake --build --preset linux-full --target PanguOverlayShaderCheck PanguRenderer`，`check_group PanguRendererTests 'OverlayUpload[.]'`。Windows 同步构建两目标并运行对应测试。提交 `feat: 支持 Vulkan 编辑器着色器与字体图集更新`。

## 任务 10　让 Vulkan 呈现结果决定图集发布

**文件**　改 R/`ForgeBackend.cpp` 内持有 Overlay 的声明及调用点、`ForgeOverlay.cpp`、`Source/ThirdParty/TheForge/CMakeLists.txt`。新增 R/`VulkanOverlayPresent.h`、`Tests/Renderer/VulkanOverlayPresentTests.cpp`。桥接使用 `Source/ThirdParty/TheForge/Patch/0003-vulkan-present-result.patch`，不得改 Repo 子模块。

- [ ] `VulkanOverlayPresent.Transaction` 在同一图集版本序列注入成功、SUBOPTIMAL、OUT_OF_DATE、DEVICE_LOST、其他失败。断言每帧仅一次原生 present，正常成功发布一次，次优成功可发布并安排重建，过期不发布并触发重挂，设备丢失进入恢复路径。失败后重试不引用已退休资源。
- [ ] 当前 Forge `queuePresent` 返回 void 并吞掉 OUT_OF_DATE。为 Linux 构建树中的 Vulkan.c 增加私有结果出口，原入口沿用同一实现，保留锁、等待信号量、队列选择和错误处理。不得在返回后再提交一次。把结果映射到现有 Renderer 错误和重建通道，不能只凭 `CheckDevice` 成功认定已显示。
- [ ] 将 Prepare、上传、场景后绘制、提交、`Publish()`、退役、设备关闭的门控从 D3D12 扩至 Linux Vulkan。失败帧隔离 Pending，等 fence 后回收，重开后重新上传字体。保留 DXGI 和 Android 原路径。
- [ ] `check_group PanguRendererTests 'VulkanOverlayPresent[.]|OverlayUpload[.]'`，重跑 Renderer.DesktopFrame 验证普通 Game。提交 `feat: 按 Vulkan 呈现结果发布编辑器图集`。

## 任务 11　接入 Linux SceneEditor 与 PIE

**文件**　改 `Source/ThirdParty/ImGui/CMakeLists.txt`、`Source/Editor/SceneEditor/CMakeLists.txt`、F/`CMakeLists.txt`、`EditorInput.cpp`、`EditorPlatform.cpp`、`SceneEditorWindow.cpp`、`cmake/PanguProject/CMakeLists.txt`、`Tests/SceneGraph/CMakeLists.txt`。新增 F/`EditorPlatformLinux.cpp`、`EditorPlatformWin32.cpp` 和 `Tests/SceneGraph/LinuxEditorTests.cpp`。

- [ ] `LinuxEditor.LayoutAndText` 隔离 XDG_CONFIG_HOME，验证 HOME 回退、不可写目录、字体缺失和中文字体集合索引。1× 与 1.5× 对照同一控件、裁剪矩形、场景视口和输入法光标。检查组合期间不保存、不触发开门。
- [ ] `LinuxEditor.PlayFocus` 检查聚焦首击和配对释放、拖出面板、Escape、手柄焦点、Stop/Play、游戏请求退出及修改主窗口被拒。关闭确认暂停模拟，取消保留未保存文档，设备故障可重试。
- [ ] 抽出布局路径和字体来源，Linux 通过 fontconfig 选择覆盖所需字形的字体及 face index，沿用 ImGui 和已有 EditorRouter、EditorPlay。移除共享文件对 windows.h 和 Win32Drawable 的直接依赖。按逻辑尺寸布局，仅在渲染交接时换算像素。
- [ ] 打开 Linux Modular Editor 和测试图的 Frontend、ImGui、`projectDesktopEditor` 与 Overlay 部署条件。测试头文件按平台选择，PowerShell 观察器仅限 Windows。不得向 Game 包加入 UI Shader。
- [ ] `check_group PanguSceneEditorFrontendTests 'PanguSceneEditorFrontendTests[.]'`，`cmake --build --preset linux-full --target PanguEditor`。提交 `feat: 在 Wayland 上接通场景编辑与试玩`。

## 任务 12　验证独立 Project、部署与无窗口隔离

**文件**　改 T/`CMakeLists.txt`、`IndependentProject.cmake`、`InspectPackage.cmake`、`Fixtures/WindowProject/CMakeLists.txt`、`Tests/Input/HeadlessDependencies.cmake` 和 `Tests/Renderer/Acceptance/BuildProject.cmake`。新增 T/`ObserveHeadlessLinux.py`、`HeadlessLoadFixture.cpp`。

- [ ] 为 `Window.IndependentProject` 增加 Linux 反例。分别引入 Window 头、ELF 链接依赖以及运行后短暂 dlopen 再卸载的受控共享库，三个检查须分别拒绝。检查 Ninja 实际头依赖、链接命令和 `readelf -d`、受测子进程的动态装载记录，禁止仅在进程退出前采样一次。
- [ ] 对 Headless Game、Headless Editor 验证 Window、Renderer、Wayland、libdecor、Vulkan 未引入。另查 Cook、Input、ECS 不经新接线引入图形依赖。移除 DISPLAY 和 WAYLAND_DISPLAY 后实际启动无窗口夹具，保留原 Renderer 隔离断言。
- [ ] 同一独立 Project 依次构建 Modular、Monolithic，验证 Pangu::Window 和 Pangu::Input 的正常传播、模块装载、移动包后启动。覆盖缺省与覆盖配置、非法尺寸、未声明映射、有映射、单文件增量 Cook、缺失或损坏 Recipe。逐包核对部署映射、登记的源文件排除、其他资产保留、Editor 独有 UI Shader。
- [ ] `cmake --build --preset linux-full` 后执行 `ctest --preset linux-full -j 1 -R '^Window[.]IndependentProject$' --no-tests=error -V`。提交 `test: 覆盖 Linux 双模式部署与无窗口隔离`。

## 任务 13　建立可复现的 Wayland 实窗验收

**文件**　改 T/`WindowAcceptance.cmake`、T/`CMakeLists.txt`、`Tests/SceneGraph/{CMakeLists.txt,InteractiveEditor.cmake}`、`Tests/Renderer/Acceptance/ObserveWayland.py`。新增 T/`ObserveWaylandWindow.py`、`Tests/SceneGraph/ObserveWaylandEditor.py`、`Tests/SceneGraph/WaylandObserverTests.py`。为固定步长对照新增 `Tests/SceneGraph/DoorParityTests.cpp` 并接入 PanguSceneEditorFrontendTests。检查 `cmake/Testing/TestWorkDirectory.cmake` 和 `Tests/BuildSystem/TestInfrastructure/TestClassificationTests.cmake` 的路径及标签约束。

- [ ] 先注册 Linux 版 `SceneGraph.InteractiveEditorProcessOwnership`。对照错误 PID、焦点切走、目标退出、同色诱饵窗口、空截图和超时。任一身份不明均停止注入，失败只清理由本轮启动的进程。用例不得操作用户桌面或保存用户剪贴板。
- [ ] 复用[既有嵌套 Sway 观察器](../../../Tests/Renderer/Acceptance/ObserveWayland.py)的独立 socket、窗口树和 grim 截图。在嵌套 Sway 专用连接内使用 `wtype` 和 `swaymsg` 的 seat cursor 命令驱动前台窗口，使用前检查协议与工具可用性，缺失时明确失败或登记未验收。脚本用测试目录中的项目副本和独立布局目录，验证源工程未被写入。沿用系统用例的串行、超时与资源标签。
- [ ] `Window.GameAcceptance` 对两种包验证窗口标题、逻辑尺寸、命令行覆盖、调整、全屏、恢复、捕获、失焦、挂起、关闭及实际场景换色。无法强制位置的合成器只验证可观测的内容尺寸和模式，记录限制。脚本不得沿用 Windows 的 HWND、盘符或 .exe。
- [ ] `SceneGraph.InteractiveEditor` 打开 OriginGame，验证场景和 UI 同屏、中文图集更新、面板拖拽和停靠、修改、撤销重做、保存重开、Play/Stop、焦点切换、取消关闭和最终退出。故意触发保存失败并确认作者文档仍可编辑。至少在两种有效缩放下核对字体、边界裁剪、拾取和恢复光标。
- [ ] 另用固定步长和相同输入序列比较 Game Recipe 与 PIE 源映射，记录每步 PressCount、门方向和变换。覆盖按住、释放、半途反向及同一步两次有效按下相互抵消。实窗对照 E 与 FaceSouth 的可见结果，不能按两个进程的墙钟时间推断步内一致性。
- [ ] 执行 `check_group PanguSceneEditorFrontendTests 'DoorParity[.]'`，再单跑所有权反例和下面三项并逐名检查。提交 `test: 验证 Wayland 游戏与场景编辑器实窗流程`。

```bash
ctest --preset linux-full -j 1 --no-tests=error -V -R '^SceneGraph[.]InteractiveEditorProcessOwnership$'
ctest --preset linux-full -j 1 --no-tests=error -V -R '^(Window[.]GameAcceptance|Renderer[.]DesktopFrame)$'
cmake -P Tests/SceneGraph/InteractiveEditor.cmake
```

## 任务 14　真机补验、回归与归档

**文件**　更新本计划、[窗口测试](../../../Tests/Window/README.md)、[渲染验收](../../../Tests/Renderer/README.md)、[场景验收](../../../Tests/SceneGraph/README.md)、[平台现状](../../../wiki/foundation/platform.md)、[Window](../../../wiki/runtime/window.md)、[Input](../../../wiki/runtime/input.md)、[Rendering](../../../wiki/runtime/rendering.md)、[ADR-0028](../../../wiki/decisions/0028-desktop-window-routing.md) 与 `Source/ThirdParty/WaylandWindow/README.md`。只写实际完成的支持范围。

Ubuntu 和 Windows 的 Release / Editor Modular 首轮全量、双模式部署与定向复验按提交分别记录。Ubuntu Game 专项使用以下命令串行切换链接模式，结束后恢复 Editor Modular 配置。

```bash
for mode in Modular Monolithic; do
    cmake --preset linux-tests -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE="$mode" -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON || break
    cmake --build --preset linux-full || break
    ctest --preset linux -j 1 --no-tests=error --output-on-failure \
        -R '^Renderer[.](DesktopFrame|DesktopTriangle|ProjectShaders|ScenePresentation)$' || break
done
```

### 验收汇总

| 验收项目 | 结论与证据 |
| --- | --- |
| Game 与 Editor | [嵌套 Sway](#真机定向补验)与[原生 GNOME](#原生-gnome-桌面与生命周期专项)均验证了 Modular、Monolithic Game 和 Modular Editor。编辑、保存失败后继续编辑、重开及 Play/Stop 通过，独立 Game 与 PIE 的开门结果一致。 |
| 中文与剪贴板 | [GNOME / IBus 人工输入](#ubuntu-实体键鼠与人工输入法验收)的提交和取消通过。[Fcitx5 候选窗](#sway-候选窗复验)在 Sway 1.10.1 通过，1.9 未显示。另已验证[组合期间 Ctrl+S 隔离和 GTK3 跨进程 UTF-8 往返](#输入法剪贴板与最小化)。 |
| 缩放与指针 | [嵌套 Sway](#真机定向补验)在 1.0× 与 1.25× 验证裁剪、命中及光标恢复。[原生 GNOME](#ubuntu-实体键鼠与人工输入法验收)验证实体键鼠、相对运动与 Esc 解锁。 |
| 标准手柄 | [部分通过](#ubuntu-实体手柄补验)。普通拔插、A 键控制及 PIE 焦点隔离通过。持续按住 RT 热重连出现一次误触发。 |
| 生命周期 | 普通失焦继续推进，取消关闭通过。`979c787`、`b79f140` 修复呈现阻塞及短时隐藏积时。[GNOME 双模式复验](#wayland-呈现阻塞修复复验)确认最小化期间已分派挂起事件，恢复后继续呈现。 |
| Vulkan | [受控设备重建、主动表面重挂和真实次优呈现恢复](#ubuntu-vulkan-设备重建与表面重挂)通过。独立恢复宿主的[脚本复验](#改为手动脚本后的复验)覆盖编辑态 1 次和 PIE 50 次重建，验证层零错误。原生异常恢复待验。 |
| 双模式与无窗口隔离 | [Ubuntu 定向补验](#真机定向补验)中两种 Game 模式的 Renderer 实窗各 4/4，独立项目和无窗口隔离通过。[首轮部署验证](#第三阶段验收结果)中 Ubuntu RuntimeDeployment、Windows ModeMatrix 和 ModeSwitch 通过。 |

**全量与复验**　`21fc526` [首轮全量](#第三阶段验收结果)中 Ubuntu 为 637/646，Windows 为 646/648，两端均零跳过。Ubuntu 的 `BenchmarkIsolation` 和 Windows 的两项失败均已定向复验通过，Ubuntu 其余八项产品失败也已在[后续轮次](#真机定向补验)逐项通过。各轮结果独立保留，合入版本没有单轮全量通过记录。

**当前入口**　自 `7f3ad52` 起，`Window.GameAcceptance` 和 `SceneGraph.InteractiveEditorProcessOwnership` 仍由 CTest 执行。编辑器交互和 Wayland GPU 恢复改为[独立 CMake 脚本](#改为手动脚本后的复验)。历史记录中的交互 CTest 名称仅适用于当时的版本。

### 遗留问题与补验条件

1. **手柄按住重连未通过。** [现场记录](#原生-gnome-采样与重连)显示，持续按住 RT 时，重连初值为 0，约 4.76 秒后上报 255 并触发一次 Fire。现有采样无法区分延迟上报与新按下，原因未定。换另一型号做对照，分别验证按住接回不触发、释放再按触发一次、空手接回后首次按下立即生效。另补测摇杆死区边界、模拟扳机迟滞和跨平台厂商覆盖。
2. **Vulkan 原生异常恢复未验收。** 本阶段未捕获 `VK_ERROR_DEVICE_LOST`、`VK_ERROR_SURFACE_LOST_KHR` 或 `VK_ERROR_OUT_OF_DATE_KHR`。后续按实际返回值分别记录恢复路径、首个有效画面、编辑与 PIE 状态及验证层诊断。受控重建和 `VK_SUBOPTIMAL_KHR` 的结果仅覆盖各自路径。

2026-12-24 收尾时，手柄按住重连仍未通过，Vulkan 原生异常恢复仍未验收。经用户确认，归档上述结论后清理本计划的 SDD 临时目录。下文的临时目录路径仅用于追溯历史。清理前已核对 Ubuntu 构建根下的 `Tests/Engine/Testing/gamepad-c27250a/pad.log` 和 `Tests/SceneGraph.WaylandRecovery/Gpu/`，两处证据均保留。后续按上述条件重新取证。

### 第三阶段验收结果

以下保留各历史轮次的环境、结果与当时的待验范围。后续结果见[真机定向补验](#真机定向补验)。

2026-12-22 在干净编译基线 `21fc526`（tree `10aa50741d9e95c05e12a01cf1e87cffe361afea`）执行。远端 `main` 为 `9598813`，与 `c383b66` 的 tree 相同。Ubuntu 真机使用 `/home/moozen/WindowsGit/PanguEngine` 与 ext4 BuildRoot，Clang 23.1.0 / libc++、CMake 4.4.2。Windows 使用本地 NTFS BuildRoot、Clang 23.1.5、CMake 4.4.3。两平台测试图均为 Release、Editor、Modular、Shader 检查 ON，项目使用严格 Git 版本锁。

| 验收轮次 | 配置、编译与链接 | 运行结果 |
| --- | --- | --- |
| Ubuntu `cmake --workflow --preset linux-full` | Editor Modular 配置、构建和链接成功，注册 646 项 | 637/646，失败 9，跳过 0，耗时 7705.72 秒。8 项涉及呈现或宿主观察，另有 `TestInfrastructure.BenchmarkIsolation` 的夹具源路径失败。 |
| Ubuntu Game Modular | Game Release、Shader ON 重新配置、编译与链接成功 | 4 项均已运行，0/4，跳过 0，耗时 890.48 秒。首帧及三角形包在私有 D-Bus 的隔离复验均返回 Pangu Renderer `kOpen`/`kNoDevice`（261）。 |
| Ubuntu Game Monolithic | Game Release、Shader ON 重新配置、编译与链接成功 | 4 项均已运行，0/4，跳过 0，耗时 852.13 秒。首帧及三角形包在私有 D-Bus 的隔离复验均返回 Pangu Renderer `kOpen`/`kNoDevice`（261）。 |
| Ubuntu RuntimeDeployment | Linux Release 的 App、Unrelated 构建成功，增量构建检查通过 | 脚本退出 0，运行库部署、搬移与 ELF 动态表断言通过。 |
| Windows `cmake --workflow --preset windows-full` | Editor Modular 配置、构建和链接成功，注册 648 项 | 646/648，失败 2，跳过 0，耗时 3559.49 秒。失败为 `Renderer.SceneAssetDeployment` 与 `SceneGraph.InteractiveEditor`，同名续验另记。 |
| Windows Game Release ModeMatrix | Modular、Monolithic `PanguEngineTargets` 配置和构建成功 | 脚本退出 0，约 235 秒，严格锁通过。 |
| Windows Game Release ModeSwitch | 复用同轮两套生产根，完成消费图模式切换和链接 | 脚本退出 0，约 71 秒，严格锁通过。 |

Ubuntu Game 在各模式重新配置 `linux-tests`，重新构建 `linux-full`，筛选 `Renderer.DesktopFrame`、`Renderer.DesktopTriangle`、`Renderer.ProjectShaders` 和 `Renderer.ScenePresentation`。Modular 测试图注册 646 项，Monolithic 注册 650 项，各模式实际选中全部四项。缓存随后恢复为 Release、Editor、Modular、Shader 检查 ON、版本锁覆盖 OFF。各轮日志独立。

Ubuntu `seat0` 当时只有 GDM X11 greeter，未发现 `moozen` 的实际 Wayland 桌面 socket。实窗使用独立 Mutter 46（1280×720@60，xdg-shell v6），观察器另建私有嵌套 Sway 1.9（xdg-shell v2）。Intel `renderD128` 拒绝访问，GTX 1050 Ti（580.196.07）的五个队列族均报告对当前 Wayland 表面不支持呈现。Khronos Validation 1.4.363 可用。llvmpipe 上的 Vulkan SDK 样例在虚拟表面完成 15 帧，未见验证层诊断，指定无效 Wayland socket 后立即被拒。该设备诊断与 Pangu 产品的实际运行分列。

| 实窗与外设 | 已取得证据 | 待验 |
| --- | --- | --- |
| Game 与 Editor | Ubuntu 原生 Window 3/3 通过，固定步长 `DoorParity` 与 `SceneGraph.OriginGameDoor` 通过。两个 Game 配置包的六次隔离观察、独立 OriginGame 及两个比例的 Editor 复验均到达 Vulkan Open，返回 `kNoDevice`（261）。 | 两种 Game 包和 Modular Editor 的产品首帧、交互、正常退出及真实 Game 与 PIE 门轨迹。 |
| 中文与剪贴板 | 私有 Sway 中两受控 GTK 进程完成 UTF-8 双向复制，观察器拒绝向失焦窗口注入。虚拟输入用 wtype，与真实输入法分列。 | Pangu Editor 真实中文预编辑、候选定位、提交、可见选区、快捷键隔离及跨应用剪贴板。 |
| 缩放与指针 | 私有输出比例 1.0 时为 420×300 逻辑窗口和 420×300 截图，1.25 时为 300×231 和 375×288。隐藏窗口截图被拒，恢复后按同一窗口身份继续。 | Pangu 产品的字体、裁剪、视口、命中、相对约束与 Escape 恢复。当前虚拟席位无物理指针。 |
| 标准手柄 | 无 `ID_INPUT_JOYSTICK=1` 设备，当前用户无 `/dev/input/event*` 访问。合成输入与固定步长用例单独记录。 | Ubuntu 物理手柄厂商、型号、双摇杆、扳机、死区、迟滞、断连、按住重连与 PIE 焦点。 |
| 生命周期 | Sway scratchpad 隐藏、失焦与恢复已在私有 GTK 夹具复验。Mutter 宣告 xdg-shell v6，嵌套 Sway v2。 | 产品失焦时继续推进、真实 suspended 暂停与恢复、确认框取消。 |
| Vulkan | `VulkanOverlayPresent` 五项故障注入与 `Renderer.VulkanAdapterSymbols` 通过，覆盖图集发布、退役及设备丢失。SDK 样例的虚拟输出验证见上文。 | 产品图集局部更新、resize、表面重挂与设备恢复的实际画面和验证层输出。 |

- Ubuntu Full 的 `Window.IndependentProject` 在编译、链接与部署后通过四项无窗口依赖反例。Headless Game、Headless Editor 均搬移运行并输出 `context-closed`，Cook、Input、ECS 依赖检查通过。两种链接模式的默认、配置共四个 Game 包均到达 Vulkan Open，返回 261。`Renderer.Headless` 和 `Renderer.SceneAssetDeployment` 同一轮分别通过。
- Ubuntu Full 的八项产品失败为 `Window.GameAcceptance`、`Window.IndependentProject`、`SceneGraph.ProjectScene`、`SceneGraph.InteractiveEditor` 及上述四个 Renderer 实窗用例。首轮部分观察在 SSH 环境下前台或取样超时。用同一批产物另开私有 D-Bus，复验两种 Game 配置的六次启动、独立 OriginGame、两档 Editor、两种 Game 图的首帧和三角形，均到达 Vulkan Open 并返回 261。每轮保留各自产物和进程日志。
- Windows Full 的 Window 14/14、DesktopHost 46/46、Renderer 69/70、SceneEditor 与 SceneGraph 85/86。`Window.GameAcceptance` 两种包均实际呈现和正常退出，指针捕获走后台拒绝路径。`Renderer.SceneAssetDeployment` 首轮缺少预期的标准输出。直接运行同一部署包三次均捕获到标记。在 `21fc526` 上正式定向复跑，1/1 通过，零跳过，278.62 秒。
- Windows ModeMatrix 和 ModeSwitch 初始化验收目录前，`Helpers.cmake:13` 的 `file(REAL_PATH)` 给出路径尚不存在的 CMake author warning，两项脚本最终均退出 0。Windows `lld-link` 在链接 SDK 的 XInput 导入库时仍提示 `skipping imported DllMain symbol [importeddllmain]`。
- `088fb6c` 修正 DoorParity 在最小 Engine 夹具内定位生产门逻辑的路径。`52cdb77` 修正 Windows 实窗观察器的搜索替换，避免投递 Ctrl+A 额外生成普通字符。原、候选观察器在同一正式包的窄对照分别为 0/2 和 2/2，独立完整候选流程通过。干净 `52cdb77`（tree `60aed4098a7804ffd193cf2ef20322cddd57c08b`）正式复验 Ubuntu DoorParity 与 BenchmarkIsolation 为 2/2，耗时 136.21 秒。Windows InteractiveEditor 为 1/1，耗时 630.81 秒，在 AMD Radeon RX 580 2048SP（驱动 31.0.12029.10015）的 144 DPI 桌面覆盖实际画面、编辑、停靠、纹理恢复、重开、PIE 与独立 Game 门轨迹。两个修复轮次均零跳过。
- 整体评审修复在 `3327896`（tree `9a388814e8fa9d6b739af327497c4a694c163647`）定向验证。Ubuntu 的 Wayland Window、DesktopHost 和观察器共 33/33，Windows DesktopHost 为 46/46，均零跳过。回归覆盖浮动尺寸恢复和 seat 键盘能力移除时取消活动重复。观察器的合成正反例核对可见失焦继续推进、原生挂起和恢复的证据判定，以及新帧像素识别。Ubuntu `Window.GameAcceptance` 严格锁定该提交，两个链接模式和两套配置全部编译、链接及部署。八次启动均在实际呈现前返回 Pangu Renderer `kOpen`/`kNoDevice`（261），CTest 0/1，失败 1、跳过 0，645.28 秒。嵌套 Sway 公布 xdg-shell v2，当时原生挂起与恢复待 v6 组合器验收。该轮结束时，Ubuntu 产品实窗、真实桌面和外设验证仍待完成，阶段保持开放。后续实窗结果见[真机定向补验](#真机定向补验)。本轮日志在 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/final-fixes/` 和 `Tests/WA`。

Ubuntu 日志位于 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/task-14/`，实窗子进程另有 `Tests/WA/Observe`、`Tests/IE/Observe`。Windows 回归日志和续验记录保存在本计划临时目录 `task-14-evidence/`，链接模式专项各自保留 `Build/Windows/Tests/ModuleLinkModeMatrix`、`Build/Windows/Tests/ModuleLinkModeSwitch` 的命令日志。后续合并时核对基线与已测 tree，文档归档提交与产品编译基线分别记录。

### 真机定向补验

2026-12-22 在 `moozen-ubuntu` 接入 Dell E2016HV（DP-1，1600×900，约 60 Hz），按[解锁指南](../../misc/unlock-ubuntu-screen.md)解锁已锁定的 GNOME Wayland 会话，补验后复锁。原生 GNOME 的 `wayland-0` 公布 xdg-shell v6，检测到 Intel HD 630 与 GTX 1050 Ti 支持向该会话的实际 Wayland Surface 呈现。正式场景与窗口观察器从 GNOME 启动私有嵌套 Sway（xdg-shell v2），独立使用窗口树、截图和虚拟输入。原生会话上的 GPU 诊断、窗口测试与遮挡探针单列记录。

旧产品 `21fc526` 的 Editor 在原生 GNOME 与私有 Sway 诊断中复现 SIGSEGV。堆栈指向 Overlay 的 Vulkan 管线绑定，NVIDIA 验证层另报告 `UNASSIGNED-non-acquired-swapchain-image-used`，见 `editor-bt.log`、`editor-nvidia.log`。`02ed3c3` 修复 Overlay 独立启动时的静态采样器布局和交换链图像取用顺序，`4cc985f` 将布局配置限定到 Linux。旧 Modular WindowGame 夹具在首次查询 `SceneRenderable` 时 SIGABRT，见 `window-bt.log`。`53e19dd` 在夹具绑定 World 时显式注册该组件。

观察器修复 `7e7c2fe` 处理运行中日志缓冲、虚拟键盘键码与焦点、关闭确认和相对指针拖靠。`9773948` 加入实窗失焦、锁释放、恢复和失焦后中止逐键输入的反例。`c0b8e39` 修正 Game 场景两侧预期色，保留旧帧及背景污染的反例。观察器核对 PID、App ID、焦点、窗口几何和截图归属，将输入限于测试创建的私有席位。

Linux 使用共享挂载源码与 ext4 BuildRoot。各轮按所列提交完成正式 Release 构建、链接与 CTest 执行，Shader 检查为 ON，严格 Git 版本锁以 `PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF` 执行。正式 XML 各轮均为零失败、零跳过。

| 提交 | 宿主与测试图 | 定向结果 | 证据 |
| --- | --- | --- | --- |
| `bdbf2fe` | Ubuntu，Editor Modular，原生 GNOME | Wayland 原生窗口 3/3 | `native.xml` |
| `bdbf2fe` | Ubuntu，Editor Modular，嵌套 Sway | `Renderer.DesktopFrame` 1/1 | `frame.xml` |
| `bdbf2fe` | Ubuntu，Editor Modular，嵌套 Sway | `Renderer.DesktopTriangle`、`Renderer.ProjectShaders`、`Renderer.ScenePresentation` 3/3 | `render.xml` |
| `53e19dd` | Ubuntu，Editor Modular，嵌套 Sway | `SceneGraph.ProjectScene` 1/1 | `project.xml` |
| `53e19dd` | Ubuntu，Editor Modular，嵌套 Sway | `Window.IndependentProject` 1/1，含双模式部署及无窗口隔离 | `independent.xml` |
| `c0b8e39` | Ubuntu，Editor Modular，嵌套 Sway | `Window.GameAcceptance` 1/1，内部运行两种 Game 包 | `game.xml` |
| `c0b8e39` | Ubuntu，Editor Modular，嵌套 Sway | `SceneGraph.InteractiveEditor` 1/1 | `editor.xml` |
| `c0b8e39` | Ubuntu，Editor Modular，嵌套 Sway | 上述四项 Renderer 实窗 4/4 | `final-render.xml` |
| `c0b8e39` | Ubuntu，Game Modular，嵌套 Sway | 同名四项 Renderer 实窗 4/4 | `Modular.xml` |
| `c0b8e39` | Ubuntu，Game Monolithic，嵌套 Sway | 同名四项 Renderer 实窗 4/4 | `Monolithic.xml` |
| `c0b8e39` | Ubuntu，恢复 Release、Editor Modular、Shader ON、local override OFF 后 | DesktopHost 55 项、Renderer 52 项、SceneEditor Frontend 41 项和编辑器观察器所有权 1 项，定向 149/149 | `restored.cache`、`restored-tests.log` |
| `c0b8e39` | Windows，Editor Modular 测试图 | Renderer 定向 59/59 | `windows-renderer-build.log`、`windows-renderer-test.log` |

Game 图按任务 14 命令串行切换和重建。Editor 图由 `ctest --preset linux-full -j 1 --no-tests=error` 按表内用例筛选，Game 双模式使用 `--preset linux`。首轮 Ubuntu 的八项产品失败均已在独立补验轮次通过，首轮全量仍为 637/646。Windows 保留原全量结果。本轮未重跑全量。本轮产品基线 `c0b8e39` 的 tree 为 `1b07877a6c120426b0899d144ed906542fad5b7f`。

| 验收范围 | 本轮证据及限制 |
| --- | --- |
| 可见画面与编辑 | 私有 Sway 采集启动后的 Game 和 Editor 可见画面。两种 Game 包覆盖尺寸调整、全屏、恢复与材质换色。Editor 覆盖场景与 UI 同屏、面板拖靠、编辑、保存重开及 Play/Stop，按画面对照 E 键的 Game 和 PIE 门位。固定步长证据沿用首轮记录。 |
| 缩放与指针 | 私有 Sway 的 1.0× 和 1.25× 验证窗口几何、中文字体裁剪、指针命中、捕获，以及 Escape 与失焦后的光标恢复。实体键鼠交互待验。 |
| 中文与手柄 | 私有虚拟键盘验证中文字形更新与裁剪，以及失焦时停止逐键派发。Pangu 上的真实中文 IME 组合、候选框、提交、可观察选区、快捷键隔离及跨应用剪贴板仍待验。未连接实体手柄，FaceSouth、轴状态、热插拔和 PIE 焦点待验。 |
| 生命周期 | 私有 Sway 验证普通失焦继续推进、重新显示后的新帧、取消关闭和正常退出。Sway v2 的原生挂起未验。原生 GNOME v6 的临时 Modular 修复副本失焦后继续推进 9 步，遮挡期间两次采样均为 130 步、129 次呈现。解除遮挡后才处理 `suspended` 与恢复，两事件间 0 步、0 帧，随后增加 119 步、118 帧，见 `occlusion.tFCABU/events`。真实最小化与恢复仍待验。 |
| Vulkan | GTX 1050 Ti 显式加载 Khronos Validation，私有 Sway 中正式空场景 Overlay 可见，窗口从 1120×720 调整至 1024×640 后继续呈现并正常退出，日志零 `Validation Error`。图集与设备故障路径另有注入证据，真实设备丢失与表面重挂待验。 |

Ubuntu 原始证据在 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/monitor-bdbf2fe/`，目录名称沿用起始提交，内部各轮按上表归属。验证层原始日志为 `validation.mEJDXc/evidence/editor.log`。计划临时目录的 `monitor-evidence/` 与 `monitor-evidence/official/` 保留 XML、日志和截图，`monitor-*-report.md` 记录各修复及反例。此前无呈现设备、崩溃及观察器失败记录继续保留。

### 真机补验续记

2026-12-22 在 `moozen-ubuntu` 以原生 GNOME Wayland 会话承载隔离窗口。上一轮正式部署为 `c0b8e39`，本轮以 `80abcca` 为起点，中文预编辑修复为 `390dcbc`（tree `024c7a4de2f4170366b8ebc9961cc9a9c5203513`）。本轮输入均合成到已确认归属的隔离窗口。输入法数据、D-Bus 与剪贴板检查使用私有会话，宿主输入法配置及用户剪贴板未触及，宿主桌面结束后复锁。

#### 正式构建与 CTest

Ubuntu 使用共享挂载源码和 ext4 BuildRoot，测试图为 Release、Editor Modular、Shader 检查 ON。修复后正式重建、链接并部署。

| `390dcbc` 运行范围 | 结果 | 证据 |
| --- | --- | --- |
| `ctest --preset linux-full` 定向筛选 DesktopHost、Window 原生与合成用例、SceneEditor Frontend 及编辑器观察器所有权 | 115/115，失败 0，跳过 0 | `targeted.xml`、`targeted.log` |
| `ctest --preset linux-full -j 1 --no-tests=error -R '^SceneGraph[.]InteractiveEditor$'`，私有 Sway，严格 Git 版本锁（local override OFF） | 1/1，失败 0，跳过 0，711.43 秒 | `interactive.xml` |

修复前的 WaylandText 定向回归预期失败，修复后 5/5，静态检查记录见 `ime-report.md`。该轮与上表独立记账，上一轮定向与首轮全量结果沿用各自计数。

#### 输入法、剪贴板与最小化

- **GNOME Shell 46 / IBus libpinyin**　私有 Sway 与 Xwayland 承载嵌套 Mutter 输出，PanguEditor 以原生 Wayland 客户端连接其中的 GNOME。修复前，`gnome-v_toegvu` 中收到“中文”的混合偏移 `(6,2)` 后仍显示旧预编辑“中巍峨”。`gnome-3_vfvrs6` 先在临时部署副本中以替换一份 `libPanguWindow.so` 的方式确认修复。随后从正式部署启动隔离项目副本，`/proc` 映射确认加载 `Tests/IE/E/Bin/libPanguWindow.so`，无需替换库。正式复验 `gnome-jgr237xf` 的截图显示中文预编辑及跟随文本光标定位的候选窗，协议记录 `set_cursor_rectangle` 的横坐标依次为 11、33、66。空格提交“中文”，数字 2 选中并提交第二项“中文名”，各有一次 `commit_string`。Esc 清除随后输入 `ni` 的预编辑，已提交文本保留为“中文中文名”。
- **Sway 1.9 / Fcitx5 拼音**　`ime-ey_0p0qf` 和 `ime-959x4gm5` 覆盖 1.0× 与 1.25× 的 `zhong wen` 预编辑、可见选区 0..9 及一次“中文”提交。全屏截图与 GTK 对照均未观察到候选窗，Sway 候选窗仍待确认。临时替换库曾在 `ime-tuk488ye` 验证组合时的快捷键。正式部署的 `ime-ikmsvnbg` 复验可见预编辑选区，且在修改过的项目副本中，组合期间 Ctrl+S 未写盘，Esc 清除组合后点击保存才写入 0.18。该试验的快捷键范围为 Ctrl+S 与 Esc。
- **GTK3 与 PanguEditor 剪贴板**　正式部署的 `ime-otkxn490` 中，真实 GTK3 进程发布“盘古中文-42”，Editor 以 Ctrl+V 接收并追加 `x`，再经 Ctrl+A 和 Ctrl+C 回传。GTK3 收到“盘古中文-42x”，项目场景文件未变。该轮与 Fcitx 快捷键复验均退出 0，私有会话留有 FUSE 和总线关闭诊断。
- **原生 GNOME xdg-shell v6 最小化**　使用上一轮 `c0b8e39` 正式部署的 Modular PanguGame WindowGame 夹具。GDB 仅在该测试进程发起 `libdecor_frame_set_minimized`，协议捕获到 `xdg_toplevel.set_minimized`。窗口观察工具按同一 PID 与窗口 ID 核对在屏、隐藏、激活恢复。`native-min.ilYRmt` 两次隐藏期采样相隔 6 秒，均为 195 步、194 次呈现且 `suspended` 计数为 0。恢复后才处理 `suspended` 与恢复，两事件之间 0 步、0 帧，随后增加 139 步、138 次呈现，未见连续补步。`native-min.qDg7Zr` 的窗口可见性同样变化，整轮未见 `suspended` 或恢复事件。因此证据只覆盖程序发起的系统最小化、可见性和所采计数，挂起通知的及时性与稳定性仍待验，隐藏期也无法排除 Vulkan WSI 等待。

Ubuntu 原始证据在 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/acceptance-80abcca/`，XML、协议日志、截图和观察采样副本在本计划临时目录的 `acceptance/`。原生最小化使用窗口可见性、协议和计数观测。该轮结束时，实体键鼠、手柄、人工 IME 输入、真实 GPU 丢失和异常表面重挂仍待验。

### 原生 GNOME 桌面与生命周期专项

2026-12-22，Ubuntu 真机 `moozen-ubuntu`，DP-1 1600×900，GNOME Shell / Mutter 46，xdg-shell v6。Game 和 Editor 直接连接登录会话的 `wayland-0`。按 `7a069df` 的[验收分层](../../../Tests/README.md#ubuntu-wayland-验收方法)复用已部署包，未经过嵌套合成器，未重跑全量 CTest。

**桌面功能通过，最小化期间及时处理挂起事件未通过。** `cua-driver` 的单窗口捕获无法确认像素归属，前台输入超时。本轮经授权改用整屏观察，以 PID、窗口 ID、可见性、焦点和 Wayland 日志核对目标，用临时 Mutter 输入会话发送合成键鼠事件。项目、场景和布局均用隔离副本。结束后已关闭测试进程、撤销临时亮屏并恢复锁屏。

| 正式部署及证据目录 | 原生桌面观察 |
| --- | --- |
| `c0b8e39` WindowGame Modular，`Modular-hi52ol2e` | 内容区 960×540 → 全屏 1600×900 → 窗口化 960×540 → 800×600。桌面采样从黑底红橙变为黑底蓝绿，再回到红橙。捕获、释放、相对与绝对模式均有成功回执，退出码 0。 |
| `c0b8e39` WindowGame Monolithic，`Monolithic-0oq4jve1` | 同一尺寸序列、两组配色和指针请求均通过。两种包都拒绝了全屏及切换中的改尺寸请求，均有原生约束建立与销毁记录、退出回执和关闭标记。 |
| `390dcbc` OriginGame 独立 Game 和 Modular Editor，`Editor-w3pl3wbd` | 显式打开 `Scenes/origin.scene.json`。撤销后保存未改变原文件，重做后写入 0.18。模拟目录不可写时报告保存失败，保留磁盘值，恢复写入后可继续编辑并保存 0.14。取消关闭、Hierarchy 与 Inspector 同组停靠、重开后的布局和门位置均已核对。独立 Game、编辑器及重开进程均正常退出。 |
| 同一 Editor，`Editor-v0l6raat` | 内容区 1120×720 → 最大化 1534×831 → 1120×720。最小化期间两次采样主表面缓冲附加次数均为 424，恢复后增至 528，能继续编辑并保存。 |

独立 Game 与 PIE 按 E 后，门左边缘在视口中的归一化位置分别从 0.5444 移至 0.6208、从 0.3906 移至 0.4661。固定墙位置各自不变。扣除作者场景初始位置差后，关门与开门画面均匹配。Escape 和原生失焦分别释放 PIE 指针锁，原窗口重新获焦，Stop 后恢复编辑位置。此前一次探针错用了默认图形示例，另一次停靠后仍按旧视口取色，两次超时不计入通过证据。复验明确指定场景并按停靠后的视口核对四种材质色和门位置。

#### 最小化通知延迟

用 Super+H 发起系统最小化，核对同一 PID 与窗口 ID 的 `minimized`、`visible` 和 `focused`，再激活该窗口。无调试器的两种 Game 包在普通可见失焦期间各继续推进 84 步、增加 84 次呈现请求。最小化后相隔约 3.3 秒的采样中，Modular 均为 516 步、515 次呈现请求，Monolithic 均为 478 步、477 次呈现请求。两者均在恢复后显示新材质，未观察到连续补步。

- **主线程采样**　两种包的 GDB 独立复验均在隐藏期间捕获到 `queuePresentImpl → libnvidia-eglcore.so.580.196.07 → wl_display_dispatch_queue → poll(timeout=-1)`。主线程仍在 Vulkan WSI 呈现调用内。
- **协议时序**　另用 strace 对测试进程的 Wayland 连接记录 `recvmsg` 和 `poll`，按对象 ID 与事件长度解析 `xdg_toplevel.configure`。在请求恢复窗口前，Modular 已提前约 3.39 秒、Monolithic 已提前约 4.42 秒读到状态值 9（`suspended`）。两者在恢复后先记录一次呈现返回，随后才分派挂起和恢复，两事件间没有模拟步或呈现。
- **判定**　计数停止有主线程阻塞的直接证据，无法据此认定是引擎及时进入了暂停状态。后续应验证在仍处于最小化状态时能分派挂起事件，并保持恢复后不补时。实体外设、其他桌面缩放倍率、真实设备丢失和异常表面重挂不在本轮结论内。

原始证据在 Ubuntu 的 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/native-7a069df/`。普通采样见 `Life-Modular-control-i57rv38h`、`Life-Monolithic-control-kvcg5c7u`，调用栈见 `Life-Modular-trace-38uisk36`、`Life-Monolithic-trace-sld5r6iw`，收包和分派对照见 `Wire-Modular-cv4xzz_c`、`Wire-Monolithic-762t8ati` 和 `dispatch-times`。

### Wayland 呈现阻塞修复复验

2026-12-22，Ubuntu 真机，GNOME Shell / Mutter 46、xdg-shell v6、GTX 1050 Ti。对照上节的失败记录，修复后两种包都在窗口仍处于最小化状态时分派了 `suspended`，无需先恢复窗口。此结论限于本轮设备与会话。

#### 修复和回归

- `979c787` 让 Window 随内容提交申请 `wl_surface.frame` 回调。回调未到时，Game 和 Editor 在模拟与绘制之前执行有界等待，继续处理窗口和输入事件。Renderer 在重复请求取图前检查等待状态。旧实现的回归用例在没有回调时执行了两次提交，修复后只执行一次。早期探针把等待放在模拟之后，曾导致相邻两次呈现之间推进多步，该方案已弃用。
- 这一版在 Ubuntu 的定向测试为 167/167，Windows 为 149/149。独立部署的 `Window.GameAcceptance`、`SceneGraph.InteractiveEditor`、`Renderer.DesktopFrame` 各 1/1。在短暂隐藏且未收到 `suspended` 的情况下，GDB 观察到恢复后传给 `GameEntry::AdvanceInput` 的首个时间差仍有 868.1 毫秒。单看模拟步数无法发现这段积时。
- `b79f140` 在窗口已离开全部输出、仍在等帧时丢弃相应的等待时间。初次映射、仅离开部分输出及普通失焦均不触发这一处理。输出变化不生成挂起事件，真实暂停和输入取消仍由原生窗口状态驱动。

| 最终代码 `b79f140` | 验收结果 |
| --- | --- |
| Ubuntu Release / Editor Modular | Window、原生窗口、DesktopHost、Renderer、SceneEditor Frontend 定向 168/168 |
| Windows | PanguEditor 构建成功，DesktopHost、Renderer、SceneEditor Frontend 定向 149/149 |
| Ubuntu 私有嵌套 Sway，按版本锁重新构建 | `Window.GameAcceptance`、`SceneGraph.InteractiveEditor`、`Renderer.DesktopFrame` 各 1/1，零跳过。Sway v2 不提供原生挂起证据 |

两轮均为定向复验，未重跑全量。Clang 格式检查通过，Ubuntu 使用实际编译数据库运行 clang-tidy，保留未改动位置的既有提示。Windows 仍有 XInput 链接提醒。

#### 原生 GNOME 最小化

两种正式部署包直连登录桌面。用 Super+H 请求最小化，按 PID、窗口 ID、可见性和焦点确认状态。下表分别列出 strace 跟踪、无调试器对照和短时隐藏 GDB 采样。跟踪轮从 Wayland 套接字读到带状态值 9 的完整 `configure` 算起，终点取应用写出 `window-suspended` 标记的时刻。该间隔包含跟踪开销，不能用作调度上限。

| 观测 | Modular | Monolithic |
| --- | ---: | ---: |
| 收包至挂起标记 | 4.543 ms | 12.779 ms |
| 挂起标记早于恢复请求 | 4.175 s | 4.245 s |
| 隐藏采样期间最长的单次 Wayland poll | 16.585 ms | 16.530 ms |
| 无调试器，普通可见失焦约 1.4 秒内的模拟步增量 | 82 | 84 |
| 无调试器，隐藏期间保持不变的模拟步数 / 呈现请求数 | 543 / 543 | 527 / 527 |
| 短时隐藏未收到挂起事件，恢复首步时间差 | 2.471 ms | 22.648 ms |

本轮 GNOME 在最小化操作约 3 秒后才发来挂起配置。上表的毫秒数只反映读入后的处理。两种包的独立 GDB 采样均显示主线程位于 `DesktopGame::Frames → Window::Wait → WindowState::Dispatch → libdecor → poll(timeout=16)`。恢复后画面从红橙切换成蓝绿，未观察到连续补步，正常退出。Editor 在最小化期间响应 `configure` 并发送 `ack_configure`，两次采样主表面缓冲附加次数均为 465，恢复后升至 550，继续编辑并保存成功。

Ubuntu 日志根为 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/pacing-4cf73f3/`。第一轮的短时积时记录在 `Delta-Modular-blzacs1r`。最终提交的正式 CTest 及原生证据在 `final/` 下，`timings.txt`、`Wire-*`、`Life-*`、`Control-*`、`Delta-*` 和 `Editor-7qx03azu` 分别保存协议时序、收包、调用栈、对照、首步时间差和编辑器记录。一次前台探针因键盘焦点尚未返回而停止，重试同时确认窗口焦点和键盘进入后再操作。测试结束后恢复原锁屏状态。

### Sway 候选窗复验

2026-12-23，Ubuntu 24.04 真机，GNOME Wayland 承载私有嵌套 Sway，Fcitx 5.1.7 拼音，合成按键。沿用 `b79f140` 部署做对照，系统 Sway 1.9 能预编辑和提交，但没有候选弹窗。使用独立的 Sway 1.10.1 / wlroots 0.18.2 后，输入法收到 `text_input_rectangle`，截图出现候选窗。两个环境加载的 Pangu Window 库哈希一致。保留 1.9 的失败记录，未修改系统包、登录桌面输入法或引擎实现。

`c1bb488` 将[可选候选窗验收](../../../Tests/SceneGraph/README.md#fcitx-5-拼音候选窗)纳入 `SceneGraph.InteractiveEditor`。开启 `PANGU_WAYLAND_FCITX5=1`，在严格版本锁下重新构建 Editor 和独立 Game。正式实窗用例 1/1 通过，耗时 596.11 秒。独立的 `SceneGraph.InteractiveEditorProcessOwnership` 1/1 通过，含 22 个 Python 检查，覆盖预编辑高亮、空白面板和旧光标位置等反例。两轮均零跳过，未重跑全量。

窗口逻辑尺寸为 1024×640。1.0× 和 1.25× 对应的 Vulkan 交换链分别为 1024×640 和 1280×800。输入 `zhongwen` 后候选窗在光标下方出现，空格仅提交一次“中文”。再输入 `ni`，候选窗随逻辑横坐标从 11 移至 33。Esc 关闭候选窗，保留“中文”。本轮只覆盖隔离桌面的真实输入法和默认候选主题，人工键入、实体外设与真实 GPU 故障仍待验。

Ubuntu 原始对照见 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/sway-ime-cdaf5ca/` 中的 `old.log`、`new.log`、`fractional.log`，正式结果见同目录 `owner.xml`、`editor.xml` 和 `editor.log`。私有总线日志保留了 portal 的 FUSE 挂载及退出提示。系统默认仍为 Sway 1.9，验收通过测试进程的 `PATH` 选择新版。

### Ubuntu 实体手柄补验

2026-12-23，Ubuntu 真机，工作区基线 `c27250a`。**普通拔插与 Game / PIE 交互通过，持续按住 RT 热重连时出现一次误触发，手柄验收未全部通过。** 本轮只记录现场现象，未更改输入行为、死区、迟滞或设备权限，未重跑全量 CTest。

USB 直连。内核识别为 `Microsoft X-Box 360 pad`，USB ID `045e:028e`，修订号 `0110`，驱动 `xpad`，内核 `7.0.0-44-generic`。厂商和产品字符串均为 `Controller`，未取得可区分设备的序列号。以上为系统报告的兼容标识，实际厂牌未确认。普通登录用户可读 `ID_INPUT_JOYSTICK=1` 的 `/dev/input/event17`。

#### 原生 GNOME 采样与重连

复用 `b79f140` 的 Modular WindowGame 部署，加载 `Scenes/window.scene.json`。通过窗口 PID 和设备文件描述符确认测试进程打开了对应节点。分别核对 evdev 原始采样与游戏动作输出。

| 项目 | 观察与判定 |
| --- | --- |
| 双摇杆 | 初始静置期间四轴为 0。各推到边缘绕圈后，四轴均覆盖 −32768 至 32767，松手后左右摇杆原始值均为 (0, −1)，引擎回到 (0, 0)。左摇杆移动动作有响应，未精确测得 0.2 死区边界。 |
| 按钮与十字键 | evdev 收到 A/B/X/Y、LB/RB、L3/R3 按下与释放，十字键两轴均出现 −1、0、1。仅对 A 另做了门动作与焦点验证。 |
| LT 与 RT | 本轮只采到 0 和 255，夹具对应 0 和 1。RT 按下触发 Fire，松开解除。无法凭两个端点验证中间行程或 0.6/0.4 迟滞阈值。 |
| 普通拔插 | 原进程关闭旧设备描述符，重新打开同名节点。重连后两次 RT 按下各产生一次 `presses=1`，释放时为 0。 |
| 按住启动 | RT 已按下时启动另一份夹具，断开前未出现 `fire=true` 或 `presses=1`。 |

第二次拔插时，操作者确认从拔出前到插回后一直按住 RT。09:16:47.375 断开，09:17:03.023 采样器读到重连后的 RT 初值为 0，09:17:07.783 才读到 255，间隔约 4.76 秒。前台夹具随之记录 `pad-trigger=1 raw=1`、`fire=true presses=1`。09:17:12.352 松开，09:17:15.855 真正重新按下后又触发一次。现有证据不能判定延迟来自硬件、固件还是驱动；仅凭这段输入序列无法区分持续按住和一次新按下。

#### 实体 A 键与试玩焦点

复用 `c1bb488` 的独立 OriginGame 和 Modular Editor 部署，在私有嵌套 Sway 1.10.1 内运行。虚拟键盘发送 E 开门，操作者按实体 A（`FaceSouth`）关门。独立 Game 中门左边缘的归一化横坐标为 0.5444 → 0.6208 → 0.5444，PIE 为 0.4045 → 0.4805 → 0.4045。两次固定墙位置均不变，校正作者场景初始位置后开关位置一致。焦点切到编辑器搜索框后再按 A，门保持关闭，重新聚焦试玩也未补触发。两个进程均正常退出。

现场证据位于 Ubuntu 的 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/gamepad-c27250a/`。设备事件见 `pad.log`，夹具见 `fixture/game.log`、`held/game.log` 和 `hotplug.log`，门位置与截图见 `doors.log` 和 `door-5k4x_au2/`。本轮为定向观察，未计入此前的 CTest 通过数。跨平台厂商覆盖、模拟扳机阈值及按住热重连仍待补验。

### Ubuntu 实体键鼠与人工输入法验收

2026-12-23，在 Ubuntu 真机当前登录的 GNOME Wayland 桌面直接运行 Modular PanguEditor。工作区为 `d5a156d`，复用 `c1bb488` 的正式编辑器及 OriginGame 测试部署，两个版本间 `Source/` 无差异。使用独立项目、布局和配置副本。操作者使用 USB 键盘和鼠标，未注入键鼠事件。按前台 PID 256842 和窗口 ID 303 核对目标，只保留测试窗口范围的截图。以下为人工定向结果，未重跑或累加 CTest。

| 验收项 | 现场结果 |
| --- | --- |
| 人工中文输入 | 输入源切换初期出现拼音直接写入英文，另一次预编辑在切回英文时被中断。重新启用 IBus 智能拼音后，两轮手工输入分别收到一次“中文”提交，中间清空过搜索框。协议记录最后的预编辑为 `中文 (6, 2)`。 |
| 候选与取消 | 在已提交的“中文”后键入 `ni`，编辑器预编辑由“年”更新为“你”，候选窗出现在搜索框光标下方。Esc 关闭候选并清除预编辑，保留“中文”，没有额外提交。 |
| 实体键盘与左键 | 鼠标点击 Play 并聚焦场景，PIE 收到成对的左键按下与释放。物理 E 键按下、释放各一次。固定墙的归一化横坐标保持 0.0756，门从 0.4047 经 0.4709 移至 0.4803。 |
| 相对鼠标与 Esc | 两次右键操作均收到 PIE 捕获确认及 Wayland 锁定回执，Esc 均销毁对应的锁。第一次未记录相对运动。第二次锁定期间记录 905 条 `relative_motion`，未加速的 X、Y 增量分别覆盖 −10 至 13、−12 至 15，两个方向均有正负值。 |

本轮人工输入、候选与取消、PIE 开门和相对鼠标操作通过。人工中文结果以成功激活智能拼音后的操作为准，未对桌面输入源自动切换作出保证。Ctrl+S 组合隔离和跨应用剪贴板沿用[前次定向记录](#真机补验续记)。编辑器退出码为 0，场景文件哈希未变。结束后确认 IBus 引擎为原先的 `xkb:us::eng`，输入源列表未变。

Ubuntu 证据目录为 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/manual-d5a156d/editor1/`。应用事件见 `trace` 与 `run.log`，候选及取消见 `ni.png`、`escaped.png`，开门轨迹见 `initial.png`、`play.png`、`open.png`。按住 RT 热重连误触发和真实 GPU 异常恢复见[遗留问题与补验条件](#遗留问题与补验条件)。

### Ubuntu Vulkan 设备重建与表面重挂

2026-12-23，Ubuntu 真机 GNOME Wayland 下嵌套 Sway 1.10.1，GeForce GTX 1050 Ti，NVIDIA 580.196.07。测试入口 `28d085e`，修复与编辑器正式运行版本 `60c87ba`。使用 [Linux Full 恢复专项](../../../Tests/SceneGraph/README.md#wayland-vulkan-设备与表面恢复)，开启 Khronos Validation 和 LunarG API dump。仅测试图的 Modular Editor 编入探针。普通 Editor 的 `BUILD_TESTING=OFF`，二进制未包含探针开关。

#### 原始失败与处置

- 未接入探针的基线能显示场景，首个设备请求超时。临时原生窗口最初在收到 configure 前就退出，补充有界等待有效帧缓冲。首次长跑在比较中文时超时，保留画面可见完整“中文”，观察器改为在两个字都有笔画后才取基准。
- 三轮连续重建均在第 17 次请求超时。前 16 次成功，随后只枚举到 Intel HD Graphics 630，编辑器持续报告 `kOpen/kNoDevice`（261）。详细加载日志记录 `libnvidia-tls.so.580.196.07: cannot allocate memory in static TLS block`，进而跳过 NVIDIA ICD。未观察到 `VK_ERROR_DEVICE_LOST`。
- 对照组只给编辑器进程预加载同版 TLS 辅助库，50 轮通过。修复在 Linux 创建 Forge Context 后，使用 `RTLD_NOLOAD | RTLD_NODELETE` 保留已经加载的 NVIDIA TLS 辅助库。版本号取自进程中已加载的库，不固定驱动版本，不更改全局加载环境。去掉预加载后独立复验及正式 CTest 均通过。

#### 正式结果

- `PanguRendererTests` 与 `PanguSceneEditorFrontendTests` 共 93/93。clang-format 通过，clang-tidy 在改动处无诊断，`ForgeBackend.cpp` 原有 `mGraphicsDesc` 初始化尾逗号告警保留。
- `SceneGraph.InteractiveEditor` 通过（574.49 秒）。同一 PID、主窗口和对应世界中，未保存编辑态重建 1 次，PIE 开门后连续重建 50 次。每次新设备首个呈现请求均检查可绘制场景与新代次图集的创建。中文像素、撤销重做、停止与保存通过。门的归一化位置在重建及重挂前后均为 0.4304，再按 E 回到 0.3544。
- 主窗口请求撤销附件后先收到 `kReattach`，随后在设备代次 52 上用新表面恢复，依次调整尺寸、切入和退出全屏。主窗口附件退役后在同一设备上依次创建两个原生 Wayland 窗口（2、3），均请求呈现并退役。临时窗口只核对调用结果，像素检查针对主窗口。
- 计入初始设备，`VkDevice` 52 对、`VkSurfaceKHR` 238 对（含支持性探测）、`VkSwapchainKHR` 62 对。验证层载入 52 次，零验证错误。取图成功 297 次，呈现返回 `VK_SUCCESS` 293 次、`VK_SUBOPTIMAL_KHR` 4 次。每次次优呈现后都销毁旧交换链并成功创建新链。
- `Renderer.ScenePresentation`（Modular Game）首轮在三角形用例失败，初始尺寸 720×480 重复建链后才切换到 560×360。三轮独立 API 跟踪都捕获到次优呈现。原断言只接受两次建链。`f4161a7` 增加可选重挂原因日志，观察器只允许对应的下一次同尺寸建链。4 组正常序列通过，含原始无原因重复建链在内的 9 组异常序列均拒绝。93 项回归再次通过，独立 Game 正式复验通过（342.79 秒）。两种 World 创建顺序下 Reopen 均在原窗口重传原有三项网格登记，场景和相机切换像素正确，分别呈现请求 122、124 次，失败均为 0。

Ubuntu 证据根为 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/recovery-55c074f/`。原始 `red.log`、`full2.log`、`stress1.log` 至 `stress4.log`、`tlscontrol.log` 和 `fixed1.log` 首行指向各自隔离目录。`formal.log` 保留编辑器通过与 Game 首次失败，`formal-gpu/` 保存像素、验证层和 API 记录，`game-fail/`、`tri-1/` 至 `tri-3/` 与 `game-passed/`、`game-second.log` 分别保存 Game 失败、归因和复验。

**边界**　通过受控设备重建、主动撤销与重挂、真实次优呈现恢复。未复位驱动，未捕获 `VK_ERROR_DEVICE_LOST`、`VK_ERROR_SURFACE_LOST_KHR` 或 `VK_ERROR_OUT_OF_DATE_KHR`。原生异常下的自动恢复仍待验。

#### 独立恢复宿主复验

2026-12-23，`d4444a0` 将调度和故障触发迁至 [WaylandRecoveryHost.cpp](../../../Tests/SceneGraph/WaylandRecoveryHost.cpp)。原方案仅在测试图的编辑器中编入探针，历史结果保留。现由 `PanguEditor` 和 `PanguEditorRecoveryTests` 分别提供帧循环，共用 `EditorRuntime`。启动、输入、PIE、绘制、设备恢复和关闭使用同一实现。测试宿主独立构建，命令见[验收说明](../../../Tests/SceneGraph/README.md#wayland-vulkan-设备与表面恢复)。

- **隔离检查**　改造前构建独立目标返回 unknown target。改造后 Linux 编译数据库显示正式帧循环和运行时未引入测试目录与恢复宏。测试图的正式编辑器、前端静态库和另行构建的 `BUILD_TESTING=OFF` 编辑器均无探针标记，独立宿主包含标记。
- **定向回归**　Windows 103/103，Ubuntu 93/93。clang-format 通过。Linux clang-tidy 在改动处无诊断，前述初始化尾逗号告警仍在。Windows 链接时仍有 XInput 导入 DllMain 警告。Windows 未做本轮实窗复验。
- **真机实窗**　Ubuntu GNOME Wayland 下嵌套 Sway 1.10.1，GTX 1050 Ti，`SceneGraph.InteractiveEditor` 通过（593.07 秒）。常规编辑器验收后，独立宿主完成编辑态 1 次、PIE 50 次设备重建，主窗口保持原进程和窗口标识。设备 52 对、表面 241 对、交换链 63 对，验证层载入 52 次，零验证错误。取图成功 292 次，呈现成功 289 次、次优 3 次。主动重挂前后设备代次均为 52，门位置保持 0.4304，再按 E 回到 0.3544。两个临时原生窗口均完成呈现请求与退役。
- **独立 Game**　`Renderer.ScenePresentation` 通过（331.37 秒）。移除专用环境开关后，三角形用例从 Forge 日志确认次优呈现引发的 720×480 重挂，随后切换到 560×360。常驻场景两种创建顺序分别请求呈现 123、124 次，均零失败。

证据位于 Ubuntu 的 `$HOME/PanguEngineBuild/Linux/Tests/Engine/Testing/host-7089183/`，含 `red.log`、`units.log`、`formal.log`、`formal-gpu/` 和 `game/`。本轮未强制复位驱动，真实设备与表面丢失的验收边界不变。

#### 改为手动脚本后的复验

2026-12-23，`7f3ad52` 将交互验收和恢复专项改为两个独立的 [CMake 脚本入口](../../../Tests/SceneGraph/README.md)。此前通过 CTest 运行的结果保留为历史记录。Windows、Linux 重新配置后，CTest 清单均无交互验收和 GPU 恢复专项，保留的 `SceneGraph.InteractiveEditorProcessOwnership` 在两端均通过。

- `cmake -P Tests/SceneGraph/InteractiveEditor.cmake` 在 Windows 和 Ubuntu 真机均通过。Ubuntu 耗时 19 分 27 秒，含共享挂载上的版本校验及两套生产构建。Game 与 PIE 的门位置一致。
- `cmake -P Tests/SceneGraph/WaylandRecovery.cmake` 在 Ubuntu 独立准备项目并通过，耗时 5 分 03 秒。编辑态重建 1 次，PIE 重建 50 次。设备 52 对、表面 244 对、交换链 64 对，验证层无错误。未强制复位驱动。

两端日志位于各自平台构建根的 `Tests/Engine/Testing/manual-f64e730/`。实窗证据在 `Tests/SceneGraph.InteractiveEditor/Observe/`，恢复专项证据在 Linux 的 `Tests/SceneGraph.WaylandRecovery/Gpu/`。
