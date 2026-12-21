# Windows 原生窗口、输入与 D3D12 场景试玩第二阶段 Implementation Plan

**状态（2026-12-21）**　Windows 第二阶段实施、增量评审与本阶段验收已收尾，保留功能分支，尚未合并。17 项任务均已评审。设备矩阵中未通过或缺少实机条件的项目已单独登记，详见[最终收尾](#最终收尾)。下文各轮记录按当时的测试条件保留。

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在 Windows 上让独立 Game 和单窗口 SceneEditor 共用原生事件、窗口控制和输入会话，在 D3D12 下以实际项目证明启动、试玩、恢复和发布行为。

**Architecture:** Window 独占线程消息泵和原生窗口，Application 的桌面适配层把有序样本转换为 Input 事件并协调渲染。独立 Game 从部署目录读 Recipe，PIE 每次 Play 读源，两者用同一个会话封装推进 World。先在可测试的入口接通两条链路，再一起切换 OriginGame 与旧入口，避免中途丢失实窗交互。

**Tech Stack:** C++23、Clang、CMake 4.0、Ninja、Win32、Raw Input、IMM32、XInput、The Forge / D3D12、Dear ImGui、GoogleTest、CTest、PowerShell。

**Spec:** [跨平台窗口、输入系统与 SceneEditor 设计](../specs/2026-12-16-window-input-scene-editor-design.md)，执行前同时阅读本计划和规格。实现基线为 `main` 的 `5461cef`，与第一阶段功能分支 `28bd4db` 同树。复用[第一阶段验收](2026-12-18-input-mapping-cook.md#第一阶段验收记录2026-12-19)和 [Input 契约](../../../wiki/runtime/input.md)。下文保留实施步骤，实际验证范围见末尾验收归档。

## Global Constraints

- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[构建规范](../../../wiki/foundation/build-system.md)和[测试规范](../../../Tests/README.md)。保留 RTTI，禁用异常，跨库导出 `PG_*_API`，失败用 `[[nodiscard]] pg::Status` 或 `pg::Result<T>`，保存有所有权的错误上下文。新增及修改的 CMakeLists.txt 使用 `cmake_minimum_required(VERSION 4.0)` 并校验 Clang。
- `Pangu::Window` 与 `Pangu::Input` 互不依赖，均不依赖 Application、Renderer、ECS 或 ImGui。ECS 不依赖 Window 或 Input。Renderer 不依赖 Window。项目公开接口、Core 与资源没有平台类型。一个真实 Runtime Module 一个 STATIC/SHARED 库，产物名不含平台名。
- 每个图形宿主会话在主线程使用一个事件泵。Window 持有 HWND，Application 只向 Renderer 传内部借用。一个编辑器窗口、一个 Renderer 会话，预览和试玩 World 隔离。原生操作只在主线程执行。关闭获准后先解除渲染绑定并回收在途工作，再销毁窗口。
- 一台宿主一个 `input::InputSystem`，每条设备事件只 Submit 一次。先按窗口和焦点选接收者，再求值。Sequence 按接收顺序分配，不能按 Timestamp 重排或合并原始事件。键鼠和手柄共用游戏焦点。逻辑坐标原点左上、X 向右、Y 向下，帧缓冲用物理像素，相对移动不重复应用 DPI 缩放。
- 复用 `input::LoadSources/LoadRecipes`、`OpenSession`、`InputSystem::SetFocus/SetSuspended/LoseCapture` 和 `app::AdvanceInputSimulation`。校验所有登记映射，包括未激活项。Game 禁止回读源 JSON，PIE 不热换。保持每个集合占一项声明、每次注册最多 256 项、一个持久键一个所有者。会话结束前保护所有者。
- 原始事件、变化和动作快照只在同步 Progress 内借用。State 轴按分量限幅到 `[-1, 1]`，Delta 不按单位幅度截断。跨入口对照用同一事件、焦点、映射请求、优先级和步边界，浮点轴绝对误差 `1e-5F`。保留已有七类取消和首次结束语义。
- Windows Game 覆盖 Modular、Monolithic，Editor 为 Modular。HEADLESS、Cook、纯输入目标均不得编译或加载 Window 实现、链接 Window 或引入图形依赖。工具可编译纯值定义。无图形启动不创建原生窗口，不要求显示器。保留原有 Application 公开 Renderer 依赖的边界，独立无窗口项目只选底层能力。
- 本期只接 Windows 原生桌面。保留其他宿主的构建和既有推进语义。Wayland/Vulkan、macOS/Metal、Android、iOS 原生交付分别在阶段 3–6。暂不做独占全屏、多窗口、多显示器管理、用户重绑、录制回放、触摸模拟按键、Action 回调或移动编辑器。

## Review Focus

1. 捕获提交后失焦并在同一帧重获焦点，旧请求仍须拒绝。旧平台确认不得解除新捕获（Task 6、7）。
2. DPI 改变与模式切换交错，窗口实际尺寸可能与请求不同。恢复窗口化要保留原位置和逻辑内容尺寸，指针命中只缩放一次（Task 3、7、12）。
3. 输入法组合中出现 E、Escape、代理对和重复提交消息，文本只提交一次，不能触发门或编辑器快捷键（Task 4、12）。
4. 失焦、最小化与断连集中到一次泵送，首次取消原因不能丢失，暂停期间的位移和重连时的按住状态不能重放（Task 5、8）。
5. Play 失败、Stop 繁忙和再次 Play 连续发生，旧会话不能泄漏、提前卸载插件或覆盖未保存文档（Task 11、14）。

---

## 文件布局与执行约定

路径相对仓库根，花括号逐项展开。`W/` = `Source/Runtime/Window/`，`A/` = `Source/Runtime/Application/`，`D/` = `Source/Runtime/Application/Private/Desktop/`，`H/` = `Source/Runtime/ProjectHost/`，`F/` = `Source/Editor/SceneEditor/Frontend/`，`G/` = `Projects/OriginGame/`，`B/` = `BuildTools/PanguBuildTool/Private/`，`T/` = `Tests/Window/`，`S/` = `Tests/SceneGraph/`。正文省略的 `pg::` 是命名空间前缀，`Status`、`Result` 均来自 pg。

| 位置 | 职责与接线 |
| --- | --- |
| W/Public、W/Private/Win32 | 平台无关的值、窗口所有权与能力、Win32 消息和命令。私有平台头只由图形宿主适配层使用。 |
| A/Public、A/Private、D/ | 可复制的请求端点，串行状态机、平台事件翻译、图形宿主与游戏会话。Windows 专有实现集中在 D/，纯值请求和 World 桥保持可跨平台编译。 |
| H/、B/、cmake/ | 构建期解析项目、传递运行描述、按宿主解析命令行和定位资源。配置逻辑放 C++，CMake 只接线。 |
| F/、G/ | Frontend 管理编辑器路由、ImGui、Play、关闭和恢复。Core 继续管文档与 World。OriginGame 只登记和查询动作。 |
| T/、Tests/Input、S/、Tests/Renderer、G/Tests | 纯策略、伪平台、真实宿主、双模式部署及实窗观测。沿用现有 CTest 工作目录、Job 所有权和 XML 校验。 |

**任务顺序。** Task 1–5 定义模块、配置与原生采样，Task 6–9 定义请求、会话与表面，Task 10、11 分别验证 Game 和 PIE，Task 12 处理 UI，Task 13–15 完成项目登记、切换和清理，Task 16–17 验收产物与实窗。正式执行在包含本计划且与上述代码基线一致的功能分支上进行。计划末尾的阶段验收和归档由整体验收负责人执行。

**链接边界。** `D/RequestQueue.cpp`、`D/GameInput.cpp` 和复用 Renderer 的通用表面逻辑编入 Application，不含 Window 或 Win32 头。其余 Windows 宿主适配文件由 `cmake/PanguApplication.cmake` 中的 `pangu_attach_desktop_adapter(target)` 用 PRIVATE 源和依赖编进图形入口目标、Frontend 或宿主测试。每个最终二进制只编一份，按需区分 Game 和 Editor 的源。Monolithic 的 `PanguGameHostSupport` 已经封装入口对象，消费方不再次编译。共用私有头跨 DLL 的实现须导出，Windows 私有头路径不能以 PUBLIC/INTERFACE 传播；纯值设置可单独以构建期 include 路径消费。只在实际图形宿主注册 Window，禁止将其添加到 Application 的全平台驻留依赖。测试和生产对相同入口采用同一组源码。

**统一操作。** 下面的函数在仓库根的 PowerShell 中定义。每个任务的测试步骤给出夹具内的关键断言，局部变量由该步所列轨迹产生。每次增加翻译单元同时更新所属 CMakeLists.txt 或上述适配器函数，新增 CMake 标识符遵守 [命名规范](../../../wiki/foundation/cmake-naming.md)，更新编译图后先执行 `Initialize-WindowTests`。新测试应先接入，接口缺失时对应的编译或链接错误是预期红灯，零匹配、无关配置错误和未运行不计。含严格 Git 锁的独立工程在干净的本地检查点上验证，先单独提交红灯用例，再提交实现并复验。保持默认锁，禁止为了绿灯改变时限或跳过用例。

```powershell
function Initialize-WindowTests {
    cmake --preset windows-tests -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
    if ($LASTEXITCODE) { throw '配置失败' }
}
function Invoke-WindowCheck([string]$Filter, [string]$Target = 'PanguTestsFull') {
    cmake --build --preset windows-full --target $Target
    if ($LASTEXITCODE) { throw '构建失败' }
    ctest --preset windows-full -j 1 -R $Filter --no-tests=error --output-on-failure
    if ($LASTEXITCODE) { throw '测试失败' }
}
Initialize-WindowTests
```

Task 1、2、3 依次建立以下三个目标。新单测目标 `PanguWindowTests`（area window、unit、fast），宿主集成目标 `PanguDesktopHostTests`（area application、integration、precommit），实窗目标 `PanguWindowNativeTests`（area window、system、full、requires.window），用 `pangu_register_gtest` 和 `pangu_stage_host_runtime`。仅 Win32 图注册原生测试。私有纯逻辑在目标内直接编入同一源码或通过现有私有导出头访问，禁止从 SHARED 假定未导出符号可见。每步绿灯均要求列出的新用例全部被发现、零失败、零意外跳过。每个任务提交前对改动的自有 C++ 执行 `clang-format --dry-run --Werror <文件>`、`clang-tidy -p Build/Windows/Tests/Engine <翻译单元>`，工具和独立项目改用实际消费图的数据库。仅暂存本任务列明文件、对应目标接线及本计划勾选，执行 `git diff --cached --check` 和 `git diff --cached --stat` 后按所列标题提交。临时日志统一放在 `.superpowers/sdd/2026-12-19-windows-window-input-d3d12/`，正式用例不得读取它。

## 分阶段任务

### Task 1: 独立 Window 模块与无图形边界

**Files:** 新增 `W/CMakeLists.txt`、`W/Public/{WindowModule,WindowTypes}.h`、`W/Private/WindowModule.cpp`、`T/{CMakeLists.txt,WindowModuleTests.cpp}`。修改根 `CMakeLists.txt`、`Tests/CMakeLists.txt`、`Tests/Input/{IndependentProject,HeadlessDependencies}.cmake`、`Tests/Renderer/Acceptance/{BuildProject,Headless}.cmake`。

**Interfaces:** 消费现有 `pangu_module_library_type`、`pangu_configure_module`、`pangu_export_module_query`。新增 `pg::window::kWindowModuleId`（字节按十六进制 `6e99329f572e469099a095b57e07939b` 顺序）、`PG_WINDOW_API const module::ModuleDefinition* QueryWindowModule() noexcept`。纯值头定义 `enum class Mode { kWindowed, kBorderless }`、`struct Extent { std::uint32_t Width, Height; }`、`struct Point { float X, Y; }`、`struct Settings { std::string Title; Extent Content; Mode Display; bool Resizable; }`。Extent、Point、Settings 提供值相等比较。

- [x] **红灯用例** 在 `WindowModule.Identity` 断言 `EXPECT_EQ(QueryWindowModule()->Descriptor.Id, kWindowModuleId)`，检查版本主号 1 及唯一 Module 依赖。保留两套 headless 夹具已有的 Window 拒绝规则，补充仅包含 Window 头、仅产生平台导入和仅在运行时加载模块的负对照。对拒绝器分别断言返回失败并包含违规文件名。
- [x] **验证红灯** `Invoke-WindowCheck 'PanguWindowTests[.]WindowModule[.]' PanguWindowTests` 应缺少 Window 定义。
- [x] **实现** 按 Input 的模块模式建立 `PanguWindow`、`Pangu::Window`、`PG_WINDOW_API`，只链接 Module 与必要基础层。在 Windows 的根图、`engineModules` 及 SDK 导出集合纳入目标；不在其他平台制造空实现。确认公共值头仅含标准库。此时不让既有 Application 或 Headless 必选 Window。
- [x] **验证绿灯** 重跑红灯命令，再在干净提交上执行 `Invoke-WindowCheck '^(Input[.]IndependentProject|Renderer[.]Headless)$'`，两项通过并核对独立项目两种模式的实际头依赖、链接命令和加载模块。
- [x] **提交** `git commit -m "feat: 建立独立窗口模块并校验无窗口依赖边界"`

### Task 2: 项目窗口配置、运行描述和 Game 参数

**Files:** 新增 `B/WindowSettings.{h,cpp}`、`H/DesktopLaunch.{h,cpp}`、`T/LaunchTests.cpp`、`Tests/BuildTools/PanguBuildTool/WindowSettingsTests.cmake`。修改 `B/ProjectManifest.{h,cpp}`、`BuildTools/PanguBuildTool/CMakeLists.txt`、`cmake/{PanguPlugins,PanguProjectRun,WriteProjectRun,PanguApplication}.cmake`、`cmake/{DeployProjectGame.cmake.in,PanguProject/CMakeLists.txt}`、`H/{CMakeLists.txt,LinkedGame.cpp.in,ProjectSelection.h,ProjectArguments.h,Main.cpp,ProjectLaunch.h,ProjectLaunch.cpp}`、`T/CMakeLists.txt`、`Tests/BuildTools/PanguBuildTool/CMakeLists.txt`、`Tests/BuildSystem/ProjectContracts/Incremental.cmake`。

**Interfaces:** 工具在 `pg::build::project` 增加 `std::expected<window::Settings, std::string> ParseWindowSettings(const toml::table& root)`。宿主 `pg::project` 增加 `GameArguments`（Project、Scene 两个 filesystem 路径和可选 Width、Height、Display）、`Result<GameArguments> ParseGameArguments(std::span<const std::wstring_view> args, std::string& error)`、`Result<window::Settings> ResolveWindow(const window::Settings& project, const GameArguments& args, bool supportsBorderless, std::string& warning)`。新增 `ProjectSelection::Window` 和 `ProjectSelection::Input`（`input::InputManifest`）。参数从 Windows 图形 Game 的 wmain 传至 `int LaunchGame(const GameArguments& args)`，保留现有 Launch、LaunchEditor。

- [x] **红灯用例** `WindowLaunch.Precedence` 用项目 1280×720、不可调整、命令行 `--height 600 --fullscreen` 验证 `EXPECT_EQ(actual.Content, (window::Extent{1280, 600}))`、`EXPECT_FALSE(actual.Resizable)`。再次启动无覆盖应回到项目值。缺表默认为 `Pangu Application`、720×480、Windowed、true。无边框不可用时 `EXPECT_EQ(actual.Display, window::Mode::kWindowed)` 且有警告。
- [x] **红灯用例** `WindowLaunch.InvalidFields` 与根图 `Window.Settings`（在 T/CMakeLists.txt 注册，工具独立图名 `WindowSettings`，均执行 WindowSettingsTests.cmake） 分别通过真实命令行解析器和 `PanguBuildTool projects --engine-root <root> --project <Project.toml>` 拒绝错误类型、零、负数、溢出、缺值、重复或冲突模式、未知模式和字段；`EXPECT_NE(error.find("width"), std::string::npos)`。测试中文标题、空格、引号及参数后紧跟无值模式开关。保留 `--project`、`--scene` 和 Editor 的独立语法。模式开关只接受 `--windowed`、`--fullscreen`，不可同时出现。
- [x] **验证红灯** `Invoke-WindowCheck 'WindowLaunch[.]|^Window[.]Settings$'` 应缺少解析入口或错误地接受非法表。
- [x] **实现解析** `WindowSettings.cpp` 只接受 `title,width,height,mode,resizable`，宽高须落在 `1..INT32_MAX`，模式字符串固定为 `Windowed`、`Borderless`。先校验项目，再逐字段应用 CLI，最后按能力回退。编辑器使用自己的设置。输入映射沿用现有登记解析，不扫描目录。工具只包含纯值头，更新缓存失效清单和独立工具镜像。
- [x] **实现传递** 将规范化 `window`、`assets.inputMappings[{id,path}]`、`input.initialMappings[{id,priority}]` 从 `projectDescription` 传给 `Project.run.json` 和 Monolithic 的 `LinkedGameSelection()`。使用相同的无异常 JSON 解码 `Status ReadDesktopSettings(std::string_view json, ProjectSelection& out, std::string& error)`，保留登记和初始顺序，输入部分只携带 ID、相对路径及优先级。不把仅供打包使用的 sourceMember 传给运行时。保持开发描述 sourceRoot 的归属检查，正式包移除机器源路径。链接描述以 UTF-8 字节数组生成，避免把标题拼进 C++ 字面量。包内描述与链接身份或登记不符须拒绝，Monolithic 缺少整份包描述时保留链接默认值，Modular 无法解析项目时按现有入口失败；旧项目无登记可启动。两种编译路径都接入 DesktopLaunch.cpp，含 `PanguGameHostSupport`。仅 Windows 图形相关宿主依赖这些头。
- [x] **验证绿灯** 重跑红灯命令与 `Invoke-WindowCheck 'Input[.]Cook|EditorHost[.]LaunchModes|ProjectPathCanBeginWithDashes'`。用 `WindowLaunch.RoundTrip` 断言 `EXPECT_EQ(linked.Input.InitialMappings.at(0).Priority, -7)`，两份描述解码相同且不改变 Project.toml。
- [x] **提交** `git commit -m "feat: 传递桌面窗口设置与项目输入登记"`

### Task 3: Win32 窗口、单一消息泵与实际尺寸

**Files:** 新增 `W/Public/Window.h`、`W/Private/Win32/{Window.cpp,WindowState.h,MessagePump.cpp,NativeView.h,Metrics.cpp}`、`T/{WindowMetricsTests,NativeWindowTests}.cpp`。改 `W/CMakeLists.txt`、`T/CMakeLists.txt`。旧平台入口在 Task 14 切换。

**Interfaces:** 使用 Task 1 的 Settings、Extent。新增 `window::Window`（不可复制，私有实现），`Status Open(const Settings& settings, Role role, EventSink& sink)`、`Status Pump()`、`Status Wait(std::chrono::milliseconds maximum)`、`Metrics Current() const noexcept`、`Status Close()`、`Result<DialogChoice> ConfirmUnsaved(std::string_view message)` 和 `Status ShowError(std::string_view message)`。DialogChoice 取 kSave、kDiscard、kCancel，供编辑器图形不可用时继续确认。Role 取 `kGame/kEditor`。Metrics 包含 `std::uint64_t Id`、`Extent Content, Framebuffer`、`float Scale`、`Mode Display`、`bool Focused, Minimized`。私有 `window::detail::NativeView BorrowNative(const Window& window) noexcept` 仅暴露借用的 HWND。EventSink 定义 `virtual Status OnWindow(const WindowEvent& event) = 0`，私有 `window::detail::NativeEventSink : EventSink` 增加 `virtual Status OnMessage(const NativeMessage& message) = 0`。`struct WindowEvent` 拥有 `std::uint64_t NativeGeneration`、Metrics 快照、种类（关闭请求、聚焦、失焦、最小化、恢复、尺寸、DPI、丢捕获、表面失效）及单调时间；NativeMessage 的 HWND、UINT、WPARAM、LPARAM 只在处理当前消息期间借用。

- [x] **红灯用例** `WindowMetrics.ClientUnits` 以 144 DPI 和实际 1500×900 像素验证 `EXPECT_EQ(m.Content, (Extent{1000, 600}))`、`EXPECT_FLOAT_EQ(m.Scale, 1.5F)`，客户点 (300,150) 得 (200,100)，零像素不除零。`NativeWindow.CloseIsAdvisory` 发送 WM_CLOSE 后 `EXPECT_TRUE(IsWindow(handle))`，再次泵送能继续接收输入。
- [x] **验证红灯** `Invoke-WindowCheck 'WindowMetrics[.]|NativeWindow[.]'` 应缺窗口实现。
- [x] **实现窗口** 注册类名 `PanguApplication`、`PanguSceneEditor`，保留编辑器标题 `Pangu Scene Editor` 和 1120×720 逻辑内容尺寸。创建前启用 Per-Monitor V2，已设定时核实有效 DPI 上下文。使用 AdjustWindowRectExForDpi，从 GetClientRect 和窗口 DPI 回读，处理 [WM_DPICHANGED](https://learn.microsoft.com/en-us/windows/win32/hidpi/wm-dpichanged) 的建议矩形，按统一舍入规则计算逻辑尺寸。不可调整窗口取消调整边框和最大化，允许系统限制尺寸。
- [x] **实现事件泵** Window 记录创建线程，跨线程调用在进入 Win32 前失败。Open 在创建 HWND 前绑定借用的 sink，调用方保证它活到 Close 完成，消息泵之外由同步命令触发的回调也按相同顺序进入队列。按 nativeGeneration 标识窗口实体，销毁并重新创建时必须递增。统一 PeekMessage、TranslateMessage、DispatchMessage 与等待，WM_CLOSE 只通知宿主，不 PostQuitMessage 或销毁。平台回调不可重入推进 World。创建、执行命令和嵌套 WndProc 期间也要保序，持久化前复制原生临时数据，不能排队裸 LPARAM。保存首个分派错误，正确处理外部 WM_QUIT。等待最迟每 16 ms 返回一次处理命令和手柄，允许消息提前唤醒。
- [x] **验证绿灯** 重跑上述筛选。补 `NativeWindow.OrderAndThread`，验证失焦先于紧随的按键、主线程 Open 后来自工作线程的 Pump 被拒、重复关闭不重复释放；`EXPECT_EQ(callbackThread, creatingThread)`。
- [x] **提交** `git commit -m "feat: 实现主线程原生窗口与有序消息泵"`

### Task 4: 键鼠、相对移动与中文输入法

**Files:** 新增 `D/{DesktopEvents.h,Win32Input.h,Win32Keyboard.cpp,Win32Pointer.cpp,Win32Text.cpp}`、`W/Private/Win32/TextInput.cpp`、`T/{KeyboardPointerTests,TextInputTests}.cpp`。改 `W/Public/Window.h`、`W/Private/Win32/{NativeView.h,MessagePump.cpp}`、`W/CMakeLists.txt`、`cmake/PanguApplication.cmake`、`T/CMakeLists.txt`。

**Interfaces:** `app::detail::DesktopEvent = std::variant<window::WindowEvent, input::Event>`，`DesktopEvents::Drain()` 返回 `std::vector<DesktopEvent>`，`void DesktopEvents::Push(DesktopEvent event)` 按序追加。该对象实现 Task 3 的两个接收接口，原生输入在回调内用 `Status TranslateMessageInput(const window::detail::NativeMessage& message, const window::Metrics& metrics, DesktopEvents& events)` 解码；组合与按键状态归当前 DesktopEvents。Window 增加 `Status SetTextInput(bool enabled, Point caret, float lineHeight)`，参数为逻辑单位，供 Frontend 设置输入上下文和候选位置。建立 pangu_attach_desktop_adapter，仅在 Windows 图形目标私有链接 Window 和输入适配器所需平台库，公共头不传递原生头。

- [x] **红灯用例** `DesktopKeys.PhysicalAndLogical` 以扫描码 `0x12`、布局字符 `U'é'`、重复和释放验证 `EXPECT_EQ(key.Physical, input::PhysicalKey::kE)`、`EXPECT_EQ(std::get<char32_t>(key.Logical), U'é')`、`EXPECT_TRUE(repeat.Repeat)`。覆盖扩展键、左右修饰键、未知码和系统键。
- [x] **红灯用例** `DesktopPointer.LogicalAndRaw` 在 150% 下断言 `EXPECT_FLOAT_EQ(position.X, 200.F)`、`EXPECT_FLOAT_EQ(delta.X, 300.F)`，另测负坐标、五键、半格滚轮、水平滚轮及合成鼠标过滤。`DesktopText.CompositionExactlyOnce` 组合“中😀”后断言 `EXPECT_EQ(selection.Caret, 7U)`、`EXPECT_EQ(commits, 1U)`，IME 使用的 E、Escape 不进快捷键或游戏动作。
- [x] **验证红灯** `Invoke-WindowCheck 'Desktop(Keys|Pointer|Text)[.]' PanguDesktopHostTests` 应缺翻译入口。
- [x] **实现键鼠** 以键盘用法页映射扫描码和扩展位到现有 PhysicalKey，逻辑键按当前布局确定，字符提交走文本事件。键盘和鼠标分别用 DeviceId 1、2；绝对位置取有符号客户点除以事件当时 Scale。滚轮按 120 单位一格。相对移动只读 [WM_INPUT](https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-input) 的真实相对样本，保留默认清理，禁止同时从绝对位置差值重复生产 Delta。所有事件沿用宿主单调时钟，WindowId 对应窗口，Sequence 留给 InputSystem。
- [x] **实现文本** 在当前 HWND 维护 IME 关联、组合、结果和选区。按 [WM_IME_COMPOSITION](https://learn.microsoft.com/en-us/windows/win32/intl/wm-ime-composition) 标志读取有效 UTF-16，转换到拥有型 UTF-8 和字节偏移；组合结果和普通 WM_CHAR 各有单一提交路径，不能用字符串相等去重合法重复输入。组合结束、失焦和切换文本目标时清空预编辑和未配对代理项。保留 `KeyEvent::ConsumedByIme`，键盘快捷键和焦点切换必须检查它。不可用输入法返回明确能力状态。
- [x] **验证绿灯** 重跑筛选，补 `DesktopText.TwoEqualCommitsAndCancel`，连续两次真实提交“中”得 `EXPECT_EQ(commits, 2U)`，取消只结束组合，失焦后旧低代理不与新输入拼接。
- [x] **提交** `git commit -m "feat: 标准化键鼠事件和中文输入法组合"`

### Task 5: 标准手柄与连接快照

**Files:** 新增 `D/{GamepadSource.h,Win32Gamepad.cpp}`、`T/GamepadTests.cpp`；改 `D/DesktopEvents.h`、`cmake/PanguApplication.cmake`、`T/CMakeLists.txt` 和 `wiki/runtime/input.md`。

**Interfaces:** `app::detail::PadSample` 保存连接状态、按钮位、两个完整摇杆、两个扳机和可得的设备信息。`GamepadSource::Read(std::uint32_t slot)` 返回 `Result<PadSample>`，可注入确定样本。`GamepadPump::Poll(GamepadSource& source, DesktopEvents& events)` 返回 Status。每个图形宿主只持有一份 pump。

- [x] **红灯用例** `DesktopPad.HeldReconnect` 输入未连接、按住 A 且右摇杆偏转时连接、相同采样、回中释放、重新按、拔出、同槽位按住重连。断言 `EXPECT_EQ(first.PressCount(interact), 0U)`、`EXPECT_EQ(next.PressCount(interact), 1U)`、`EXPECT_TRUE(lost.Canceled(interact))`，重连须再释放。两个手柄同时持有时只断开一个仍 Held。
- [x] **验证红灯** `Invoke-WindowCheck 'DesktopPad[.]' PanguDesktopHostTests` 应缺手柄采样。
- [x] **实现** Windows 图形适配层用 [XInput 标准状态](https://learn.microsoft.com/en-us/windows/win32/api/xinput/ns-xinput-xinput_gamepad)，按槽位 0–3 轮询，DeviceId 为 16 加槽位，WindowId 空。首次连接只交付含当前 Controls 的 DeviceConnectedEvent，拔出只交付一次 DeviceDisconnectedEvent。每次泵送后按槽位、按钮枚举、左右扳机、左右摇杆顺序追加变化，摇杆每次交完整 XY。A/B/X/Y 对应 FaceSouth/East/West/North，映射肩键、摇杆按键、方向、Start、Back；不猜测保留位或厂商，Guide 不可用时明确不支持。正负摇杆分别按 32767/32768 归一到端点，扳机除以 255，死区和迟滞只在 Input 求值。断开与 API 错误分开处理，空闲等待仍能发现热插拔。
- [x] **验证绿灯** 重跑筛选和 `Invoke-WindowCheck 'InputLifecycle[.]|InputAxis[.]|Input[.]IndependentProject'`。`DesktopPad.AxisSample` 验证 `EXPECT_EQ(stickSamples, 1U)` 和双端点。确认 Input 自身未导入 XInput，列出实机校准须记录的原始漂移、死区、型号和驱动，实测前保持第一阶段默认值。
- [x] **提交** `git commit -m "feat: 接入标准手柄与热插拔起始状态"`

### Task 6: 工作线程请求与主线程接纳

**Files:** 新增 `A/Public/WindowRequests.h`、`D/{RequestQueue.h,RequestQueue.cpp}`、`T/RequestQueueTests.cpp`。改 `A/CMakeLists.txt`、`T/CMakeLists.txt`。

**Interfaces:** 在 `pg::app` 新增纯值 `SetTitle{std::string Title}`、`SetContentSize{std::uint32_t Width, Height}`、`SetDisplayMode{bool Borderless}`、`SetMouseCapture{bool Enabled}`、`SetRelativeMouse{bool Enabled}`、`ExitGame{}` 组成的 `WindowCommand` variant。可复制的 `WindowRequests::Submit(WindowCommand command) const` 返回 `Result<WindowRequest>`；票据拥有自己的结果，`std::uint64_t WindowRequest::Id() const noexcept`、`RequestState WindowRequest::State() const noexcept`、`std::string WindowRequest::Diagnostic() const` 可跨线程查询。状态为 kPending、kSucceeded、kRejected、kUnsupported、kFailed、kCanceled。私有 `detail::RequestQueue::Begin(bool pie)` 返回本次会话的 WindowRequests，`void Update(const WindowPolicy& policy)`、`std::vector<PendingCommand> TakeReady()`、`void Finish(std::uint64_t id, RequestState state, std::string diagnostic)`、`void End()` 仅由主线程调用。PendingCommand 保存 Id、WindowCommand 和提交时的 WindowPolicy，所有命令类型和结果固定在 A/Public/WindowRequests.h；默认 WindowRequests 未绑定，Submit 返回明确错误。WindowPolicy 保存活动、持焦、窗口化、切换中、可调整、功能支持、会话/表面/焦点代次。

- [x] **红灯用例** `WindowRequests.WorkerAndMerge` 在工作线程提交标题 A、B、退出，主线程执行前 `EXPECT_NE(a.Id(), b.Id())`、`EXPECT_EQ(a.State(), RequestState::kCanceled)`，仅 B 与退出保留原序。以线程屏障代替 sleep。验证 End 后旧票据仍可查、旧端点不能操作新会话。
- [x] **红灯用例** `WindowRequests.FocusEpoch` 提交捕获后依次失焦、重获，`EXPECT_EQ(capture.State(), RequestState::kRejected)`、`EXPECT_EQ(nativeCalls, 0U)`。Stop 再 Play 得 kCanceled。PIE 标题、尺寸和模式均拒绝，失焦时释放允许；全屏、待进入和待退出全屏的尺寸修改均 kRejected，窗口化不支持调整时为 kUnsupported。
- [x] **验证红灯** `Invoke-WindowCheck 'WindowRequests[.]' PanguDesktopHostTests` 应缺请求接口。
- [x] **实现** 用互斥保护当前策略、单调非零 ID 和待处理记录。端点绑定会话，票据共享独立终态，宿主结束后不留裸指针或无限历史。Submit 只复制数据和检查已发布策略，语法或权限拒绝返回有状态票据。接受模式切换时立即设置切换屏障。只合并同一帧未执行的同类有效设置，退出永不被覆盖；无效请求不取代先前有效请求。主线程按序取出，每条原生调用前再次查策略，锁外调用，终态只写一次。会话失效优先 Canceled，权限变化 Rejected；获取鼠标控制还要比较提交时焦点代次。End 取消全部未完成项，唤醒等待中的主线程。
- [x] **验证绿灯** 重跑上述筛选，补 `WindowRequests.SwitchBarrier` 验证 `EXPECT_EQ(resizeDuringReturn.State(), RequestState::kRejected)`，窗口化确认后新提交才可接纳。验证在途命令不会被待执行合并改写。
- [x] **提交** `git commit -m "feat: 为游戏提供可跨线程查询的窗口请求"`

### Task 7: 真实窗口控制、确认和迟到纠正

**Files:** 新增 `W/Private/Win32/{WindowCommands,PointerControl,Clipboard}.cpp`、`D/{WindowController.h,WindowController.cpp}`、`T/{WindowControllerTests,NativeControlTests}.cpp`。改 `W/Public/{WindowTypes,Window}.h`、`W/Private/Win32/{WindowState.h,MessagePump.cpp}`、`D/{RequestQueue.h,RequestQueue.cpp,DesktopEvents.h}` 及对应目标清单。

**Interfaces:** Window 自有 `Control` 值描述标题、内容尺寸、Mode、捕获、相对模式；`Capabilities` 按项报告可用性，`CursorShape` 至少覆盖箭头、文本、手型、横纵和两种对角缩放、禁止；`Status Window::Apply(std::uint64_t token, const Control& control)`，`Capabilities Window::Supported() const noexcept`，`Status SetCursor(CursorShape shape, bool visible)`、`Result<std::string> ReadClipboard()`、`Status WriteClipboard(std::string_view text)`。WindowEvent 增加确认载荷 `Confirmation{Token, Actual, Outcome}`（实际 Metrics，平台成功、失败或不支持）。Application 私有 `Status WindowController::Drain()`、`Status OnConfirmation(const window::Confirmation& confirmation)`、`Status RevokePointer()`，构造时借用 RequestQueue 与可替换的 `WindowDriver`（Apply、Current、Supported 与 Window 同签名）。每个 token 绑定提交时的请求和代次。

- [x] **红灯用例** `WindowControl.DelayedAck` 伪驱动延迟确认 1280×720，实际只得 1200×680。确认前 `EXPECT_EQ(ticket.State(), RequestState::kPending)`，确认后 `EXPECT_EQ(actual.Content.Width, 1200U)`。切换过程中触发 144 DPI 更新和调整失败，窗口化恢复使用原逻辑尺寸与位置。验证发起线程和执行线程不同，后者为打开窗口的线程。
- [x] **红灯用例** `WindowControl.LateCapture` 平台受理后失焦、再获焦并成功新捕获，最后旧成功与旧失败各到达一次。断言 `EXPECT_EQ(old.State(), RequestState::kCanceled)`、`EXPECT_TRUE(driver.Captured())` 和新授权未被旧结果释放。无新授权时旧成功必须纠正为释放。重复同样序列覆盖相对模式、Stop 和旧表面。
- [x] **验证红灯** `Invoke-WindowCheck 'WindowControl[.]|NativeControl[.]'` 应缺 Apply 或确认处理。
- [x] **实施窗口命令** 首次从窗口化进入无边框前保存 placement、样式和逻辑客户尺寸，按当前显示器矩形调整；重复全屏不改备份。回到窗口化按当前 DPI 恢复，失败尝试还原旧状态并回读。尺寸以实际客户区为准。标题、样式、鼠标状态均按平台实际结果确认，不能只凭 API 受理。处理同步重入通知、无变化命令和无回执失败，不能把无关 WM_SIZE 当成功。窗口能力、UTF-8 剪贴板和光标形状均有失败路径。
- [x] **实施权限与恢复** 按 Task 6 在每次调用前复核，模式未决时串行后续模式请求；成功、失败和取消均释放对应屏障。请求执行前丧失权限为 Rejected，已发给平台且未确认的鼠标获取在失焦时立即记 Canceled。失焦、捕获丢失、暂停、Stop 时清除属于旧持有者的捕获、ClipCursor、相对模式及隐藏状态，避免主动释放递归触发二次取消。迟到指针结果按当前授权核对并纠正实际状态，旧回执永不改变新票据。状态设置与退出分路，退出交宿主处理。独立 Game 同样校验真实窗口焦点，失焦时不得抢回系统捕获。新增 `WindowController::TakeExit() noexcept` 返回 bool，宿主消费后不再执行本会话普通请求。退出请求在 Game 进入有序退出或 PIE 进入 kStopping 时标记 kSucceeded，End 只取消其他未完成请求。
- [x] **验证绿灯** 重跑筛选。`NativeControl.RoundTrip` 用本进程窗口切换两次，断言 `EXPECT_EQ(restored.Display, Mode::kWindowed)` 且系统允许时原位置、逻辑尺寸误差不超过 1 单位，记录平台限制。补原生捕获/释放与剪贴板适配器失败测试，使用隔离替身验证剪贴板写入，避免改动用户内容。
- [x] **提交** `git commit -m "feat: 按窗口实际状态确认显示与鼠标控制请求"`

### Task 8: 统一宿主路由、暂停和输入会话

**Files:** 新增 `D/{DesktopInput.h,DesktopInput.cpp,GameInput.h,GameInput.cpp}`、`T/DesktopInputTests.cpp`。改 `A/{Public/WorldInput.h,Private/WorldInput.cpp,Public/GameEntry.h,Private/GameEntry.cpp}`、`Tests/Input/WorldInputTests.cpp` 及对应目标清单。

**Interfaces:** `app::detail::DesktopInput` 拥有唯一 InputSystem 和可选编辑器 ContextId；`Status Dispatch(const DesktopEvent& event, std::optional<input::ContextId> receiver)`、`Status Focus(std::optional<input::ContextId> owner)`、`Status Suspend(PauseReason reason, bool value)`（PauseReason 为 kMinimized、kCloseConfirmation）、`input::InputSystem& System() noexcept`。借用系统的 `app::detail::GameInput` 持有 InputSession、RequestQueue，提供 `Status Start(const engine::EngineHost& host, input::InputSystem& system, const input::MappingBundle& bundle, bool pie)`、`input::ContextId Context() const noexcept`、`WindowRequests Requests() const`、`RequestQueue& Queue() noexcept`、`void BeginStop()`、`void FinishStop()`。给 `app::SimulationInput` 追加可复制的 `WindowRequests Requests`，保留四参入口，新增 `Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds, input::InputSystem& system, input::ContextId id, WindowRequests requests) noexcept` 与 `GameEntry::AdvanceInput(double deltaSeconds, input::InputSystem& system, input::ContextId id, WindowRequests requests) noexcept` 返回相同类型。

- [x] **红灯用例** `DesktopInput.FocusThenSuspend` 从已交付的 E 和鼠标按住开始，一次泵送依次丢捕获、失焦、编辑器 E、最小化、手柄断连重连、位移。恢复首步 `ASSERT_EQ(step.Changes().size(), 2U)`，顺序 CaptureLost、FocusLost，`EXPECT_TRUE(step.RawEvents().empty())`，次步无重复。普通失焦对照保留之前的原始事件和 Delta。
- [x] **红灯用例** `WorldInputStep.WorkerRequest` 在同步步内复制 Requests 到工作线程提交，`EXPECT_EQ(nativeCalls, 0U)` 直到主线程安全点；退出 Progress 后 `EXPECT_FALSE(ReadSimulationInput(world))`。拒绝推进后下一有效步只收到一次按下。
- [x] **验证红灯** `Invoke-WindowCheck 'DesktopInput[.]|WorldInputStep[.]WorkerRequest'` 应缺少宿主接口。
- [x] **实施路由** 先处理 WindowEvent 对应的焦点、暂停、捕获、授权代次，再投递其后的设备事件。未路由样本也仅以空接收者 Submit 一次。Game 和 Editor 上下文分开；在每个编辑器帧结束编辑器上下文的步，避免原始队列累积。普通失焦继续模拟，最小化和确认框分别占一个暂停原因，最后一个解除后才恢复并重置时钟。恢复不补算时间或合成按下。
- [x] **实施借用** 调用 `input::OpenSession(host, system, bundle.Mappings, bundle.InitialMappings)`，成功才发布请求端点和上下文。开始停止时撤销请求、释放鼠标并撤去游戏焦点，World 关闭成功后才释放 InputSession。复用现有 World 准入准备函数、QueueLocalTransform 和 EndStep 清理；有 World 经现有 ScopeAccess 借用一次，没有模拟 World 的纯渲染场景避免积压并继续 Frame。保持四参调用默认得到不可用的请求端点。
- [x] **验证绿灯** 重跑筛选和 `Invoke-WindowCheck 'PanguWorldInputTests[.]|Input(Lifecycle|Session|Touch)[.]'`。补 `DesktopInput.PauseReasons`，关闭确认取消但仍最小化时 `EXPECT_FALSE(canAdvance)`。
- [x] **提交** `git commit -m "feat: 统一宿主输入会话和模拟步窗口请求"`

### Task 9: D3D12 表面代次与可恢复切换

**Files:** 新增 `D/{DesktopSurface.h,DesktopSurface.cpp,Win32Drawable.h}`、`T/SurfaceTests.cpp`。改 `A/Private/GraphicsApplication.{h,cpp}`、`Tests/Renderer/GraphicsApplicationTests.cpp`、`A/CMakeLists.txt`、`D/Win32Drawable.cpp`（新增）、`T/CMakeLists.txt`。复用 `Source/Runtime/Renderer/{Private/NativeSurface.h,Public/RendererSession.h}` 的现有契约。

**Interfaces:** `app::detail::DesktopSurface` 借用 RendererSession，提供 `Status Sync(const Drawable& drawable, std::uint64_t nativeGeneration)`、`Status Retire()`、`void OnFrame(renderer::FrameResult result)`、`renderer::SurfaceId Attached() const noexcept`。沿用 `Drawable{renderer::NativeSurface Surface, renderer::PixelSize Size}`。窗口适配层 `Result<Drawable> BorrowDrawable(const window::Window& window)` 仅在 Windows 编译。给 `GraphicsApplication` 保留现有非 Windows 入口。

- [x] **红灯用例** `DesktopSurface.SamePixelsNewHandle` 使用现有伪后端，句柄重新分配或同地址新原生代次、像素尺寸不变，断言 `EXPECT_NE(first, second)` 和先 Detach 后 Attach。一次失败后重试的新 SurfaceId 必须更大。向旧代次发迟到尺寸和释放通知，`EXPECT_EQ(surface.Attached(), second)`。
- [x] **红灯用例** `DesktopSurface.BusyCloseAndRecovery` 模拟 Detach 繁忙、零尺寸、kReattach、Reopen 成功和不可恢复失败。断言 `EXPECT_FALSE(windowDestroyedWhileBusy)`、`EXPECT_EQ(worldStarts, 1U)`，恢复后原输入上下文、场景进度和资源绑定一致。
- [x] **验证红灯** `Invoke-WindowCheck 'DesktopSurface[.]'` 应缺代次协调器。
- [x] **实施** 从 GraphicsApplication 现有同步和退休路径提炼公共状态机。一个宿主会话内的原生代次单调递增，收到事件时携带产生它的原生代次；每次 Renderer Attach 尝试分配新的 SurfaceId，成功才发布。区分原生代次和渲染挂接 ID，不能将旧尺寸通知应用到新表面。用 `DesktopSurface::Attached()` 的当前 ID 关联已发出的表面相关请求，失效时取消；同一次切换引起的正常像素尺寸重挂在已确认变更之后执行。只用已确认的 Framebuffer，最小化先暂停并安全退休，恢复时再挂接。kReattach 按 Renderer 约定失效旧绑定。Busy 保留所有权并在下一个安全点重试；不可恢复时 Game 返回错误，编辑器进入可重试路径。
- [x] **验证绿灯** 重跑筛选及 `Invoke-WindowCheck 'PanguRendererTests[.](Application|SceneRecovery)[.]'`，确保旧帧错误、设备丢失、资源恢复及 Quad 生命周期仍被验证。补 `DesktopSurface.RejectedClose`，关闭取消后 `EXPECT_TRUE(windowAlive)` 且无额外 Attach。
- [x] **提交** `git commit -m "feat: 统一桌面渲染表面代次与退休顺序"`

### Task 10: 独立 Game 的 Recipe 读取与宿主循环

**Files:** 新增 `H/GameInputAssets.{h,cpp}`、`D/{DesktopGame.h,DesktopGame.cpp}`、`T/GameHostTests.cpp`。改 `H/{ProjectLaunch.cpp,CMakeLists.txt}`、`A/Private/{PlatformGame.h,GraphicsApplication.h,GraphicsApplication.cpp,GameEntry.cpp,GameEntryAccess.h}`（新增 GameEntryAccess.h）、`A/Public/GameEntry.h`、`cmake/PanguApplication.cmake`、`T/CMakeLists.txt`。

**Interfaces:** `pg::project::ReadGameInput(const ProjectSelection& selection, std::string& error)` 返回 `Result<input::MappingBundle>`。新增 `app::detail::DesktopGame` 持有 Settings、DesktopInput、GameInput 和本次窗口状态；`Status Run(engine::EngineHost& host, module::ModuleId owner, std::string_view project, std::string_view scene, renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe, const input::MappingBundle& inputs)`。复用 `GameEntry.cpp` 的 WithGameEntry 生命周期，新增可带实例的私有入口 `Status RunWithEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project, std::string_view scene, const scene::SceneRecipe* recipe, const std::function<Status(GameEntry&)>& run)`。保留公开 `RunGame` 及原 GameLoop 函数类型，禁止用全局变量传上下文。

- [x] **红灯用例** `DesktopGame.DeploymentOnly` 让项目存在可读 JSON 但缺失、调包或损坏未激活 Recipe，分别断言 `EXPECT_FALSE(started)`、`EXPECT_EQ(sourceReads, 0U)`、`EXPECT_EQ(worldStarts, 0U)`，错误中含资源 ID 或索引路径。无登记列表不访问 Input/index.json。
- [x] **红灯用例** `DesktopGame.OneStepPerFrame` 注入同一帧 E 按放按、最小化、恢复、退出，`EXPECT_EQ(count, 2U)`、`EXPECT_EQ(progressCalls, drawableSteps)`。拒绝启动、无 World、Frame 错误均检查 Stop 和宿主释放次数。
- [x] **验证红灯** `Invoke-WindowCheck 'DesktopGame[.]' PanguDesktopHostTests` 应缺部署读取器或入口。
- [x] **读取与初始化** 用 Task 2 的 `selection.Input` 和 `AssetRoot` 调用 `input::LoadRecipes(manifest, read, error)`。只允许登记的编译目录内成员，拒绝绝对路径、越界、链接逃逸、短读和根路径错配；禁止由索引反推清单。保留原有 ReadGameSceneRecipe。Host 启动完成后创建输入会话，核对所有者和映射再 Start/StartWorld，失败输出 LastDiagnostic 并逆序回收。
- [x] **执行循环** 在独立测试入口组合 Tasks 3–9。`DesktopGame` 以 `explicit DesktopGame(window::Settings settings)` 接收最终配置，调用 RunWithEntry 并复用 RunGameGraphics 的 Renderer 借用，Windows 测试通过替换 WindowDriver 和 GamepadSource 控制结果。主线程先泵送并依序路由，轮询手柄，再处理已排队请求；非暂停时推进一次 GameEntry::AdvanceInput，Progress 结束后处理当前步请求，退出优先于下一次 Frame。等待时照常处理关闭、焦点和热插拔。处理无 World 的 clear、triangle、indexed-mesh 和 mesh-transform 路径。保留原来的 `GraphicsApplication::Run` 与 WithGameEntry 间 FinishWorld 幂等约定，确保 World 退休、Renderer 解绑、窗口销毁、输入释放、宿主关停顺序可证。产品分派在 Task 14 启用。
- [x] **验证绿灯** 重跑筛选和 `Invoke-WindowCheck 'InputParity[.]|PanguRendererTests[.]Application[.]'`。对照场景读取器与输入读取器的根目录，`EXPECT_EQ(readPaths.front(), "Input/index.json")`，错误不启动游戏或留下插件保护。
- [x] **提交** `git commit -m "feat: 从部署配方驱动桌面游戏输入会话"`

### Task 11: PIE 每次读源与可重试停止

**Files:** 新增 `F/PlayInput.{h,cpp}`、`S/PlayInputTests.cpp`。改 `F/{SceneEditor.h,EditorPlay.h,EditorPlay.cpp,CMakeLists.txt}`、`H/ProjectLaunch.cpp`、`S/CMakeLists.txt`。保持 `Source/Editor/SceneEditor/Core/ScenePlaySession.{h,cpp}` 的现有职责。

**Interfaces:** `editor::EditorProject` 追加 `input::InputManifest Input`。新增 `editor::PlayInput`，构造器为 `PlayInput(engine::EngineHost& host, app::detail::DesktopInput& desktop, const EditorProject& project, input::ReadAsset read)`，前面三项借用，最后一项为拥有型源读取器；`Status Start(ScenePlaySession& session, scene::SceneReport& report, EditorPlay::Clock::time_point now)`、`Result<bool> Step(ScenePlaySession& session, EditorPlay::Clock::time_point now)`、`void RequestStop()`、`Status FinishStop(ScenePlaySession& session, engine::HostOperationReport& report)`、`const std::string& Diagnostic() const noexcept`。复用现有 EditorPlay 的状态、关闭确认与时钟，禁止再造第二个 Play 状态机。EditorPlay 持有可选 GameInput，PlayInput 作为其资源加载和启动协调器，可通过 `EditorPlay& Play() noexcept` 取得唯一实例。

- [x] **红灯用例** `PlayInput.ReloadAndFailure` 在隔离可写副本登记一份错误未激活映射。真实 OpenPreview 和 RefreshPreview 正常且注入的 ReadAsset 计数保持零，`EXPECT_FALSE(play.Start(session, report, now))`，文档脏标志、预览 World 与内容保持，错误有路径和绑定位置。改好 JSON 再 Play，运行中将按键 E 改为 F，`EXPECT_EQ(current.PressCount(interact), 1U)`，下次 Play 仅 F 生效。全过程不调用 Cook。
- [x] **红灯用例** `PlayInput.StopBusyKeepsOwner` 借用 PlayWorld 阻止停止，验证 `EXPECT_TRUE(session.HasPlay())`、旧捕获票据已取消、重新 Start 被拒，释放后重试成功，再次 Play 的 ContextId 不同、Held 为假。覆盖 PumpPlay 在创建部分资源后失败。
- [x] **验证红灯** `Invoke-WindowCheck 'PlayInput[.]' PanguSceneEditorFrontendTests` 应缺少新的会话协调器。
- [x] **实施** 从开发描述获得登记，按已确认的 EditorProject.Directory 解析 Assets 并检查实际路径。每次开始 Play 调 `input::LoadSources` 重新读取全部文件，依次打开输入会话、RequestPlay、PumpPlay，全部成功后授予焦点。预览、资源刷新、工具启动不打开游戏输入。错误进入现有诊断区域，输入打开失败不创建 Play World；后续失败若仍 HasPlay 则进入 kStopping，先保留保护。停止时拒绝新业务、撤销指针和请求，解除游戏渲染绑定，再 StopPlay，成功后才销毁上下文。Busy 不重复执行 Start 或重新加载。
- [x] **实施推进** 为 EditorPlay 增加 `Result<bool> Step(ScenePlaySession& session, Clock::time_point now)`，与原有重载复用取时和 TryBorrow，成功后通过 Task 8 的五参 AdvanceInputSimulation 借用会话。世界退出或 ExitGame 只请求 Stop，保留编辑器及作者布局。确认关闭时暂停，取消或保存失败后重置时间、焦点回编辑器，确保没有补按。旧键入口在 Task 15 一次移除。
- [x] **验证绿灯** 重跑筛选以及 `Invoke-WindowCheck 'PanguSceneEditor(Core|Frontend)Tests[.]|InputSession[.]'`，检查两次 Play、回滚与最后一个会话释放。
- [x] **提交** `git commit -m "feat: 每次试玩从源映射初始化并可靠回收输入会话"`

### Task 12: 编辑器焦点路由、ImGui 文本与 DPI

**Files:** 新增 `F/{EditorRouter.h,EditorRouter.cpp,EditorPlatform.h,EditorPlatform.cpp}`、`S/{EditorRoutingTests,EditorTextTests}.cpp`，修改 `F/{EditorInput.h,EditorInput.cpp,EditorOverlay.cpp,EditorPanels.cpp,CMakeLists.txt}` 和 `S/CMakeLists.txt`。在实际切换前保留旧前端的构建。

**Interfaces:** `editor::EditorRouter::Route(const input::Event& event, UiHit hit)` 返回现有 InputRoute（kEditor、kFocusOnly、kGame），`InputFocus Focus() const noexcept` 读取归属，`Status Dispatch(const app::detail::DesktopEvent& event, UiHit hit)` 依次更新路由和 Task 8 的 DesktopInput。构造时借用 DesktopInput、EditorPlatform、PlayInput。新增 `Status EditorPlatform::Open(window::Window& window)`、`void Feed(const input::Event& event)`、`void NewFrame(const window::Metrics& metrics, float deltaSeconds)`、`void EndText()`。保留 EditorInput 的布局路径和 Dockspace 命中信息，命中函数改收逻辑点。

- [x] **红灯用例** `EditorRouting.FocusClickAndDrag` 验证点击面板或 Escape 只交还焦点，试玩仍推进，重获焦点点击及释放均 kFocusOnly，编辑器拖拽跨过场景不交给游戏。断言 `EXPECT_EQ(step.PressCount(interact), 0U)`、`EXPECT_TRUE(step.RawEvents().empty())`，再按一次才进入游戏。覆盖五鼠标键、键盘重复、游戏持键切焦与释放，以及编辑器持焦时的手柄。
- [x] **红灯用例** `EditorText.CompositionAndScale` 在资产搜索框送组合“中文”、选区、E、Escape、提交和取消，`EXPECT_EQ(search, "中文")`、`EXPECT_FALSE(shortcutRan)`，预编辑未进入搜索值。在 1.0、1.5 两档中同一逻辑点命中同一控件，`EXPECT_EQ(clip.Width, 150U)` 对应 100 逻辑宽和 150% 缩放。验证旧布局 ini 仍能打开且每次改变 DPI 不累乘。
- [x] **验证红灯** `Invoke-WindowCheck 'EditorRouting[.]|EditorText[.]' PanguSceneEditorFrontendTests` 应缺少标准事件入口。
- [x] **实施路由** Play 成功才给游戏焦点。编辑器窗口重新激活时先恢复编辑器焦点，独立 Game 在窗口恢复前台时重新获焦。按设备、物理键和按钮记录按下归属，配对释放清理原接收者，焦点点击及其释放仅用空接收者更新物理状态。切焦前撤销旧鼠标控制，失焦后禁止向游戏注入编辑器输入或伪造释放。对投递给编辑器的事件按序读取 editor StepView 并喂 ImGui，不能只依赖上一帧 WantCapture 标志。失焦、悬浮位置和拖拽清理另走 UI 状态更新，不能重复 Submit。阻止 IME 消费的 Escape 退出文本焦点。
- [x] **实施界面** 用 ImGui IO 的事件接口接键、修饰键、按钮、指针、滚轮、焦点与 UTF-8 提交。组合文本和选区由活动文本控件附近的预编辑层显示，不提前改作者字段；通过 Platform_SetImeDataFn 设置候选位置，通过 Window 处理剪贴板及光标。使用本机可用的中文字体作为 ImGui 合并字体，记录所选字体，找不到时明确说明缺字，禁止把系统字体复制进包。保留既有动态字体图集更新和设备恢复。
- [x] **统一坐标** 新 EditorPlatform 的 ImGui DisplaySize 使用逻辑内容尺寸，DisplayFramebufferScale 使用实际像素与逻辑尺寸之比，按缩放更新字体栅格密度。EditorOverlay 对顶点和裁剪转换一次，`EditorScenePreview::Viewport` 把 ImGui 矩形转换为帧缓冲像素并构建 Renderer 的 RenderView，现有场景绘制也调用它。旧像素布局按版本迁移并保留用户原文件。Task 14 切换到新 Window 与 EditorPlatform 后移除旧前端的 ScaleAllSizes 和 FontScaleDpi 放大。
- [x] **路由与视口回归** `EditorRouting.FailedFocusStillSubmitsOnce` 校验切焦失败仍提交一次并保留配对释放，`EditorRouting.PlayClearsEditorModifiers` 校验从 `EditorRouter::StartPlay` 启动试玩时仅在成功后清理编辑器状态，`EditorRouting.DisconnectPreservesOtherDeviceControls` 与 `EditorRouting.DisconnectCancelsDrag` 校验断连清理，`EditorText.SceneViewportScale` 校验 100% 与 150% 的实际场景视口矩形和 Renderer 变换。
- [x] **验证绿灯** 重跑筛选，补 `EditorRouting.CloseCancel`，断言 `EXPECT_EQ(router.Focus(), InputFocus::kEditor)`、原 PlayWorld 未变且取消对话框的点击不进游戏。再跑 `Invoke-WindowCheck 'PanguSceneEditorFrontendTests[.]'`。
- [x] **提交** `git commit -m "feat: 以标准化事件驱动编辑器焦点与中文输入"`

### Task 13: OriginGame 登记动作和 Gameplay 资产

**Files:** 新增 `G/Source/OriginGame/Actions.h` 和 `G/Assets/Input/Gameplay.input.json`。改 `G/{Project.toml,Source/OriginGame/OriginGameModule.cpp,Tests/CMakeLists.txt,Tests/DoorTrajectoryTests.cpp}`、`S/OriginGameDoor.cmake`。

**Interfaces:** 项目命名空间 `pg::project::OriginGame` 定义 `inline constexpr input::Action<bool, input::Behavior::kState> kInteract{"OriginGame.Interact"}`，使用 `input::DeclareActionSet(module::RegistrationContext&, module::DeclarationId, std::span<const input::ActionDefinition>)`。向 PanguDoorTrajectoryTests 提供编译资产根宏 `PANGU_DOOR_COMPILED_ROOT`，沿用 `PANGU_DOOR_TEST_ASSET_ROOT` 作为源根，保留门现有玩法直至下一任务。

- [x] **红灯用例** 在 `DoorTrajectory.GameplayRegistration` 启动带真实 OriginGame Query 的 EngineHost。分别通过 LoadSources 和 LoadRecipes 加载项目，断言 `ASSERT_EQ(bundle.InitialMappings.size(), 1U)`、`EXPECT_EQ(bundle.InitialMappings.front().Priority, 0)`。对两种 bundle 分别 OpenSession、SetFocus，按物理 E、FaceSouth 和 Touch.Primary 各按放一轮，验证 `EXPECT_EQ(step.PressCount(kInteract), 3U)`，移除声明的反例必须报未知键。
- [x] **验证红灯** 将用例加入 OriginGameDoor.cmake 的 XML 检查列表，在干净检查点上运行 `Invoke-WindowCheck '^SceneGraph[.]OriginGameDoor$'`，应缺少项目动作定义或登记。
- [x] **接线项目** 在已有 `[assets]` 下增加 `inputMappings = [{id = "00000000000000000000000000003000", path = "Input/Gameplay.input.json"}]`，新增 `[input]` 下的 `initialMappings = [{id = "00000000000000000000000000003000", priority = 0}]`。项目映射采用 [Gameplay.input.json](../../../Tests/Input/Fixtures/Gameplay.input.json) 的 v1 三条独立绑定，顺序 Keyboard.E、Gamepad.FaceSouth、Touch.Primary，均为 Digital、State、consume=true，block=false。项目资产独立持有，不运行时引用测试目录。用独立声明 ID `878520ef6778455a8d84c4766093f7ae` 注册 Describe(kInteract)，Module 明示 Input 依赖并检查注册错误。
- [x] **验证绿灯** 重跑筛选，原有六个用例和新用例全部产生本轮通过的 XML。用例从项目自身资产构建，不得复制 Tests/Input 下的文件代替正式登记。
- [x] **提交** `git commit -m "feat: 登记开门动作及键盘手柄和主触点映射"`

### Task 14: 同步切换 Game、PIE 和门的动作消费

**Files:** 新增 `T/HostWiringTests.cpp`。改 `G/{Source/OriginGame/Door.cpp,Tests/DoorTests.cpp,Tests/DoorTrajectoryTests.cpp,Tests/CMakeLists.txt}`、`S/{OriginGameDoor.cmake,EditorHostTests.cpp}`、`T/CMakeLists.txt`、`A/Private/{GraphicsApplication.h,GraphicsApplication.cpp,FixtureGraphics.h,Platform/Win32.cpp,PlatformGame.h}`、`H/{ProjectLaunch.cpp,CMakeLists.txt}`、`F/{SceneEditorWindow.cpp,EditorInput.h,EditorInput.cpp,EditorPlay.h,EditorPlay.cpp,CMakeLists.txt}`、`Source/ThirdParty/ImGui/CMakeLists.txt`、`cmake/PanguApplication.cmake`。复用 `Tests/SceneGraph/CMakeLists.txt` 已有的前端测试接线。`Tests/Renderer/GraphicsApplicationTests.cpp` 在 Task 15 随无设备循环迁移。

**Interfaces:** 复用 Tasks 8–12 的 `GameEntry::AdvanceInput`、`DesktopGame::Run`、`PlayInput::Step`、`EditorRouter::Dispatch`、`DesktopSurface::Sync`。图形编辑器经 `EditorRouter::StartPlay` 启动试玩，并沿用 `EditorScenePreview::Viewport` 构建场景视图。两条生产路径把快照交给门，由门查询 `pg::project::OriginGame::kInteract`，宿主不认识具体项目动作。保留现有 `pg::editor::RunSceneEditor(engine::EngineHost&, const EditorProject&, std::optional<std::string_view>)` 和 Win32 图形夹具的 main。

- [x] **红灯用例** 改写 `DoorSimulation.ReverseFromCurrentPose` 和 `DoorTrajectory.GameEntryAndEditorPlayMatchEveryFixedStep`，通过真实登记和两个独立系统分别加载源与 Recipe，用 12 个 0.25 秒步核对全部变换、反向、端点、左侧参照。增加 `DoorSimulation.MultiplePresses`，按放按的 `EXPECT_EQ(presses, 2U)`、`EXPECT_EQ(after, before)` 以初始关门静止为前提。按住、重复、附加触点、释放、系统取消均不另翻转；手柄 FaceSouth 和新一组首指各翻转一次。保留失败写入重试、重命名重启和重复绘制用例。
- [x] **红灯用例** `HostWiring.SinglePump` 驱动项目宿主及图形夹具，断言 `EXPECT_EQ(pumps, hostTicks)`、`EXPECT_EQ(padPolls, pumps)`、`EXPECT_EQ(worldProgress, eligibleTicks)`。将现有 EditorHostTests 的五键、配对、拖拽、输入法、暂停、槽位迁移和 Busy Stop 断言改为标准事件与取消原因。
- [x] **验证红灯** 执行 `Invoke-WindowCheck 'HostWiring[.]|^SceneGraph[.]OriginGameDoor$|EditorRouting[.]'`，应缺项目动作或新宿主行为。若严格独立构建尚未编译到新测试，先按上文建立干净检查点。
- [x] **切换 Game** Windows 的 RunSelectedGame 使用 Task 10，保留项目名、scene、RendererOpenDesc、GetQuad 和退出码。图形夹具保留现有 `RunFixtureGraphics`，共用 Window 适配器。在 Windows 图形 Game 与桌面编辑器的 ProjectLaunch 驻留表各加一次 `window::QueryWindowModule`，静态 Catalog 不重复。给 `RunFixtureGraphics` 与 `RunGraphicsApplication` 末尾增加 `std::span<const module::QueryModuleFn> platformQueries = {}`，由 Win32.cpp 传 Window Query，Application 只合并函数指针，不引用 Window 符号。实际使用窗口的前端夹具同步补 Query。Windows 图形目标显式链接并部署 Window，确保生产者 SDK 和 Monolithic 的最终链接均能解析。
- [x] **切换 Editor** 用 Window 取代 SceneEditorWindow.cpp 的类注册、HWND、独立 PeekMessage 和旧派发。沿用一个 RendererSession、预览与游戏场景的绑定切换和编辑器恢复操作。把 `EditorPlay` 所有调用统一到 Task 11，`EditorInput` 切至 Task 12，移除 ImGui_ImplWin32 初始化、每帧轮询和 WndProc 转发及其后端源文件接线。保留无图形时的保存确认和失败提示，通过 Window 内部对话框接口完成，确保 Frontend 无 HWND。关闭确认期间仍绘制 UI。原有 UI 消息测试以等价的标准事件和真实 Window 夹具替代，保留同步捕获转移与释放顺序。用统一 DesktopSurface 替换编辑器自管的 attachment 和 surfaceGeneration，遇设备不可恢复错误保留作者文档，提供重新打开 Renderer 和继续编辑或确认退出的路径。
- [x] **迁移玩法** Door 去掉 KeyHeld，按 PressCount 奇偶决定本步最终方向，使用原 DeltaSeconds 完整推进一次。保留变换提交、失败回滚和无模拟输入的安全分支。无 Actions 时不制造交互。独立项目测试用真实会话注入，显式 SetFocus，每步只调用一次 AdvanceInput 或 AdvanceInputSimulation。补齐 OriginGameDoor.cmake 对新增 XML 的检查。
- [x] **验证绿灯** `Invoke-WindowCheck 'HostWiring[.]|^SceneGraph[.]OriginGameDoor$|Pangu(SceneEditor(Core|Frontend)|WorldInput)Tests[.]|PanguRendererTests[.](Application|SceneRecovery)[.]'`。更新 OriginGameDoor.cmake 的显式用例和本轮 XML 清单。核对真实模板和旧测试没有重复 Pump、重复模拟或重复注册 Query。
- [x] **提交** `git commit -m "feat: 统一桌面宿主并将开门交互迁移到强类型动作"`

### Task 15: 移除旧按键 API 并保持跨平台推进

**Files:** 修改 `A/{Public/WorldInput.h,Public/GameEntry.h,Private/WorldInput.cpp,Private/GameEntry.cpp,Private/GraphicsApplication.h,Private/GraphicsApplication.cpp}`、`Tests/Input/WorldInputTests.cpp`、`Tests/Renderer/GraphicsApplicationTests.cpp`、`S/EditorHostTests.cpp`。删除 `A/Private/Platform/{Win32KeyInput.h,Win32WindowSupport.h}`。Windows 图形入口和编辑器前端已在 Task 14 切换。保留 Win32Agility.cpp。

**Interfaces:** 保留 `std::optional<app::SimulationInput> app::ReadSimulationInput(ecs::World&) noexcept` 和可选 Actions，删除 Key、KeyTransition、SimulationInput::Keys、GameKeys、ConsumeGameKeys、KeyTransitions、ClearKeyTransitions 及两份接收旧键序列的 AdvanceSimulation。使用 `GameEntry::AdvanceInput(double, input::InputSystem&, input::ContextId, WindowRequests) noexcept` 及四参或五参 AdvanceInputSimulation。

- [x] **红灯用例** 在 WorldInputTests 中用依赖类型的 `template<class T> concept HasLegacyKeys = requires(T value) { value.Keys; };` 检查 `static_assert(!HasLegacyKeys<app::SimulationInput>);`。替换旧 Keys 为空的断言，使用新入口表示嵌套借用，保留同上下文失败后一次交付与槽位迁移。为既有无设备循环补 `Application.NoDeviceStillAdvances`，断言 `EXPECT_EQ(steps, 1U)` 且原始序列为空。
- [x] **验证红灯** `Invoke-WindowCheck 'PanguWorldInputTests[.]|Application[.]NoDeviceStillAdvances'` 应在静态断言失败。
- [x] **实施** 其他平台旧 RunFrames 改以宿主内空映射上下文推进，保留它们已有的无输入行为和 Android 生命周期，iOS 不在本阶段额外推进。没有窗口的 `--play-scene` 保留既有直接 Progress 路径，无需新建原生窗口。删除旧定义、所有旧构造器参数、KeyHeld、旧虚函数和无调用的 Win32 帮助头。保留无 World 的 Frame 路径。无设备循环只在现有模拟步打开与结束空上下文，不在移动宿主新增循环。
- [x] **验证绿灯** 重跑红灯筛选与 `Invoke-WindowCheck 'PanguSceneEditorFrontendTests[.]|^SceneGraph[.]OriginGameDoor$|PanguRendererTests[.]Application[.]'`。运行 `git grep -nE 'KeyTransition|GameKeys\(|KeyTransitions\(|AdvanceSimulation\(|Win32KeyInput|Win32WindowSupport|ImGui_ImplWin32' -- Source/Runtime Source/Editor Projects/OriginGame Tests`，期望无旧入口引用。核查 Windows 图形路径仅 Window 取消息。
- [x] **提交** `git commit -m "refactor: 移除旧模拟按键入口并保持无设备推进"`

Windows 红灯 `8d4c051` 在静态断言失败。实现 `6fb8acd` 的两轮定向测试分别通过 6/6 和 47/47，OriginGame 门动作的 8 份结果 XML 均完成且零失败。

### Task 16: 独立图形 Project、正式包与无窗口隔离

**Files:** 新增 `T/{IndependentProject.cmake,InspectPackage.cmake,Fixtures/WindowProject/CMakeLists.txt,Fixtures/WindowProject/Project.toml,Fixtures/WindowProject/Source/WindowGame/WindowGameModule.h,Fixtures/WindowProject/Source/WindowGame/WindowGameModule.cpp,Fixtures/WindowProject/Assets/Input/Gameplay.input.json}`。改 `T/CMakeLists.txt`、`Tests/Renderer/Acceptance/{BuildProject,Headless}.cmake`、`Tests/Input/{IndependentProject,Deployment}.cmake`、`Tests/BuildSystem/README.md`。

**Interfaces:** 沿用 `S/SceneProjectFixture.cmake` 的 `pangu_test_pin_scene_project(source)` 与 `pangu_test_configure_scene_project(source graph producer kind mode)`，夹具为 `WindowProject`、游戏 Module 为 `WindowGame`，只消费公开的 Application、Input 和 EngineHost 接口，由夹具自己的契约测试目标额外链接 `Pangu::Window` 验证外部目标可见性，业务模块不得直接调用原生操作。提供 CMake 函数 `check_window_package(root mode)`，注册 `Window.IndependentProject`（area window、system、full，requires subprocess、nested-build、window、gpu，RUN_SERIAL，2400 秒）。消费图由外部项目构建，同一目录的两种模式使用不同 BuildRoot。

- [x] **红灯用例** 为每种链接模式建立无窗口表和带窗口表两个项目变体。用夹具内的真实 GameEntry 启动 D3D12，`UsesWorld()` 返回 true，`BindWorld(const engine::EngineHost&, module::ScopeHandle) noexcept` 注册同步系统，从 ReadSimulationInput 复制 Requests，借助工作线程依次提交标题、切换、尺寸、指针控制和退出请求。每个请求打印 ID、终态和已确认状态，在 Stop 记录关闭结果。另登记手柄轴与扳机数字动作并输出原始值、最终值和按下次数，供 Task 17 观察。脚本断言 `if(NOT output MATCHES "window-session-closed")` 报错。故意漏掉一项 Window 运行库或静态 Query 的负对照必须失败，不能从 PATH 或源码树找到备用产物。
- [x] **验证红灯** 先注册拒绝探针并运行 `Invoke-WindowCheck '^Window[.]IndependentProject$'`，在启用完整接线和包检查前应拒绝缺失模块或缺少生命周期证据。不能把未注册 CTest 当作失败证明。
- [x] **实施夹具** 用 `Engine.commit` 固定干净提交，构建 WindowProjectForGame 和 WindowProjectDeployGame。复制正式包到含空格和中文的隔离路径，从无关目录启动，分别检查 Modular 的 PanguGame.exe、PanguWindow.dll 及查询，Monolithic 的 WindowProject.exe、静态依赖及无重复模块。用 `llvm-readobj --coff-imports`、Ninja 真实目标和子进程模块清单核对。禁止将 Editor、ImGui 或项目绝对开发路径带入包。
- [x] **实施资源反例** 检查 `CompiledAssets/Input/index.json` 和全部 `.input.recipe`、精确排除的项目源和保留的未登记同后缀文件。以坏摘要、未知版本、未激活错键、缺少索引、索引与登记不符和越界成员分别启动，要求非零退出、明确诊断、无启动成功标记。刻意放回合法源也不能救活损坏的 Game。Editor 带有不可用映射仍能预览，Play 须失败并能在修复后重试。无登记项目不访问输入文件。
- [x] **验证绿灯** `Invoke-WindowCheck '^(Window[.]IndependentProject|Input[.](IndependentProject|Deployment)|Renderer[.]Headless|SceneGraph[.]ProjectScene)$'`，五项均通过。核对实际编译头、链接、加载和发布清单，所有嵌套命令沿用 PANGU_TEST_BUILD_JOBS；严禁降低既有无窗口检查。
- [x] **提交** `git commit -m "test: 验证独立窗口项目的双模式部署与依赖隔离"`

### Task 17: Windows 实窗行为与交付记录

**Files:** 新增 `T/{ObserveWindow.ps1,WindowAcceptance.cmake,README.md}`、`wiki/runtime/window.md`、`wiki/decisions/0028-desktop-window-routing.md`。改 `T/CMakeLists.txt`、`S/{InteractiveEditor.cmake,ObserveInteractiveEditor.ps1,README.md}`、`Tests/{README.md,Renderer/README.md}`、`wiki/{README.md,runtime/input.md,foundation/build-system.md,decisions/README.md}`、本计划。复用 `Tests/Renderer/Acceptance/{OwnedWin32Process.cs,Win32Observation.ps1,ObserveWin32.ps1}` 的所有权及取色工具。

**Interfaces:** 注册 `Window.GameAcceptance`（area window、system、full，requires window、gpu、subprocess、nested-build，RUN_SERIAL，沿用 InteractiveEditor 的 2400 秒预算），通过 `WindowAcceptance.cmake` 调用 `ObserveWindow.ps1 -Executable <exe> -Evidence <dir> -LinkMode <mode>`。沿用 InteractiveEditor 的真实项目副本和进程监督。仅驱动自建进程且已核对归属的 HWND，退出或所有权不明时立即停止注入。保留已有桌面编辑器与 D3D12 画面断言。

- [x] **红灯用例** 增加错误窗口、旧代次确认、吞掉第二次按下、只改标题未改真实客户区的负对照。以 `if ($actualWidth -ne $expectedWidth) { throw '客户区尺寸不符' }` 和相邻帧门面板位置的双向变化作为独立证据，不能只搜产品日志。
- [x] **验证红灯** 运行 `Invoke-WindowCheck '^Window[.]GameAcceptance$'`，在观察器尚未检查真实尺寸时应报误接纳负样本。实现后每个负样本均应被拒绝，真实窗口仍通过。
- [x] **独立 Game** 对照无配置、带配置、部分命令行覆盖和重复启动。覆盖窗口化与无边框往返、系统实际调整、全屏及未确认返回时尺寸拒绝、捕获与相对模式恢复、最小化和关闭。核对标题、客户区、边框、窗口位置、D3D12 目标、恢复后的场景进度与无泄漏退出。伪驱动专门覆盖真实系统不便稳定复现的迟到确认和失败回滚。
- [x] **实窗 PIE** 延伸现有打开、编辑、撤销、保存、重开、Play/Stop、关闭取消轨迹。用物理 E 扫描码 0x12 验证 Game 与 PIE 的门开、反向、关、再开。覆盖面板与 Escape 归还焦点、第一次聚焦点击和配对释放、拖拽跨区、确认框保存失败、退出只 Stop、Stop 后重开无旧捕获、图形恢复后未保存文档仍在。验证原观察器的进程所有权负例仍通过。
- [x] **设备和显示** 已执行可用设备的验证并按下文手工矩阵归档环境、版本、观察结果和证据位置。此勾选表示验证与缺项登记完成，手柄重连未通过，缺少设备或环境的项目仍为未验收。仅为识别自己的测试窗口使用截图，临时证据留在正式测试根，勿保存用户剪贴板内容。
- [x] **验证绿灯** 执行 `Invoke-WindowCheck '^(Window[.]GameAcceptance|SceneGraph[.]InteractiveEditor(ProcessOwnership)?|Renderer[.]ScenePresentation)$'`，四项均通过。控制器在本任务提交后运行计划末尾的阶段验收。ADR 记录单消息泵、输入所有权和会话、表面、焦点三种代次的取舍，wiki 说明实际宿主入口、请求状态、失败与恢复、权限和依赖边界；区分实现、实测和后续平台。计划归档首轮与复跑、源码 tree、任务提交、已知限制。独立评审通过且无运行任务依赖后清理本计划临时工作区。
- [x] **提交** `git commit -m "test: 验收桌面窗口控制与场景试玩输入"`

**Task 17 专项记录（2026-12-20）。** 红灯 ed41550 误接纳客户区宽度，1447c7c、60074f5 和 958895b 增加分步窗口夹具、观察器与文档。严格锁、Windows Full 串行四项在 958895b（tree `778b5f26d25af9a70e47eb31283f4eaa0cbc176c`）执行 4 项、通过 3、失败 1、跳过 0。Window.GameAcceptance、SceneGraph.InteractiveEditorProcessOwnership、Renderer.ScenePresentation 通过。SceneGraph.InteractiveEditor 因 150% 下 OCR 路径识别失败。后续仅修改编辑器观察脚本，3144275 复跑仍因 PowerShell 解码漏掉路径修正而失败，f6a4bdd 复跑通过 PIE 和停靠，缺失纹理路径被拆词。01aa5d1（tree `92a137e3125d0cad75a485b10f7ddfef081d158c`）改为核对完整资源键，定向复跑 1/1 通过，零跳过，耗时 522.54 秒。四项专项均有通过记录，阶段整体验收另记。

Windows 10.0.26100、Radeon RX 580 2048SP、驱动 31.0.12029.10015，3840 × 2160，DPI 144。两种 Game 的 720 × 480、960 × 540、880 × 540、800 × 600 逻辑尺寸分别实测 1080 × 720、1440 × 810、1320 × 810、1200 × 900。无边框覆盖整屏。Editor 初始客户区 1680 × 1080，编辑、拖动、关闭取消、保存失败、最小化、重开和门运动通过。证据在 `Build/Windows/Tests/WA/Observe` 与 `Build/Windows/Tests/IE/Observe`。后台捕获与相对模式均按失焦拒绝，前台成功与重新授权未验收，独立 Game 整项保留未勾选。设备矩阵未全部完成。

## 阶段验收与记录

在可交互的 Windows 桌面、D3D12 设备和现有英语 OCR 组件可用时运行。先核对 `git status --short --branch --ignore-submodules=none`、`git rev-parse HEAD 'HEAD^{tree}'` 及严格版本锁。对照 [SceneGraph 实窗说明](../../../Tests/SceneGraph/README.md)、[Renderer 验收](../../../Tests/Renderer/README.md) 和 [Scripts](../../../Scripts/README.md)。以下筛选中的每个命名专项都必须实际执行。

```powershell
Initialize-WindowTests
cmake --build --preset windows-full --target PanguTestsFull
if ($LASTEXITCODE) { throw '完整测试图构建失败' }
ctest --preset windows-full -N -R 'Window|Desktop|Input|InteractiveEditor|OriginGameDoor|ScenePresentation|Headless|ProjectScene'
if ($LASTEXITCODE) { throw '发现失败' }
Invoke-WindowCheck '^(Pangu(Window|WindowNative|DesktopHost|Input|WorldInput|SceneEditorCore|SceneEditorFrontend).*Tests[.]|PanguRendererTests[.](Application|SceneRecovery|OverlayFrame)[.]|Window[.]|Input[.]|SceneGraph[.](InteractiveEditor|InteractiveEditorProcessOwnership|OriginGameDoor|ProjectScene)$|Renderer[.](Headless|ScenePresentation)$)'
cmake --workflow --preset windows-precommit
if ($LASTEXITCODE) { throw '预提交失败' }
cmake -Dcase=Incremental -P Tests/BuildSystem/ProjectContracts/Run.cmake
if ($LASTEXITCODE) { throw '工具缓存回归失败' }
```

分别执行以下产品构建；每条命令要求退出 0。检查两种 Game 包的 Project.run.json、编译映射、依赖和真实启动，不能以构建成功替代运行。

```powershell
.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Editor -LinkMode Modular
.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game -LinkMode Modular -Target OriginGameDeployGame
.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game -LinkMode Monolithic -Target OriginGameDeployGame
.\Build\Windows\Editor\Modular\Release\Bin\PanguEditor.exe --project .\Projects\OriginGame\Project.toml --edit-scene Scenes/origin.scene.json
.\Projects\OriginGame\Build\Windows\Game\Modular\Release\Deploy\PanguGame.exe --scene Scenes/origin.scene.json --width 1280 --height 720 --windowed
.\Projects\OriginGame\Build\Windows\Game\Monolithic\Release\Deploy\OriginGame.exe --scene Scenes/origin.scene.json --fullscreen
```

| 手工项目 | 实际操作和通过判据 | 状态 |
| --- | --- | --- |
| 两档缩放 | 在 100% 和 150% 两档实际 DPI 下分别运行 Game、Editor，记录窗口有效 DPI、逻辑客户区和帧缓冲。确认按钮命中、字体、剪裁、数值框、场景坐标和相对移动。跨屏实时迁移另列。 | 部分。两档均验证 Game 和 Editor 窗口尺寸、编辑器控件与场景交互。两种 Game 的相对位移逐条一致，跨屏迁移未验收 |
| 中文输入法 | 系统中文输入法在资产搜索框输入、选词、改选区、提交、取消和切焦。组合串和候选位置正确，中文可见且只提交一次，E 不开门，IME 消费的 Escape 不切焦。 | 系统候选窗位置和已提交中文的选区高亮已人工确认。预编辑、移动光标、选词、取消、切焦和试玩隔离已实测。未提交拼音的范围选择在本次微软拼音实测中暂不适用，不阻塞本阶段合并。 |
| 标准手柄 | 至少一款实体手柄，在 Game 和 PIE 验证物理下方键、双摇杆方向与死区、扳机迟滞、拔插及按住重连，面板持焦时门不动。用独立夹具提供轴值和阈值观察，记录厂商、驱动、原始值及校准结论。 | 部分通过。A 键、编辑器焦点隔离、双摇杆方向、左摇杆死区、扳机端点和拔插恢复已测。PIE 按住重连误开门未通过，保留现有逻辑，待跨型号对照。右摇杆独立死区和扳机中间阈值待验。 |
| 操作与恢复 | 两个 Game 包和实窗编辑器完成请求、失焦、最小化、恢复、退出、取消关闭。检查捕获丢失与重新授权、鼠标可用、场景未重置、退出后无自建窗口或子进程残留。 | 通过。两种 Game 均取得前台捕获并在最小化后释放，相对模式启用、位移与解除均已验证。两档均通过 PIE 停止、重开与前台重新授权的定向验证 |

**兼容回归。** 从 Ubuntu 的 `/home/moozen/WindowsGit/PanguEngine` 和 Mac 的 `/Users/moozen/WindowsGit/PanguEngine` 通过 `ssh -o BatchMode=yes moozen-ubuntu`、`ssh -o BatchMode=yes moozen-macos` 访问同一干净源码。依次运行 `cmake --preset linux-tests`、`cmake --build --preset linux-full --target PanguTestsFull`、`ctest --preset linux-full -j 1 -R '^(Pangu(Input|WorldInput|SceneEditorCore).*Tests[.]|Input[.]|Renderer[.]Headless$|SceneGraph[.]OriginGameDoor$)' --no-tests=error --output-on-failure`，Mac 将 linux 换成 macos。沿用各宿主 LLVM_ROOT 和本地 BuildRoot，错开嵌套构建。共享 GameEntry、WorldInput、OriginGame 和项目生成逻辑变更需按 [移动最终链接专项](../../../Tests/BuildSystem/README.md) 分别以 Android、iOS 两种模式验证编译、链接与 Query；包过滤改动再跑 [Android APK](../../../Tests/BuildSystem/ProjectIntegration/Android/README.md)。不据此宣称移动端已接入原生输入。

### 阶段验收归档（2026-12-20）

17 项实现均经逐项评审。阶段归档时实机矩阵仍有缺项，后续补验见文末。以下使用严格 Git 锁，未启用本地覆盖。主验收提交为 `3deebd0`，tree 为 `f9c9fab2a52a8d49eff58ed6a2584ff484fe2e6c`。各批次均无跳过，专项和预提交有重叠，不累加计数。

| 范围 | 命令与结果 |
| --- | --- |
| Windows | 上述 windows-tests 配置、PanguTestsFull 构建和阶段筛选通过 216/216。包含真实 Game、编辑器、进程归属、独立项目、输入部署、场景呈现和无窗口回归。 |
| 预提交与增量 | `cmake --workflow --preset windows-precommit` 首轮 590/591，EngineHostDestructor 的 log-clean 子进程返回 0xc0000409。未改源码，单独 `ctest --preset windows-precommit -j 1 -R '^EngineHostDestructor$' --repeat until-fail:5` 连续通过五轮，完整工作流复跑 591/591。原因未确定。上文 Incremental 专项通过。 |
| 产品 | 上述三条 build.ps1 命令均成功。两包均包含 Project.run.json 和 Gameplay Recipe，未带源映射，仅 Modular 带 PanguWindow.dll。按上文参数启动自建进程，确认窗口归属、场景网格上传和正常退出。150% 下窗口化 Modular 为 1920 × 1080，全屏 Monolithic 为 3840 × 2160，Editor 为 1680 × 1080。 |
| Ubuntu | 上述 linux-full 筛选在 `fc6211e`（tree `9ea0061c552c0227c64ffaa03ca6e70a27b66260`）首轮 96/100。共享盘 TheForge 子模块工作副本为 CRLF，Linux 报 dirty，四个嵌套工程被拒。在验收进程中按 Windows 设置 `core.autocrlf=true`，保留严格锁。在 `3deebd0` 上复跑 Input.Cook、Input.IndependentProject、Input.Deployment、SceneGraph.OriginGameDoor、Renderer.Headless，5/5 通过。两提交间仅涉及 Windows 测试。 |
| macOS | 同一挂载源码、进程级换行设置和 macos-full 筛选，100/100 通过。 |
| Android 与 iOS | 按 MobileLink 的 CrossCompileTests.cmake 步骤分别运行 arm64 Monolithic 和 Modular，4/4 通过最终链接、架构、Query 与依赖检查。未修改 APK 过滤，未做移动端设备运行。 |

关键提交包括窗口与设备 `36c98db`、请求与路由 `6c38965`、表面 `a27dfdc`、Game 与 PIE 会话 `d88636f`、`09e93d2`、编辑器输入 `3b425ab`、映射 `b456c1c`、宿主切换 `8e4dea1`、旧接口移除 `6fb8acd`、双模式部署 `1279985` 和实窗验收 `3deebd0`。最后一次任务复审补充固定请求号的旧代次负例和项目副本鼠标探针。WindowControl 6/6、实窗及进程归属 3/3 通过。仅普通点击产生一组 down/up，捕获请求明确因失焦被拒。前台授权与设备缺项见手工矩阵。

### 整分支评审与补验

在 `8b1d953` 归档阶段结果后，按测试名合并 Windows 阶段筛选与预提交通过记录，得到 610 个不同用例。用 `ctest --preset windows-full --tests-from-file <剩余用例清单> --no-tests=error --output-on-failure` 补跑 25 项，24 项通过，TestInfrastructure.TestClassification 报告实窗工作目录与用例名不符。

`ae1c93e`（tree `b7512f1a7c9eb01476ba6439cdee58136a31360f`）统一了 WA、IE 的短目录、所有权和生产构建根，保留唯一性校验。该提交同时解决整分支评审发现的三个问题，防止游戏释放编辑器拖拽捕获、在原生失焦后清理键鼠残留、在最小化期间继续处理试玩请求。补充三项回归，复审四项均通过。

- Windows 定向重建后，DesktopHost 43 项、Input 32 项、SceneEditorFrontend 41 项、测试基础设施 4 项及 Window.GameAcceptance、SceneGraph.InteractiveEditor 共 122/122 通过，零跳过。按 `ctest --preset windows-full -N` 的当前清单逐名核对，638 项均有通过记录。该数字为分批去重覆盖，最终代码提交后复跑了其中 122 项。
- Ubuntu 与 macOS 分别重建输入、编解码、集成和 WorldInput 测试，按 `^Pangu(Input|WorldInput).*Tests[.]` 各通过 59/59。移动端链接记录对应上方主验收提交。
- 整分支修复时的实窗记录中，Modular 成功进入和退出相对模式，Monolithic 因失焦拒绝。两种 Game 和 PIE 尚未验证前台原生捕获成功。相对位移量和上表设备缺项仍未验收。跨窗口松键和拖拽期间的迟到确认由自动化驱动覆盖。
- 仍需跟踪预提交首轮的析构偶发失败、Windows SDK 的 XInput 链接提示及既有静态诊断。键盘布局转换、重复全屏请求的独立令牌、Busy 时拒绝卸载及常设 UTF-16LE 路径扫描仍可加强。Task 16 另行扫描四份包的 50 个二进制，未发现仓库绝对路径。

### 两档 DPI 与前台捕获补验（2026-12-20）

源码 `bff5612`，tree `d1cca745805f5ad41ae85fe3099d299ee1ce1267`。单显示器 3840 × 2160。临时更改 Windows 缩放后，已恢复并读取到原值 144 DPI（150%）。以下补验更新前文同项结论。

| 实窗 | 96 DPI（100%） | 144 DPI（150%） |
| --- | --- | --- |
| 两种 WindowProject Game | 960 × 540、800 × 600、部分覆盖 880 × 540 | 1440 × 810、1200 × 900、部分覆盖 1320 × 810 |
| SceneEditor | 1120 × 720，定向验证前台捕获、Escape 释放及焦点点击配对 | 1680 × 1080，完整实窗专项与前台捕获通过 |

- 使用已构建的 Modular、Monolithic 夹具，沿用 ObserveWindow 的 Configured、partial、repeat 轨迹。为获得前台，在请求捕获前额外最小化、恢复自建窗口并核对 HWND 归属与前台状态。两种模式两档共 4 组通过。捕获后再次最小化验证原生捕获清零，恢复后相对模式启用、裁剪、退回绝对模式、解除裁剪及退出均通过。检查真实客户区、D3D12 呈现与边框。证据位于 `Build/Windows/Tests/WA/Observe/extra-1220-191754` 和 `extra-1220-192025`。此项未测移动增量。
- 严格版本锁下运行 `ctest --preset windows-full -j 1 -R '^SceneGraph[.]InteractiveEditor$' --no-tests=error -V`，在 Edit 阶段对核实归属的窗口执行最小化和恢复。100% 首轮 0/1，零跳过，用时 312.35 秒。资产诊断可见 Missing 和 Textures/spare.png，观察器未找到 Missing source file。独立探针还出现 Play 被读作 Plag，以及点击 Stop 后仍显示 Stop 的情况。尚不能判定全部由 OCR 引起，未将该档完整交互计为通过。
- 恢复 150% 后相同 CTest 通过 1/1，零跳过，用时 486.21 秒。首次聚焦点击与释放未进游戏，下一次收到完整 down/up。PIE 取得原生捕获，Stop 后释放，再次 Play 无旧捕获。另用项目副本探针核对第二次 Play 可重新申请并取得原生捕获。正式证据见 `Build/Windows/Tests/IE/Observe/Edit-stdout.log` 与 CTest 日志。复跑会重建 IE 测试目录。
- 中文布局切换和恢复已验证，定向投递拼音按键得到 zhongwen，无法证明真实输入法组合、候选框或提交行为。XInput 槽位 0–3 仍均为 1167，未连接实体手柄。系统只报告一台显示器，未验证跨屏。

### 编辑器两档缩放回归（2026-12-20）

本轮只修改实窗观察器和验收记录。以上 100% 搜索与 Stop 失败保留为历史记录。最终复验提交 `69f93ff`，tree `24a5f3bf663604df101837e6107dc571697dc018`。在 Windows 严格版本锁下分别运行以下命令，五次产品启动均由窗口实测确认当前档位。结束后读取系统有效 DPI 为 144。

```powershell
ctest --preset windows-full -j 1 -R '^SceneGraph[.]InteractiveEditor(ProcessOwnership)?$' --no-tests=error -V
```

| 缩放 | InteractiveEditor | InteractiveEditorProcessOwnership | 结果 |
| --- | --- | --- | --- |
| 100%（96 DPI） | 521.17 秒 | 2.10 秒 | 2/2 通过，零跳过 |
| 150%（144 DPI） | 517.58 秒 | 2.00 秒 | 2/2 通过，零跳过 |

- 复现时，观察器将搜索框占位文字中的 assets 当作标签，目标 Y 从约 554 偏到 582。现在以同一行的 Refresh 按钮定位。96 DPI 下复用同帧的不同二值化结果，按目标文字匹配，并限定关闭确认框的保存按钮行。未保存状态检查要求读到场景名。保留错误窗口、缺失画面、错误门运动、保存失败、写盘与重开断言。
- 初次修正后，100% 出现诊断栏未展开和窗口恢复时客户区不可读，150% 复跑暴露查询残留、弹窗关闭后取帧失败和数值输入期间失焦。连续点击探针记录了失焦期间 Play/Stop 未切换的现象。观察器在新点击开始前核对所属线程焦点，沿用既有后台激活方式。字段失焦时在发送内容前重新定位，查询通过全选替换。截图暂不可用时限时等待，不重放已发送的输入。
- 两档最终 CTest 都核对了后台捕获拒绝、Stop 恢复作者姿态、再次 Play 无旧捕获，以及最小化、停靠、纹理恢复和独立 Game。另在 96 DPI 下用自建前台窗口、真实 HWND 捕获状态和项目副本票据确认第一次 Stop 释放、再次 Play 无残留且能重新申请捕获，见 `Build/Windows/Tests/DpiCheck/run-195131.log`。144 DPI 前台证据见前节。前台探针与正式回归分别计证，不能据此证明外部切焦时每次点击都能完成。
- 本轮未测系统中文候选、实体手柄、跨屏和相对位移量。手柄后续结果见下节。未重新执行无关平台与全量套件。

### Windows 实体手柄补验（2026-12-20）

使用 `85827a7` 工作区和已有的 Windows D3D12 测试产物。设备为用户提供的第三方兼容手柄，实际品牌和型号未知。Windows 枚举为 Xbox 360 Controller for Windows，VID 045E、PID 028E，Microsoft 驱动 10.0.26100.9278。XInput 槽位 0 在线，1–3 未连接。设备标识只代表系统报告的兼容接口。

| 项目 | 实测与结论 |
| --- | --- |
| 摇杆 | 两根摇杆各轴均采到 −32768 和 32767，归一化范围为 [−1, 1]，释放后回零。WindowGame 输出左杆 82 条、右杆 90 条。左杆 0.2 径向死区逐项复算，82 项最大分量误差小于 1e−7。原始 X 为 0.09375286、0.25782037 且 Y 为零时，输出 X 分别为 0、0.07227545。右杆只有原始值，未独立验证映射死区。 |
| 扳机 | LT、RT 仅采到 0 和 255。RT 两次按下均产生一次 Fire，持续按住未重复触发，松开后清零。未采到中间值，不能据此确认 0.6 按下、0.4 释放的迟滞，未修改阈值。 |
| 门与焦点 | 独立 Game 和 PIE 分别按两次 A。右门前缘的归一化位置分别为 0.62963 → 0.70556 → 0.62963、0.63025 → 0.70588 → 0.63025，左侧参照不动。Escape 交还编辑器后短按、长按 A，282 帧位置均为 0.63025。按住 A 切回试玩也未触发，松开后仍保持关闭。 |
| 拔插 | 两个宿主均观测到断开与恢复，重连后可继续控制。PIE 按住 A 接回时发生误开门，此项未通过。 |

**重连时间线。** 采用独立 XInput 采样与同一进程窗口的门像素位置对照。时间为各轮观察器启动后的毫秒值，不能视为产品内部的精确帧时间。

- 独立 Game 在 66035 断开，86159 首次读到连接且 A 松开，87719 读到按下，相隔 1560 ms。门打开，随后正常按键关门。首轮实际按住时点未确认。
- PIE 在 213963 断开，220814 首次读到连接且 A 松开，222363 才读到按下，相隔 1549 ms。操作者确认从接回前一直按住 A。222348 时门仍关闭，222582 已开始移动，松开前完全打开。231239 松开，240102 再次按下后关门。
- 该设备的重连首批报告与物理持键不一致。仅凭这个序列无法区分延迟上报与连接后用户主动按键。未据此增加全局等待时间。后续可对比另一款手柄或连接方式，核查输入报告与实际按键的时序差异。

在 Windows Full 图上运行 `ctest --preset windows-full -j 1 -R 'InputAxis[.](IndependentThresholds|RadialDeadZoneBeforeSelection)$|DesktopPad[.]|InputLifecycle[.]ReconnectHeld' --no-tests=error --output-on-failure`，7/7 通过，零跳过。合成测试覆盖连接快照已经报告持键的情况，未覆盖上述设备延迟。两个实窗均正常退出，独立 Game 呈现 7412 次、失败 0 次。原始记录在 `Build/Windows/Tests/WA/Observe/pad-20261220-212501` 和 `Build/Windows/Tests/DpiCheck/pad-Game-213013`、`pad-Edit-213223`，均属本地临时证据。

### 按住重连误触发专项排查（2026-12-20）

**结论。** 在 `9411bd4` 工作区复测同一只第三方兼容手柄。未启动游戏时也能观察到先报全零、约 1.57 秒后才交付按键的序列。延迟出现在引擎读取之前，尚不能进一步区分硬件、固件或驱动。物理持键重连仍未通过，未改变产品输入策略。

**对照方法。** 在交互桌面用两个独立线程以同一单调时钟记录 XInput 槽 0 的 `XInputGetState` 和 WinMM 设备 0 的 `joyGetPosEx`。各轮先断开，第一轮在接回前按住 A、接回后保持再松开，第二轮空手接回、稳定后再按一次 A。下表时间为相对采样起点的毫秒数，取 API 返回时刻。包号是采样实际看到的值，不能推断中间没有其他包。

| 操作 | 首次读到连接 | 首次观察到非零包号 | 首次观察到 A 按下 |
| --- | --- | --- | --- |
| 持键接回 | 101537，包号 0，按键全松 | 103110，包号 2，A 按下 | 103110，距连接 1573 ms，WinMM 同时报告 |
| 空手接回 | 122651，包号 0，按键全松 | 124220，包号 2，按键仍全松 | 130655，包号 806，距连接 8004 ms，WinMM 同时报告 |

**引擎回放。** [Win32Gamepad.cpp](../../../Source/Runtime/Application/Private/Desktop/Win32Gamepad.cpp) 在首次成功读取时发布连接快照，后续按控件差异发事件。上述首份快照中的 A 为松开，因而未进入持键等待释放状态。首个 A 按下被正常识别为一次新按下。用 Windows Full 编译数据库和 `PanguDesktopHostTests` 链接依赖，在临时夹具中经 GamepadPump、InputSystem 和 kInteract 回放所记录的连接与按键样本。未将回放的轮询间隔作为帧时间证据。

| 回放输入 | 现有逻辑 | 临时试验，仅在重连初期跳过包号 0 的全零样本 |
| --- | --- | --- |
| 实测两轮共 8646 条记录，预期只有第二轮触发 | 触发 2 次，第一轮误触发 | 触发 1 次，符合本设备预期 |
| 合成反例，重连后包号 0 持续中立，3 秒后用户首次按 A 时变为包号 1 | 正确触发 1 次 | 触发 0 次，漏掉正常输入 |

[Microsoft 的 XINPUT_STATE 文档](https://learn.microsoft.com/en-us/windows/win32/api/xinput/ns-xinput-xinput_state) 将包号用于识别状态变化，未约定包号 0 表示设备未就绪。不能把兼容设备报告的 VID/PID 当作唯一硬件标识。未采用全局包号过滤或固定延时。若后续需要兼容该设备，优先验证独立的就绪信号，或由用户显式启用设备兼容选项，并保留上表两种输入作为回归对照。

原有 DesktopPad、InputAxis 和 InputLifecycle 定向测试复跑 7/7 通过，临时回放的失败对照单列，未计入正式通过数。回放探针格式和静态检查通过，链接仍有既有 XInput SDK 提示。此处已归档关键输入及反例，复核无需依赖本地临时目录。

**处理决定（2026-12-21）。** 本阶段保留现有重连保护逻辑，不增加固定延时、零号包过滤或设备特例。按住重连误触发作为已知兼容性问题延期处理，保留未通过记录。现有证据不足以判定手柄硬件故障。

有其他型号可用时，优先用 USB 有线连接的微软原装 Xbox Series 手柄，在同一台 Windows 主机上重复上述两轮对照。记录型号、驱动、连接方式、首份快照和首次按下时间，并在 Game 与 PIE 核对门的响应。按住接回应保持门不动，释放后重新按下才触发。空手接回后第一次主动按下应立即生效。若多个型号稳定复现同类误触发，再评估引擎通用方案，同时保留首次正常按键的反例测试。

### Windows 中文输入法补验（2026-12-21）

修复提交 `ba57de4`，tree `8de0c8818bed163c524613b8920975089546a554`。Windows 144 DPI，使用 Windows Full 测试图新构建的 PanguEditor 和 InteractiveEditor 项目副本。仅在自建编辑器获得前台和搜索框已有焦点后，通过系统中文拼音逐键输入。结束时恢复原英文布局并正常退出。早期直接投递窗口消息只得到字母，切换布局与按键紧邻时还出现过混合输入。以下记录针对稳定聚焦和输入法已启用的状态。

- 修复前，组合串不写入搜索值，ImGui 因此仍绘制空字段提示。输入 zhongwen 后能看到拼音尾部混入 Search assets 的剩余字符。新测试 `EditorText.AssetSearchCompositionHidesHint` 在原实现因提示仍可见而失败。修复后仅在资产搜索框活动且存在预编辑时隐藏提示。取消后提示恢复，搜索值保持为空。
- 实窗中预编辑 zhong'wen 时资产树保留，左方向键能移动组合光标。Space 只提交一次“中文”，数字 2 选中“仲文”。提交后列表才过滤。Escape 取消后仍能继续输入。组合中点击场景会清空预编辑并恢复搜索提示。
- PIE 期间输入 e、取消、组合、提交和切焦，采样画面中门前缘保持在客户区 X=954。回到场景后再次按 E，门前缘移至 X=1026。编辑器客户区截图不包含系统候选浮窗，未据选词成功推断浮窗位置正确。本轮未单独确认选区高亮，后续结论见文末人工目视补验。
- `cmake --build --preset windows-full --target PanguSceneEditorFrontendTests` 和 PanguEditor 目标构建成功。`ctest --preset windows-full -j 1 -R 'PanguSceneEditorFrontendTests[.]|DesktopText[.]' --no-tests=error --output-on-failure` 通过 45/45，零跳过。OriginGame 的 Windows Modular Editor 构建成功。格式检查通过，clang-tidy 仅余既有诊断。实窗证据在 `Build/Windows/Tests/IME-20261221-084813`，修复前对照在 `Build/Windows/Tests/IME-20261221-084009`。

### Windows 相对鼠标位移补验（2026-12-21）

引擎提交 `45452e6`，tree `4ff0778363bf473c70d86514b90ab5430842a7c8`。在 Windows 3840 × 2160 单显示器上，按 WindowProject 独立项目的配置与部署流程构建 Modular 和 Monolithic，均设置 `PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF`。以下是额外的实窗探针结果。产品、正式测试夹具及引擎实现未改动。

**方法。** 在独立测试副本中登记 `WindowGame.Look`，绑定 `Mouse.Motion`，类型为 Axis2D，行为为 Delta。先验证窗口化和无边框往返、捕获及最小化释放。恢复前台后，等待相对模式请求 9 成功，确认 HWND 归属、本次自建进程、前台状态和客户区裁剪。通过 Win32 SendInput 发送相对移动，不发送点击。仅在该窗口内读取 WM_INPUT 的原始 X/Y 并继续原有消息分派。将原始数据、StepView.RawEvents 中的 MouseMotionEvent 及每个模拟步的动作值分开记录。测试覆盖 Windows 软件生成的相对位移，不测鼠标硬件传感器精度或实体移动距离。

| 缩放 | 800 × 600 逻辑客户区对应像素 | Modular | Monolithic |
| --- | --- | --- | --- |
| 100%（96 DPI） | 800 × 600 | 12/12 | 12/12 |
| 150%（144 DPI） | 1200 × 900 | 12/12 | 12/12 |

每组按顺序发送 `(17,-11) (-17,11) (0,23) (0,-23) (31,0) (-31,0) (7,-5) (13,19) (-4,-3) (-16,-11) (2,1) (-2,-1)`。四组均为 12 条原始移动、12 条游戏事件，逐条数值与顺序一致，合计 48/48。各组实测分别落在 9 个有输入的模拟步中。第七至九条同一步相加为 `(16,11)`，最后两条同一步抵消为 `(0,0)`。所有步的动作等于该步原始位移之和，后续空闲步归零。请求 10 解除裁剪和捕获，退出后无残留窗口或进程。系统已恢复至 144 DPI，光标活动范围恢复至完整桌面。

- 在原始日志副本中分别引入 1.5 倍缩放、重复事件、漏事件、后续步残留，四个负对照均被拒绝，未改动的对照通过。实窗 4 组通过，零失败、零跳过。临时探针经 clang-format 和两种消费图的 clang-tidy 检查。原始证据位于 `Build/Windows/Tests/RM21` 下的 `Modular-144-165431`、`Monolithic-144-165419`、`Modular-96-165547` 和 `Monolithic-96-165606` 各自的 `configured/stdout.log`。
- 根测试图先后在其他目标的 GoogleTest 发现阶段超时。直接执行测试程序及分目录运行均通过，最终根目录复跑 `ctest --preset windows-full -j 1 -R 'DesktopPointer[.]LogicalAndRaw|DesktopInput[.]OnlyDeliverCurrentWindowOnce|InputAxis[.]ClampAfterSummingAllSources|InputAxis[.]Composition' --no-tests=error --output-on-failure` 通过 4/4，未重复计数。
- 结合此前独立 Game 默认配置、部分覆盖、重复启动与场景恢复证据，勾选 Task 17 的独立 Game 项。设备和显示项仍保留，跨屏和手柄相关缺项见前文，中文输入法结论见下节。

### 中文输入法人工目视补验（2026-12-21）

在 Windows 144 DPI（150%）下使用已包含 `ba57de4` 修复的测试编辑器和场景项目副本。以下两项由操作者在实窗中确认。

- **候选窗位置通过。** 在 Assets 搜索框逐键输入 `zhongwen`，预编辑显示 `zhong'wen`。系统候选窗靠近当前输入位置，未遮挡拼音，文字清楚。位置依据现场目视，编辑器客户区截图不包含系统浮窗。
- **已提交中文的选区高亮通过。** 空格提交“中文”后按 Shift+左箭头，只有“文”显示蓝色选区背景，“中”未被选中，两个字均可清晰辨认。
- **未提交拼音的范围选择暂不适用。** 本次使用微软拼音时，按 Shift+左箭头只移动了预编辑光标，未产生可供目视核对的选区。此项不计为实机通过，也不阻塞本阶段合并。保留 `EditorText.CompositionAndScale` 的合成选区输入覆盖。后续遇到能产生非空预编辑选区的输入法时，再核对高亮范围。

观察期间未保存场景改动。退出时恢复原英文键盘布局，窗口正常销毁。临时证据位于 `Build/Windows/Tests/IME-20261221-170428`，其中 `pre.png` 和 `sel1.png` 分别记录预编辑及已提交文字的选区。

## 最终收尾

### 增量评审与修复

上次整分支修复复审止于 `ae1c93e`。本轮检查至 `2be2e5f` 的 17 个提交、6 个文件。产品增量是 `ba57de4` 的资产搜索预编辑提示修复，其余为观察器、测试与归档。修复提交 `e857d02` 仅调整测试，两个评审方向复核通过。

- **规范。** 96 DPI 下首份 OCR 读到标题但漏掉星号时，脚本曾提前判定文档已保存。现在合并同帧识别结果，任一读数确认标题带星即判为未保存，标题均不可读时保持未知。统一标签页等待范围，明确 96 DPI 字母归一化开关的含义。
- **规格。** `EditorText.CompositionAndScale` 现在检查前景绘制列表中高亮矩形的四条边，只允许覆盖“中文”的第一个字，容许一个物理像素的对齐误差。两字高亮反例触发宽度断言。此测试覆盖合成选区，不改变微软拼音的实机判定。

### 最终验证

最终测试提交 `e857d025685219fde454d730c925aa698ec52ec0`，tree `b37eab2e4aab644d8bb809520a73b02e5c416344`。最后的归档只修改本计划。

| 验证 | 结果 |
| --- | --- |
| 同帧 OCR 对照 | 5 组输入各检查已保存和未保存两种预期，改前 2/10 失败，改后 10/10 通过。回放需沿用观察器的物理像素设置。初次回放未设置，150% 截图标题不可读。修正回放环境后，按正式阈值检查 96、144 DPI 各 6 张历史实窗截图，12/12 通过。 |
| 定向构建与测试 | `cmake --build --preset windows-full --target PanguSceneEditorFrontendTests PanguDesktopHostTests` 成功。`ctest --preset windows-full -j 1 -R '^(PanguSceneEditorFrontendTests[.]|PanguDesktopHostTests[.]DesktopText[.]|SceneGraph[.]InteractiveEditorProcessOwnership$)' --no-tests=error --output-on-failure` 通过 46/46，零跳过。 |
| 实窗整条流程 | `ctest --preset windows-full -j 1 -R '^SceneGraph[.]InteractiveEditor$' --no-tests=error -V` 严格 Git 锁下 144 DPI 通过 1/1，零跳过，用时 859.64 秒。包含同帧星号漏读和标题不可读对照，以及编辑、试玩、恢复、停靠、重开和独立 Game。此次走后台捕获拒绝路径。96 DPI 实窗沿用 `69f93ff` 的记录，补做上述同帧回放，未重新切换系统显示设置。 |
| 静态检查 | 修改的 C++ 测试通过 clang-format 和实际测试图 clang-tidy 检查。仍有既有 SceneDocumentSession.h 冗余初始化和 SDK XInput 链接警告。 |
| 累计覆盖 | 与 `ctest --preset windows-full -N` 逐名比对，当前 639 项均有通过记录，名称差集为空。含此前 638 项和新增资产搜索提示用例。最终修改后执行了其中 47 项。未重复运行整套或无关平台专项。 |

### 遗留项与归档边界

- 实体手柄按住 A 重连误触发仍未通过。按用户决定保持引擎行为，等待跨型号对照。右摇杆独立死区、扳机迟滞中间值、跨屏迁移待具备设备条件后补验。微软拼音未提交组合串的范围选择在本次实测中暂不适用。
- 保留首轮 EngineHostDestructor 偶发异常及其复验记录。后续可加强实际键盘布局、全屏请求令牌、Busy 时的卸载拒绝和 UTF-16LE 包路径检查。旧警告与补验结果见前文。
- 正式测试和本计划长期保留。历史路径只标识当时的本地证据，测试根会在复跑时重建。计划临时目录中的探针、日志、评审包和执行记录在归档后清理。构建产物按各宿主原有生命周期管理。
