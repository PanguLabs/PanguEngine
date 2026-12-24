# macOS / Metal 窗口、输入与场景编辑器第四阶段 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**目标**　在 macOS 上运行 Modular 和 Monolithic 两种独立 OriginGame，以及 Modular `PanguEditor --project <Project.toml> --edit-scene [场景键]`。在同一 Metal 画面中完成场景编辑、保存重开和 PIE，核对独立 Game 与 PIE 的输入和门轨迹。

**架构**　从 [MacApplication.mm](../../../Source/Runtime/Application/Private/Platform/MacApplication.mm) 迁出 AppKit 对象和事件泵，由 Window 独占。Application 将回调样本复制到既有桌面队列，Game 与 Editor 复用窗口控制、输入路由和表面生命周期。Renderer 沿用 `MetalSurface` 与 ForgeOverlay，只补齐 Metal 的资源绑定、上传和提交结果处理。

**技术栈**　C++23、Objective-C++23 / ARC、MacPorts Clang 23、libc++、CMake 4.0+、Ninja、AppKit、QuartzCore、GameController、Core Text、The Forge FSL / Metal、Dear ImGui、GoogleTest、CTest。

**规格**　[跨平台窗口、输入系统与 SceneEditor 设计](../specs/2026-12-16-window-input-scene-editor-design.md#分阶段交付与验收)第 4 阶段，结合 [ADR-0028](../../../wiki/decisions/0028-desktop-window-routing.md)、[Window](../../../wiki/runtime/window.md)、[Input](../../../wiki/runtime/input.md)、[Rendering](../../../wiki/runtime/rendering.md) 和[第三阶段归档](2026-12-21-ubuntu-wayland-vulkan.md#验收汇总)执行。

**状态**　截至 2026-12-24，任务 1–11 的代码、测试接线及评审修复已提交。任务 12 已归档原生构建与回归证据。Metal 字节码和 AppKit 实窗验收仍开放，逐项状态、源码与部署版本见[第四阶段验收记录](#第四阶段验收记录)。

## 交付顺序与环境限制

| 里程碑 | 依赖与交付 | 可以独立判定的结果 |
| --- | --- | --- |
| A 原生窗口与独立 Game | 任务 1–6。先保留旧入口，等新适配器能独立链接后一次切换 | 纯逻辑、原生最终链接、登录桌面实窗、Metal 画面分别记录 |
| B 编辑器 Metal 绘制 | 任务 7–8 可与 A 独立推进，任务 9 汇合 | Shader 产物、Overlay 资源生命周期、编辑器实际绘制分别记录 |
| C 部署与交互 | 任务 10–12 | 两种 Game、Modular Editor、无窗口隔离及真机验收 |

2026-12-23 通过 SSH 只读核对 `moozen-macos`。共享源码可见，系统为 macOS 14.8.9 x86_64，Clang 23.1.2、CMake 4.4.3、CLT macOS SDK。`xcrun` 找不到 `metal` 和 `metallib`，`/dev/console` 属主为 `root`，显示报告为 7 MB、无已加载显卡内核扩展。尚未验证可用的 Metal 设备、图形登录会话、取色或辅助功能权限。不能据此断言全部 Mac 都无法呈现。

- 现有宿主先做原生编译、最终链接、无显示单测和缺依赖诊断。若配置强制要求 Metal 编译器，先定位触发目标，保留原生链接与 Shader 检查的独立入口。
- 编译 Shader 需要可用的 macOS Metal 工具。实际画面还需要可呈现的 Metal 设备和登录桌面。按任务分别登记缺失条件，继续其他项。不得把缺工具、`kNoDevice`、CTest 跳过、截图无权限或模拟提交记作设备通过。
- 未获得工具或设备前，保留对应复选框和阶段验收开放。不修改系统工具链选择、隐私授权或签名配置来规避限制。

## 全局约束

- 依照 [Apple 工具链](../../../wiki/foundation/apple-toolchain.md) 与 [构建系统](../../../wiki/foundation/build-system.md)。Mac 只从已挂载的 `/Users/moozen/WindowsGit/PanguEngine` 构建，产物放在 `$HOME/PanguEngineBuild/macOS`。测试可复制项目和布局，不复制引擎源码。临时材料放在 `.superpowers/sdd/2026-12-23-macos-metal/`。
- 仅扩大 macOS 条件。CMake 使用 `APPLE AND NOT IOS`，引擎平台分支使用 `PG_PLATFORM_MACOS`。保留 iOS、Android、Windows、Linux 的既有入口。修改的 CMakeLists 使用 4.0 起始版本并校验编译器，遵守 [CMake 命名](../../../wiki/foundation/cmake-naming.md)。产物不加平台名。
- 公共 C++ 头不暴露 Cocoa、Metal 或 GameController 对象。Window 不依赖 Input、Renderer。AppKit 只在主线程运行。每轮有局部自动释放池，禁止同时运行两套消息泵。无窗口目标不引入 Window 和图形平台库。
- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)与[测试规范](../../../Tests/README.md)。每个任务先确认失败原因，再最小实现并复跑。用实际编译数据库做针对性 clang-tidy 和仓库格式检查。提交前记录结果、跳过、限制和提交号。
- 路径简写均相对仓库根。W 为 `Source/Runtime/Window/Private/Mac`，D 为 `Source/Runtime/Application/Private/Desktop`，R 为 `Source/Runtime/Renderer/Private/Backends`，F 为 `Source/Editor/SceneEditor/Frontend`，T 为 `Tests/Window`。每个新增文件同步所属目标和测试注册。

## 评审重点

1. 关闭确认期间再次 Cmd+Q、失焦或调整尺寸，不能重入模拟、重复保存或提前释放 layer。见任务 2、9。
2. 在全屏切换中反向请求、最小化再恢复，迟到的确认不能覆盖新状态。见任务 2、6。
3. 中文预编辑中切换控件，旧会话的提交、候选位置和快捷键不能落到新控件或游戏。见任务 4、9。
4. 手柄热重连后延迟上报与真实首次按下可能无法区分。保留原始报告及正常首次按下对照。见任务 5、11。
5. 取得空 drawable、上传后提交失败或设备更换时，未发布的图集不能被下一帧引用。见任务 8、11。

## 执行约定

从 Windows 执行 `ssh -o BatchMode=yes moozen-macos`。以下命令在 Mac 同一 Shell 中执行。先记录现有测试图缓存中的目标、链接模式、Shader 检查、构建类型和版本锁选项。结束时恢复已有配置。不要同时重配同一测试图。

```sh
cd /Users/moozen/WindowsGit/PanguEngine || exit 1
sw_vers
stat -f '%Su' /dev/console
system_profiler SPDisplaysDataType
xcrun --sdk macosx --find metal
xcrun --sdk macosx --find metallib
cmake --preset macos-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=OFF
```

下文的 `check_group` 先构建指定目标，再按正则列出并执行测试。逐名核对选中项、实际执行与跳过情况。匹配到同组其他测试不能替代新增用例。

```sh
check_group() {
    cmake --build --preset macos-full --target "$1" &&
    ctest --preset macos -N -R "$2" &&
    ctest --preset macos -j 1 --no-tests=error --output-on-failure -R "$2"
}
```

## 任务 1　建立 macOS Window 与表面借用边界

**文件**　改根、`Source/Runtime/Window`、`Tests` 和 T 的 CMakeLists。新增 W/`WindowState.h`、`NativeView.h`、`Window.mm`、`MessagePump.mm`、`Metrics.cpp`，T/`MacMetricsTests.cpp`、`MacNativeTests.mm`。

**接口**　实现现有 `Window::Open`、`Pump`、`Wait`、`Current`、`Supported`、`Close` 和 `detail::BorrowNative(const Window&) noexcept`。私有 `NativeView` 只借用 View 与 layer。后续任务尚未接通的能力明确返回不支持。

- [x] 先加 `MacMetrics.BackingSize`，720×480 点在 1× 和 2× 下分别对应 720×480、1440×960 像素。另测空尺寸、非整数边界和溢出。先确认 macOS 缺少 Window 目标。
- [x] 将 Apple 图形语言启用移到首个使用 OBJCXX 的目标之前。仅给 Window 私有链接 AppKit 和 QuartzCore。按图形 Game、Modular Editor 与测试图按需创建目标。T 的原生用例单列为 `PanguWindowNativeTests`，无显示用例进入 `PanguWindowTests`。
- [x] 从旧入口提取 NSApplication 初始化、NSWindow、NSView、CAMetalLayer 和有界泵送。以内容视图转换后的 backing 矩形计算实际像素。Open 失败回滚，Close 解除代理与观察者，重复关闭安全。此时旧夹具仍走原路径。
- [ ] 执行 `check_group PanguWindowTests 'MacMetrics[.]'`。在登录桌面另跑 `check_group PanguWindowNativeTests 'MacNative[.]'`，检查主线程、空闲唤醒、关闭后空借用、重开代次改变和旧回调失效。提交 `feat: 建立 macOS 原生窗口与事件泵`。

## 任务 2　实现窗口控制、模式确认与关闭协商

**文件**　新增 W/`WindowCommands.mm`、`Dialogs.mm` 和 T/`MacWindowControlTests.cpp`，扩充 W/`Window.mm`、T/`MacNativeTests.mm`。

**接口**　沿用 `Status Window::Apply(std::uint64_t token, const Control& control)`、`ConfirmUnsaved`、`ShowError`、`EventSink::OnWindow` 与 `Confirmation`。

- [x] 先写 `MacControl.ReverseWhilePending`、`MacControl.CloseTwice`。模拟进入全屏、反向请求、旧回执及关闭确认期间再次退出，逐项断言 token、实际状态和确认次数。
- [x] 按内容尺寸创建窗口。进入无边框全屏前保存窗口化位置和内容尺寸，退出恢复。全屏及切换中拒绝改尺寸。按实际结果报告成功、失败或不支持。分开处理普通失焦、最小化、恢复和 backing 变化。
- [x] 关闭按钮、Cmd+W、Cmd+Q 只发起关闭请求。将保存、放弃、取消与错误提示接到原生对话框。阻止模态回调重入帧循环，取消或回收繁忙保留窗口。
- [ ] 执行 `check_group PanguWindowTests 'MacControl[.]'` 和原生组，验证最小化恢复、两次全屏往返、用户拖动与退出取消。提交 `feat: 支持 macOS 窗口控制和关闭协商`。

## 任务 3　接通物理键、指针和有序队列

**文件**　新增 W/`Input.mm`、`PointerControl.mm`，D/`Mac/PlatformKeyboardState.h`、`MacKeyboard.cpp`、`MacPointer.cpp`，T/`MacInputTests.cpp`。改 D/`DesktopEvents.h`、`DesktopEvents.cpp`、`WindowController.cpp` 和 `cmake/PanguApplication.cmake`。

**接口**　W/`NativeView.h` 定义平台私有 `NativeMessage`、`NativeEventSink`。复用 `Status DesktopEvents::OnMessage(const window::detail::NativeMessage&)` 和 `std::vector<DesktopEvent> Drain()`。

- [x] 在 T/`CMakeLists.txt` 为 macOS 建立 `PanguDesktopHostTests`，先只链接队列、键鼠适配和测试依赖，任务 4–6 逐步扩充。先加 `MacInput.MixedBatch` 和 `MacInput.RetinaPointer`。交错投递键盘、滚轮、失焦和窗口确认，断言顺序不变、二次读取为空，2× 下逻辑位置与相对增量保持不变。
- [x] AppKit 回调返回前复制键码、修饰键变化、重复标记、按钮、滚轮和移动。Application 映射 USB HID 物理键，区分左右修饰键和数字小键盘，布局变化不改变物理 E。内容坐标左上为原点，只翻转一次 Y。
- [x] 实现光标形状、显隐、捕获、相对模式和释放。按能力报告限制，失败时回滚。Escape、失焦、Stop、关闭均恢复配对的光标状态，禁止残留全局鼠标设置。
- [x] 执行 `check_group PanguDesktopHostTests 'MacInput[.]'`，补测拖出视图释放、捕获失败、重复释放与失焦后迟到的按键。提交 `feat: 接入 macOS 键鼠与桌面事件队列`。

## 任务 4　实现中文输入、文本焦点与剪贴板

**文件**　新增 W/`TextInput.mm`、`Clipboard.mm`，D/`MacText.cpp` 和 T/`MacTextTests.cpp`，改 W/`WindowState.h`、D/`DesktopEvents.{h,cpp}`。

**接口**　内容视图实现 `NSTextInputClient`，接入 `Status Window::SetTextInput(bool enabled, Point caret, float lineHeight)`、`ReadClipboard`、`WriteClipboard` 和 `DesktopTextEvent` 的会话令牌。

- [x] 先写 `MacText.StaleCommit`、`MacText.Selection`、`MacText.Shortcut`。用“中😀文”覆盖 UTF-16 代理对边界、空选区和无效范围。焦点切换后旧提交计数为零，组合期间 E 和保存快捷键均不触发。
- [x] 将预编辑、选区、替换、提交、取消按序转换成既有 UTF-8 文本事件。候选框从视图逻辑坐标转换至屏幕坐标。会话失效时清除预编辑，禁止重复提交和按键重复解释。
- [ ] 用 NSPasteboard 处理跨应用 UTF-8 往返。单测使用隔离数据，人工验收记录提交、取消、选区和剪贴板结果。执行 `check_group PanguDesktopHostTests 'MacText[.]'`。提交 `feat: 支持 macOS 中文组合输入与剪贴板`。

## 任务 5　接入标准手柄

**文件**　新增 D/`MacGamepad.h`、`MacGamepad.mm` 和 T/`MacGamepadTests.cpp`，改 D/`GamepadSource.h`、`DesktopGame.h`、`cmake/PanguApplication.cmake`。只给适配器消费者私有链接 GameController。

**接口**　`MacGamepadSource` 实现 `Result<PadSample> Read(std::uint32_t slot)` 与 `Result<std::vector<PadReport>> ReadBatch()`。macOS 的 `PlatformGamepadSource` 选择该实现，交给现有 `GamepadPump::Poll`。

- [x] 先用合成报告测试 `MacGamepad.Reconnect`、`MacGamepad.TwoDevices`。首份按住报告不激活，释放再按激活一次。断连只取消本设备贡献，另一设备仍能维持动作。
- [x] 将标准设备按物理位置映射面板键、肩键、十字键、双摇杆与扳机。保留设备标识及连接基线，按序接收变化，断连和销毁时解除监听。死区、迟滞和多设备合并留给现有 Input。
- [x] 用 `check_group PanguDesktopHostTests 'MacGamepad[.]'` 验证非标准设备、重用槽位、按住接回和首次主动按下。沿用[第三阶段反例](2026-12-21-ubuntu-wayland-vulkan.md#原生-gnome-采样与重连)，不引入固定屏蔽时间。提交 `feat: 接入 macOS 标准手柄与热插拔`。

## 任务 6　切换独立 Game 和图形夹具

**文件**　新增 D/`MacDrawable.cpp` 和 T/`MacHostTests.cpp`。改 `Source/Runtime/Application/Private/Platform/MacApplication.mm`、D/`DesktopGame.cpp`、`Source/Runtime/ProjectHost/{CMakeLists.txt,ProjectLaunch.cpp}`、`cmake/{PanguApplication,PanguProjectRun}.cmake` 与 T/`CMakeLists.txt`。

**接口**　实现 `Result<Drawable> BorrowDrawable(const window::Window& window) noexcept`。通过 `PG_PROJECT_DESKTOP_SETTINGS` 进入 `DesktopGame::Run`，夹具用 `FixturePlatform()` 与 `QueryWindowModule`。继续使用 `DesktopSurface` 管理渲染附件。

- [x] 在旧入口下先记录 `Renderer.MetalAdapterSymbols` 和四个链接测试的基线。增加 `MacHost.Settings`、`MacHost.PauseOrder`、`MacHost.BusyClose`，先证明旧宿主缺失配置或输入路径。
- [x] 按命令行、项目、默认值优先级传入窗口设置。两种链接模式都读取 Cook 后的输入映射。将 View、layer 和实际像素交给 `MetalSurface`。无效借用报错，最小化不提交零尺寸帧。先解除渲染附件和回收在途资源，再销毁原生窗口。
- [x] 在 `pangu_attach_desktop_adapter` 区分 GAME、FIXTURE 和 Editor 需要的源文件。用新的桌面驱动替换 `MacWindow` 私有循环，确认 `RunPlatformGame` 的其他平台消费者后仅移除废弃的 Mac 路径。避免重复 main、重复窗口和重复泵送。
- [x] 执行 `check_group PanguDesktopHostTests 'MacHost[.]'`。普通失焦保留待交付按下和 Delta，再按序取消。失焦后最小化清除未交付激活和 Delta，保留首次结束原因。恢复首步先交付结束事件，不补算暂停时间。
- [x] 构建 `cmake --build --preset macos-full` 后执行下列命令。逐项核对五个名称和最终链接产物。提交 `feat: 统一 macOS 独立游戏与图形夹具宿主`。

```sh
ctest --preset macos -j 1 --no-tests=error --output-on-failure \
    -R '^Renderer[.](MetalAdapterSymbols|TriangleLink|IndexedMeshLink|MeshTransformLink|RetainedSceneLink)$'
```

## 任务 7　编译与部署 Editor 专用 Metal Shader

**文件**　改 `cmake/PanguTriangleShaders.cmake`、`cmake/PanguProject/CMakeLists.txt`、`cmake/PanguProjectRun.cmake`、`Tests/Renderer/CMakeLists.txt`。检查 `Shaders/FSL/Editor/Overlay.{vert.fsl,frag.fsl,srt.h}`。新增 `Tests/Renderer/Acceptance/CheckOverlayShaders.cmake`。

**接口**　扩展 `pangu_add_triangle_shaders(... OVERLAY_SHADERS)` 和 `pangu_stage_project_shaders`。保留 `PANGU_SHADER_BINARIES`、`shaderRoot`、`shaders` 契约。

- [x] 先注册 `Renderer.OverlayShaders`。构造缺少一个阶段、错误后缀、Game 混入 UI、仅修改 SRT 但未重编四个反例。检查当前 Overlay 只接受 Windows/Linux 的限制。
- [x] 只在 macOS Modular Editor 生成并部署项目 Overlay。沿用 Forge FSL 与现有 Apple 输出规则，核对 `Overlay.vert.metal`、`Overlay.frag.metal` 与实际资源加载名一致。保留 Game 场景 Shader 集和 iOS 路径。
- [ ] 开启 `cmake --preset macos-tests -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`，运行 `check_group PanguOverlayShaderCheck '^Renderer[.]OverlayShaders$'`。工具缺失时验证诊断明确指向 macOS SDK，记录失败阶段，恢复 OFF 后继续原生任务。工具齐备时验证非空产物、增量重编和部署清单。提交 `feat: 编译并部署 macOS 编辑器着色器`。

## 任务 8　实现 Metal Overlay 上传与提交

**文件**　改 `Source/Runtime/Renderer/CMakeLists.txt`、R/`ForgeOverlay.{h,cpp}`、`ForgeBackend.cpp`，新增 R/`ForgeOverlayMetal.mm` 与 `Tests/Renderer/MetalOverlayTests.mm`，扩充 `Tests/Renderer/{CMakeLists.txt,OverlayUploadTests.cpp}`。

**接口**　复用 `OpenPipeline`、`Prepare`、`RecordUploads`、`RecordDraw`、`Publish`、`RetireSurface`、`Close`。在 Metal 文件中实现 ForgeOverlay 已声明的管线检查、上传对齐、图像创建、缓冲刷新和四个复制钩子。

- [x] 在 `PanguRendererTests` 先写 `MetalOverlay.PartialAtlas`、`MetalOverlay.NoDrawable`、`MetalOverlay.FailedSubmit`、`MetalOverlay.Reopen`。以可观测的发布次数、旧图集像素保留、资源释放顺序和新代次重传为断言。模拟生命周期与真实 GPU 取色分列。
- [x] 按现有 Metal 后端编译方式接入 Objective-C++ 和 `metal_srt.h`。沿用公共几何上传、混合、索引偏移、描述符绑定与裁剪。核对 Metal 纹理格式、行距、偏移对齐、映射内存可见性和 blit 与 render encoder 的切换。
- [x] 在场景同一目标绘制 Overlay。先核对 Forge 能暴露的 drawable、命令完成及呈现结果，再决定发布点。无 drawable、已知提交失败或中途退役不得发布新图集。若接口不能观察异步错误，记录可证实的边界，不能用交换链索引或无错误日志推断 GPU 已完成。
- [ ] 执行 `check_group PanguRendererTests 'MetalOverlay[.]|OverlayUpload[.]'`。真机另验中文增量更新、局部区域外像素不变、窗口调整、重新附加和重开。提交 `feat: 支持 Metal 场景叠加绘制与字体图集更新`。

## 任务 9　接通 SceneEditor 与 PIE

**文件**　改 `Source/ThirdParty/ImGui/CMakeLists.txt`、`Source/Editor/SceneEditor/CMakeLists.txt`、F/`CMakeLists.txt`、`EditorRuntime.cpp`、`EditorInput.cpp`、`SceneEditorWindow.cpp`、`Tests/SceneGraph/CMakeLists.txt`，新增 F/`EditorPlatformMac.mm` 与 `Tests/SceneGraph/MacEditorTests.cpp`。

**接口**　通过 `PG_PROJECT_DESKTOP_EDITOR` 复用 `EditorRuntime`、`EditorPlatform`、`EditorPlay` 与 `EditorOverlay`。实现 `std::string MergePlatformFont(ImFontAtlas& fonts)`。依赖任务 4 的文本会话和任务 8 的图集生命周期。

- [x] 先写 `MacEditor.FocusTransfer`、`MacEditor.CancelClose`、`MacEditor.SaveFailure`。从 Linux 分支提取共享的 DoorParity 资产 Cook 与测试注册，平台头路径单独设置。确认测试使用生产 Door 逻辑。
- [x] 启用 macOS Modular Frontend，接通项目场景入口、独立布局、中文字体、剪贴板与快捷键。用 Core Text 定位可用中文字体并处理字体集合索引。字体缺失给出诊断。按逻辑尺寸布局，FramebufferScale 只用于像素转换。
- [x] PIE 读源映射，独立 Game 读 Recipe。PIE 不应用 Game 窗口设置。切到面板继续推进但禁止游戏输入。关闭确认暂停模拟，取消后恢复。保存失败保留可编辑的作者状态，Stop 销毁试玩世界并恢复编辑视图。
- [x] 执行 `check_group PanguSceneEditorFrontendTests 'MacEditor[.]|DoorParity[.]'`。逐步比较按住、释放、中途反向及同步两次按下抵消时的 PressCount、方向与变换。提交 `feat: 接通 macOS 场景编辑与编辑器内试玩`。

## 任务 10　验证独立项目与无窗口隔离

**文件**　改 T/`IndependentProject.cmake`、`InspectPackage.cmake`、`CMakeLists.txt` 和 `Tests/SceneGraph/CMakeLists.txt`，新增 T/`InspectMachO.cmake`。核对 `cmake/PanguSharedHost.cmake` 的生产图导出和运行库部署。

**接口**　沿用 `Window.IndependentProject`、`Renderer.Headless`、`Renderer.SceneAssetDeployment`。核对当前 `SceneGraph.ProjectScene` 的 Apple 排除原因，补齐其部署前提后再注册。

- [x] 先构造缺少 Window 运行库、错用旧 shaderRoot、Game 夹带 Overlay、无窗口夹具引入 Window 四种反例。确认检查器逐项拒绝，并区分静态库、可执行文件和动态加载。
- [x] 在独立 Project 构建 Modular、Monolithic Game 和 Modular Editor。以 `otool -L`、`otool -l`、`nm` 与实际搬移启动核对依赖、rpath、符号和资源。校验窗口配置与输入映射在两种包中的实际读取，移除开发态路径依赖。
- [x] 让无窗口 Game、无窗口 Editor 在无图形会话下运行至正常关闭。对 Cook、Input、ECS 检查公共头和传递链接边界。若观察运行时加载，先用故意加载的测试库证明观察器有效。
- [x] 完整构建测试目标后执行 `ctest --preset macos -j 1 --no-tests=error -R '^(Window[.]IndependentProject|Renderer[.](Headless|SceneAssetDeployment)|SceneGraph[.]ProjectScene)$'`。逐名登记结果。提交 `test: 验证 macOS 项目部署与无窗口依赖边界`。

## 任务 11　建立可复验的 AppKit 实窗流程

**文件**　改 T/`WindowAcceptance.cmake`、`CMakeLists.txt`、`Tests/SceneGraph/{InteractiveEditor.cmake,CMakeLists.txt}`。复用 `Tests/Renderer/Acceptance/{ObserveMac.sh,SampleMacWindow.mm}` 中适用的识别和取色逻辑。新增 `Tests/SceneGraph/ObserveMacEditor.mm`、T/`ObserveMacWindow.mm` 与共享测试辅助文件 `Tests/Renderer/Acceptance/MacWindowObserver.h`。

**接口**　保留 Game 的 `Window.GameAcceptance` 和观察器反例 `SceneGraph.InteractiveEditorProcessOwnership` 两项 CTest。编辑器交互仅由 `cmake -P Tests/SceneGraph/InteractiveEditor.cmake` 显式驱动。Linux 专用恢复脚本保持原范围。

- [x] 先让错误 PID、同名诱饵窗口、目标退出、失焦、无权限、旧截图和超时全部被拒绝。只操作本轮进程的已确认前台窗口，记录 PID、窗口号、显示比例与目标区域。只清理本轮资源。项目、配置和布局使用隔离副本，复核源项目哈希。
- [ ] 两种 Game 均验证启动场景、标题、命令行覆盖、尺寸、无边框全屏、恢复、焦点与关闭。记录普通失焦时步数继续增长、最小化期间步数和呈现暂停、恢复后首帧变化和首步时间差。
- [ ] 编辑器打开 OriginGame，观察同屏 UI 与场景、拖拽停靠、修改、撤销重做、保存失败后修复、保存重开、Play/Stop、取消关闭和正常退出。对照固定参照物与门的画面位置。固定步轨迹以任务 9 为准。
- [ ] 在两种有效缩放下核对字体、裁剪、视口、命中、捕获、Escape 和光标恢复。用系统中文输入法核对预编辑、候选位置、选区、提交、取消、快捷键隔离与跨应用粘贴。记录输入来源，实体操作与合成事件分列。
- [ ] 实体手柄至少一款。记录厂商、型号、连接方式、双摇杆方向及死区、扳机中间行程与迟滞、FaceSouth、断连、普通重连和按住重连。面板持焦时门不动，重获焦不补按。跨三个桌面平台核对至少两家已确认厂商，兼容 ID 不能替代厂牌证据。
- [x] 串行运行下列命令，实窗脚本单独计时。若无权限或工具，记录缺失项目和可复验条件。提交 `test: 覆盖 macOS 游戏与编辑器实窗交互`。

```sh
ctest --preset macos -j 1 --no-tests=error -V -R '^SceneGraph[.]InteractiveEditorProcessOwnership$'
ctest --preset macos -j 1 --no-tests=error -V -R '^Window[.]GameAcceptance$'
cmake -P Tests/SceneGraph/InteractiveEditor.cmake
```

## 任务 12　回归、评审与归档

**文件**　本计划、[测试总则](../../../Tests/README.md)、[窗口](../../../Tests/Window/README.md)、[渲染](../../../Tests/Renderer/README.md)、[场景编辑器](../../../Tests/SceneGraph/README.md)、[平台现状](../../../wiki/foundation/platform.md)、[Apple 工具链](../../../wiki/foundation/apple-toolchain.md)与实际变更涉及的 Runtime 规范和 ADR。

- [ ] 在工具齐备的 Mac 上恢复 Release、Editor Modular、Shader 检查 ON、正式版本锁，执行 `cmake --workflow --preset macos-full`。保留首轮及补验清单，明确 Shader 和手动脚本是否实际执行。
- [ ] 依次切换两种 Game 测试图，分别重建。先核对实际注册，再运行下列测试。另在 Modular 图执行 `ctest --preset macos --no-tests=error -R '^Renderer[.]MetalAdapterSymbols$'`。现有 `Renderer.ProjectShaders` 仅在 Windows/Linux 注册，Mac 项目着色器交付由任务 7、10、11 核验。检查 `Renderer.DesktopFrame` 是否因缺少 Metal 设备而跳过。最后恢复开工前缓存。

```sh
for mode in Modular Monolithic; do
    cmake --preset macos-tests -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE="$mode" -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON || break
    cmake --build --preset macos-full || break
    ctest --preset macos -N -R '^Renderer[.]' || break
    ctest --preset macos -j 1 --no-tests=error --output-on-failure \
        -R '^Renderer[.](TriangleLink|IndexedMeshLink|MeshTransformLink|RetainedSceneLink|DesktopFrame)$' || break
done
```

- [x] Windows、Ubuntu 分别执行受影响的 Window、DesktopHost、Renderer、Frontend、部署和手动交互回归。涉及共享宿主或绘制路径时跑相应 `windows-full`、`linux-full` 工作流。Ubuntu 已登录会话锁屏时[先唤醒解锁](../../misc/unlock-ubuntu-screen.md)。Apple 共享接线变更补 iOS 编译与最终链接，确认未引入 AppKit 或桌面 Overlay。
- [x] 按下表逐轮记录源码提交、实际部署版本、宿主与目标、配置、命令、通过/失败/跳过、证据位置和限制。核对评审重点、受影响平台与源码树。合并时满足仓库同树复用条件则复用全量结果。
- [ ] 更新支持边界。评审与验收通过、必要结论归档且确认无任务依赖后清理计划临时目录。未完成或失败时保留。提交 `docs: 归档 macOS 窗口输入与 Metal 编辑器阶段验收`。

| 验收项 | 通过依据 | 初始状态 |
| --- | --- | --- |
| 原生编译与链接 | Clang 23 的 Window、两种 Game、Modular Editor 和四项图形最终链接 | 未执行 |
| Metal Shader | 实际 Metal 字节码、Editor 部署、Game 排除和增量构建 | 当前宿主缺工具 |
| AppKit 与 Metal | 登录桌面、实际设备呈现、Overlay 更新与资源退役 | 未确认桌面与设备 |
| 编辑与输入 | 两种缩放、真实中文输入法、实体键鼠、Game / PIE 对照、关闭取消 | 未执行 |
| 标准手柄 | 单平台实测、跨平台厂商记录和重连对照 | 未执行 |
| 隔离与回归 | 独立包、无窗口反例、跨平台定向与全量记录 | 未执行 |

## 第四阶段验收记录

本轮验收基线为 `c2c320d8781cddad66f89a81195007c564e292c2`，Git tree 为 `8defab6a6195066d6d8b06c03802d37eae9a34b8`。任务 11 的 `f75fc21` 引入一项跨平台配置回归，`Window.GameAcceptance` 在 Windows 及 Ubuntu 的观察器列表为空时仍传入 `BUILD_TARGETS`。本轮修复让关键字与 macOS 观察器作为同一组可选参数传递。回归使用修复后的源码，历史任务的产物与结果按实际提交记录。

macOS 使用共享挂载源码、MacPorts Clang 23.1.2、CMake 4.4.3、macOS 14.8.9 x86_64。构建与日志均保存在 APFS BuildRoot。进程级设置 `GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=core.autocrlf GIT_CONFIG_VALUE_0=true`，按 Windows 的换行规则核对 TheForge 工作树。Release 与正式版本锁贯穿本轮，`PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF`。

### 实施阶段证据

下表来自相应任务的已审阅提交与原始报告。任务 12 以当前验收树重新执行的结果见下节。证据目录名相对对应宿主的 `<BuildRoot>/Tests/Engine`。原任务报告目录 `.superpowers/sdd/2026-12-23-macos-metal/` 已清理。

| 任务 | 主要提交 | 已取得的证据 | 仍需补验 |
| --- | --- | --- | --- |
| 1–3 Window 与桌面输入 | `51758f1`–`8f38199` | Mac Clang 23 原生 Window 和 AppKit 用例通过编译、链接和注册。合成事件覆盖顺序、相对鼠标累计、过期捕获、重复关闭和全屏确认 | 登录桌面上的实体指针、显示器缩放和系统窗口过渡 |
| 4 中文组合输入 | `468bc6f`–`30e0509` | 终轮 Mac 17/17 通过，隔离候选框坐标、旧标记会话与剪贴板。原始输出见 `task-4-report.md` | 系统中文输入法的候选窗、真实提交和跨应用粘贴 |
| 5 GameController | `b22a01c`–`e9bc366` | Mac 两项手柄用例通过，标准配置 SDK 合成报告覆盖连接、热插拔和迟到回调。Windows 46/46 通过。原始输出见 `task-5-report.md` | 实体型号、厂牌、按住重连和同设备正常首次按下 |
| 6 Game 与图形夹具 | `232cc13`、`9c0f28e` | 正式锁下四个 Mach-O 最终链接和 Metal 符号测试 5/5 通过。自动释放池修正后 Mac 26/26 通过，Modular 与 Monolithic OriginGame 增量最终链接通过。`Task6Diagnostics/` | 真实窗口场景呈现及恢复 |
| 7 Shader 图与清单 | `8f49722`、`a0bf6f3` | Forge FSL 生成两阶段 MSL 源，分离 Editor 与 Game 生产图。用受控内容验证四类失败、暂存清单与 SRT 依赖增量。`task-7-producer-green.log` | 真实 Metal 字节码、字节码重编和 Shader 部署 |
| 8 Metal Overlay | `777f8eb`、`94037f6` | Mac 提交与图集状态回归 30/30 通过，Windows 25/25 通过。GPU 回读因无设备跳过。`task-8-report.md` | GPU 局部图集读回、重开、退役和实际画面 |
| 9 SceneEditor 与 PIE | `e1649b6`、`545e869` | 生产 Door 的源映射与 Cook Recipe 八步固定轨迹对照一致，Mac 48/48，Windows 44/44。`Task9Diagnostics/` | AppKit 编辑交互、同屏绘制和实体输入 |
| 10 独立部署与无窗口隔离 | `7efefa4`–`bca0cb2` | 两种 Game 与 Modular Editor 的 Mach-O、装载、搬移和无窗口检查，15 类反例均被拒绝。搬移 Editor 的无图形 Scene Play 成功。`Task10Diagnostics/` | 真实着色器打包和图形场景呈现 |
| 11 实窗验收驱动 | `35446d2`–`f75fc21` | 所有权及截图发布反例 1/1，输入、门、取色辅助定向 10/10。Game 首帧对照后跳过实窗，Editor 手动脚本预检退出。`Task11Diagnostics/review2/` | AppKit 桌面、真实窗口、系统输入法、实体手柄及截图 |

### 评审重点复核

- 关闭与回收。窗口合并尚未回答的关闭请求，宿主暂停推进，渲染绑定退役后才销毁窗口。任务 2 的合成关闭和任务 6 的 `MacHost.BusyClose` 核对票据与销毁顺序。Cmd+Q、失焦及调整尺寸同时到达的实窗交错仍待验。
- 模式与最小化。AppKit 完成回调匹配当前目标模式，窗口化恢复到原内容矩形。任务 2 核对反向请求与延迟确认，任务 6 核对暂停期间输入清理及恢复时钟。原生过渡与显示器切换仍待验。
- 输入法归属。任务 4 用不同文本会话隔离旧提交和候选矩形。任务 9 核对焦点转移和组合期间的快捷键路由。系统中文输入法仍待验。
- 手柄重连。任务 5 使用连接标识与初始快照隔离旧报告，任务 11 验证结构化证据同时要求同设备的普通首次按下与按住重连。实体设备是否延迟上报仍待验。
- 图集发布。任务 8 核对空 drawable、上传失败、提交失败、设备丢失和新代次重传。无设备主机的 GPU 回读记录为跳过。

### 回归矩阵

除另注明外，源码与部署 Engine 锁均为 `c2c320d`。Mac 日志位于 `$HOME/PanguEngineBuild/macOS/Tests/Task12MacOSRegression/`，iOS 日志位于 `$HOME/PanguEngineBuild/iOS/Tests/Task12AppleIsolation/`。Windows 与 Ubuntu 的总日志保存在本计划的临时工作区，CTest 运行产物保存在各宿主的 BuildRoot。

| 宿主与配置 | 命令 | 结果 | 证据与限制 |
| --- | --- | --- | --- |
| Windows NT 10.0.26100 x86_64，Clang 23.1.5；Editor Modular Release，Shader ON | `cmake --workflow --preset windows-full` | 649 通过、0 失败、0 跳过，3699.54 秒 | `windows-recheck.log`。Window、DesktopHost、Renderer、Frontend、项目部署均在该轮选择中 |
| Windows 手动 Editor 入口 | `cmake -P Tests/SceneGraph/InteractiveEditor.cmake` | 退出 0，约 635 秒，82 条 PASS。独立 Game 与 PIE 门轨迹对照、第二次 E 反向及退出通过 | `windows-interactive.log`。程序驱动交互 |
| Ubuntu 24.04.5 x86_64，Clang 23.1.0；Editor Modular Release | `cmake --workflow --preset linux-full` | 652 通过、1 失败、0 跳过，7372.19 秒。唯一失败为 `Window.GameAcceptance` | `linux-recheck.log`、Ubuntu `Tests/Task12Observe-c2c320d/`。Modular 配置包在 `VK_SUBOPTIMAL_KHR` 后收到失败回执，交换链恢复到 864×512 |
| Ubuntu 窗口补验，同一源码与部署版本 | `ObserveWaylandWindow.py` 复核 Modular 配置包。随后执行两次 `ctest --preset linux-full -j 1 --no-tests=error --output-on-failure -R '^Window[.]GameAcceptance$'` | 同包复验 6/6。两次正式 CTest 各通过 1/1，736.74 秒与 731.50 秒 | Ubuntu `Tests/Window.GameAcceptance/Observe/Modular/Recheck1` 至 `Recheck6`、`linux-game.log`、`linux-game-final.log`。第一轮 CTest 通过后外层临时脚本返回 127。第二轮外层退出 0，两轮均复锁 |
| Ubuntu 手动 Editor 入口，seat0 与嵌套 Sway 1.10.1 | `PANGU_WAYLAND_FCITX5=1 dbus-run-session -- cmake -P Tests/SceneGraph/InteractiveEditor.cmake` | 退出 0，约 578 秒。通过两档缩放候选跟踪、提交与取消、Game 与 PIE 门位、Escape 与失焦释放 | `linux-interactive.log`。程序驱动交互，实体手柄待验。收尾 D-Bus 提示后已复锁 |
| Ubuntu Wayland 表面恢复 | `dbus-run-session -- cmake -P Tests/SceneGraph/WaylandRecovery.cmake` | 退出 0，约 328 秒。通过窗口恢复、试玩、重附加、输入与停止 | `linux-recovery.log`。设备、表面、交换链创建与销毁匹配，复锁成功 |
| macOS Editor Modular Release，Shader ON | `cmake --preset macos-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`，`cmake --workflow --preset macos-full` | 配置通过，工作流在 `PanguOverlayShaderCheck` 构建失败，未进入 CTest | `editor-on-configure.log`、`editor-on-workflow.log`。缺 `xcrun --sdk macosx metal` |
| macOS Editor Modular Release，Shader OFF | 配置并运行 `cmake --build --preset macos-full --parallel 5`，随后按下文首轮正则运行窗口、输入、编辑器、部署及隔离回归 | 完整测试目标构建成功，Window 与 PanguEditor 原生链接成功。86 项中 77 通过、7 失败、2 跳过，5838.90 秒 | `editor-off-list.log`、`editor-off-ctest.log`、`editor-mach-o.log`。保留五项 AppKit 原生失败、两项部署超时及 Game 实窗和 Docking 呈现跳过。Docking World 内层对照通过 |
| macOS Editor OFF 部署补验 | `cmake -P` 执行临时工作区的 `task-12-macos-resume-window.cmake` 和 `task-12-macos-resume-assets.cmake` | 两个续验脚本退出 0，3569.54 秒和 932.22 秒。四份 Game 采用实际搬移包，Modular Editor 搬移后完成源场景 Play，资产包补完后续目录拼写、冲突保留、声明移除和旧清单启动断言 | `editor-window-resume.log`、`editor-assets-resume.log`。保留原轮 `Window.IndependentProject` 及 `Renderer.SceneAssetDeployment` 分别在 2400.39 秒和 1800.47 秒超时的记录。仍缺实际画面 |
| macOS Editor Modular Release，Shader OFF，观察器与上传布局补验 | `ctest --preset macos -j 1 --no-tests=error -V --output-on-failure -R '^SceneGraph[.]InteractiveEditorProcessOwnership$\|^PanguRendererTests[.](MacWindowPixel\|MetalOverlayGpu\|OverlayUpload)[.]'` | 4 通过、0 失败、1 跳过。所有权、图片取色辅助与两项上传布局通过，GPU 回读跳过 | `editor-supplement-list.log`、`editor-supplement-ctest.log`。当前宿主无可用 Metal 设备 |
| macOS `e6d2207`，恢复后的 Editor Modular Release，Shader OFF | `cmake --build --preset macos-full --target PanguRendererTests --parallel 4`，`ctest --preset macos -j 1 --no-tests=error --output-on-failure -R MetalOverlay` | 五项模拟生命周期用例通过，GPU 图集回读跳过，3.53 秒 | `final-overlay-build.log`、`final-overlay-ctest.log`。实际设备图集回读待验 |
| macOS 手动 Editor 入口 | `/usr/bin/time -p cmake -P Tests/SceneGraph/InteractiveEditor.cmake` | 运行 2.25 秒，观察器预检返回 77，脚本退出 1 | `interactive-editor.log`。缺图形登录、辅助功能、屏幕录制权限、Metal 工具与设备 |
| macOS Game Modular Release | 按任务 12 配置和构建 Game 测试图。Shader ON 至缺工具点，Shader OFF 后列出并执行五项 Renderer 用例及 Metal 符号测试 | ON 配置通过，构建失败于 `PanguOverlayShaderCheck`。OFF 构建成功，四项最终链接通过，`Renderer.DesktopFrame` 因无 Metal 设备跳过，2621.81 秒。MetalAdapterSymbols 1/1 | `game-Modular-on-build.log`、`game-Modular-off-{list,ctest}.log`、`game-Modular-metal-symbols.log`、`game-Modular-mach-o.log`。四个 x86_64 Mach-O 各有一个 `_main` |
| macOS Game Monolithic Release | 同一 preset 串行切换 Monolithic，先尝试 Shader ON，再以 Shader OFF 列出并执行五项 Renderer 用例 | ON 同一目标缺 `metal`。OFF 构建成功，四项最终链接通过，`Renderer.DesktopFrame` 验证 Open 失败与退出后因无设备跳过，2499.79 秒 | `game-Monolithic-on-build.log`、`game-Monolithic-off-{list,ctest}.log`、`game-Monolithic-mach-o.log`。四个 x86_64 Mach-O 各有一个 `_main` |
| macOS 宿主至 iOS ARM64，Release Game Monolithic | `cmake --preset ios-arm64`，`cmake --build --preset ios-arm64 --target PanguGame`；以项目消费图构建 `OriginGameForGame` | Engine 静态库及 OriginGame 设备 Mach-O 最终链接通过。平台 2、minos 18.0、SDK 18.2 | `build.log`、`project-build.log`、`link-summary.log`。UIKit、QuartzCore、Metal 及 `_UIApplicationMain` 存在，导入、构建命令及符号未见 AppKit 或桌面 Overlay |

Editor OFF 首轮使用以下正则列出并执行 86 项。其中 Overlay 分支匹配 `MacOverlay.`。任务 8 提供模拟生命周期的历史证据，本轮的五项 `MetalOverlay.*` 来自 `e6d2207` 的独立复验。

```sh
selection='Mac(Metrics|Control|Native|Host|Text|Input|Gamepad|Overlay|Editor)[.]|^PanguSceneEditorFrontendTests[.]|^Renderer[.](Headless|SceneAssetDeployment|MetalAdapterSymbols)$|^SceneGraph[.]ProjectScene$|^Window[.](GameAcceptance|IndependentProject)$'
ctest --preset macos -N -R "$selection"
ctest --preset macos -j 1 --no-tests=error --output-on-failure -V -R "$selection"
```

两种 Game 测试图结束后以 `macos-tests` 恢复初始 Editor Modular Release、Shader 检查 OFF、Local Override OFF。五项缓存参数一致，见 `cache-before.log`、`cache-after.log` 与 `cache-restore.log`。Mac 的 `Renderer.DesktopFrame` 两轮均达到 AppKit/Metal 初始化并验证无可用设备时的诊断与退出，呈现仍待验。

### 整分支评审修复复验

源码提交 `33898fa5d45cd5c09a40b116593c51cc63129b70`。编辑器的关闭确认帧未呈现时，丢弃该帧的选择，保持 PIE 暂停，并于下一轮调用原生确认。合成回归覆盖连续跳帧、重复关闭、取消恢复及原生保存。macOS 窗口实际尺寸或缩放变化时会使 IME 候选坐标失效，位置字段拒绝连续符号。补足 AppKit 阻塞唤醒及模拟 Metal 提交等待断言。

- macOS Editor Modular Release，Shader OFF。独立编译、链接 `PanguEditor`、Window、前端测试及 Renderer 测试。修复前新增三项回归均按预期失败。修复后 59 项中 58 通过、0 失败、1 跳过。44 项编辑器前端、9 项可在当前会话运行的 MacNative 与 5 项模拟 MetalOverlay 全部通过，真实 GPU 图集读回因设备缺失跳过。
- Windows 和 Ubuntu 同一源码增量链接 `PanguEditor`，共享前端分别通过 46/46 和 43/43。三平台的测试图缓存内容前后相同，证据保存在各自 `Tests/Engine/Stage4FinalFix/`。
- 使用对应编译数据库执行定向静态检查并整理应用与原生回归夹具的声明。收尾复跑三平台定向组，结果同上。
- 此轮为定向复验。上节记录各历史源码树的全量、部署和实窗结果。真实 drawable 丢失后的对话框接管、登录桌面的模态交错、系统中文输入法及实体设备仍待实机验收。

### 待补验

- 在提供 `metal` 和 `metallib` 的 Mac 上执行 Editor Modular 的 Shader ON 全量 workflow，并实际运行 `Renderer.OverlayShaders`。核对输出字节码、修改 SRT 后的增量构建、Editor 清单及 Game 排除。再串行运行两种 Game 的 Shader ON 图和原生链接组。
- 在具备 Metal 设备、图形登录、辅助功能及屏幕录制权限的 Mac 上完成 `Window.GameAcceptance`、`Renderer.DesktopFrame`、原生 AppKit 用例与 GPU 图集回读。使用两种有效缩放，复核编辑、保存重开、PIE 焦点、正常失焦与最小化、关闭取消以及图集退役。
- 记录实体键鼠、真实系统中文输入法和跨应用粘贴。实体手柄保留型号、厂商、连接方式、输入范围、断连、普通重连及按住重连的原始报告，完成跨平台厂商对照。
- Ubuntu 首轮回归的全屏恢复请求出现一次失败回执。两次正式定向与同包连续复验均通过，偶发问题的根因和是否已消除仍未证实。

### 收尾归档

2026-12-24 经用户确认，归档上述补验条件后清理本计划的 SDD 临时目录及仅含 `plan-path` 的重复目录。已核对并保留 macOS 构建根下的 `Tests/Engine/Stage4FinalFix/`。终审修复已复审通过，Shader ON、实机 GPU、桌面交互及外设仍待验收。
