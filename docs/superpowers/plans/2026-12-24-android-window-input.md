# Android 窗口、触摸输入与 Vulkan 恢复第五阶段 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用 OriginGame 正式 ARM64 APK 打开 `Scenes/origin.scene.json`，让真实触摸经项目映射驱动门，在同一 Activity 暂停、撤销和重建 Vulkan 窗口后继续原模拟。

**Architecture:** NativeActivity 和 NDK Glue 保留入口、事件泵和原生窗口所有权。Window 适配窗口状态和触点，Application 按回调顺序接入已有 InputSystem、GameInput 和 RunGraphicsSession。ProjectHost 从包内加载 Recipe，Tests 负责观察、对照和失败判定。

**Tech Stack:** C++23、NDK Clang / libc++、NativeActivity、Vulkan / The Forge、CMake 4.0+、Gradle、GoogleTest、CTest、PowerShell、ADB。

**Spec:** [窗口、输入与场景编辑器设计](../specs/2026-12-16-window-input-scene-editor-design.md#分阶段交付与验收)，重点读移动端重建、暂停、触摸分组、OriginGame 行为对照及阶段 5。配套阅读 [Window](../../../wiki/runtime/window.md)、[Input](../../../wiki/runtime/input.md)、[Android 工具链](../../../wiki/foundation/android-toolchain.md)、[Tests 维护规范](../../../Tests/README.md#平台验证与验收记录)。

## Global Constraints

- 五个平台上的独立 Game 与桌面 PIE 共用动作定义和映射规则。门只响应 `OriginGame.Interact`，不改项目默认场景、门逻辑和映射，不向产品植入验收脚本或模拟 E 键。
- 移动端沿用系统回调。两个模块不得重复轮询同一消息队列。Window 不依赖 Input、Renderer 或玩法，Input 不依赖 Window。无窗口目标和 Cook 保持隔离。
- 原始事件按接收顺序保留，由 InputSystem 分配序列号。视图逻辑坐标左上为原点，X 向右、Y 向下，Renderer 使用物理像素。
- 普通失焦保留模拟和呈现。移动端进入后台或表面失效时暂停模拟和呈现，禁止游戏输入。恢复重置计时基准，不补算暂停时长。
- 每次挂接尝试分配新代次。`APP_CMD_TERM_WINDOW` 返回前完成同步解绑。保留 EngineHost、Game Module、World、InputSystem、InputContext、已激活的 MappingContext 及其优先级。
- 进程被杀后的恢复、外接键鼠和手柄、软键盘、移动编辑器、Overlay、虚拟按钮和 iOS 均不在本阶段。
- Windows 宿主使用 SDK 37、NDK `30.0.16248370`、`arm64-v8a`、`agdkDebug`，分别验证 Monolithic 和 Modular。产物名称不加平台名。CMake 仅接线，新改 CMakeLists 使用 4.0 最低版本并校验 Clang。
- 按 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md) 使用 Result / Status、无异常、保留 RTTI。测试按编译、最终链接、宿主检查、设备实跑分项记录。设备缺失时保留未验收项。

## Review Focus

1. 主指抬起导致 Android 指针索引重排，剩余手指和新加入的手指都不能重新开门。任务 2、5。
2. 系统在模拟步前取消整组触摸，既不能开门也不能吞掉其他来源的变化。任务 2、5。
3. 一次 Poll 内发生失焦、暂停、恢复，末态相同也必须清理积压输入并重置时钟。任务 3。
4. 新窗口复用原地址，迟到的绘制、尺寸和触摸不能污染新窗口，解绑繁忙也不能提前归还窗口。任务 4。
5. APK 有场景但缺少映射成员，或观察到的是重启后的新进程，不能误报交互或恢复成功。任务 1、6。

---

## 基线与文件分工

基线为 `main@604190e`，与 `feat/window-input-scene-editor@c6c48fd` 的 tree 均为 `4299fb356dc72bc12826070fe055c9b6937295fc`。第五阶段已完成，见[验收记录](#第五阶段验收记录)。执行前核对基线和本地改动，不回滚用户工作。下文文件均相对仓库根目录，任务内以反引号标出的目录为前缀。

| 文件组 | 已有行为与本次改动 |
| --- | --- |
| `cmake/PanguProject/`、`Source/Runtime/ProjectHost/` | 现有 Cook、StageAssets、Gradle 已处理 Input 成员。补生成清单和 AAssetManager 读取，不再建 Cook 链。 |
| `Source/Runtime/Window/` | 增加可在宿主测试的触点转换、窗口度量及 Android NDK 薄适配。 |
| `Source/Runtime/Application/Private/` | Android.cpp 只注册 onAppCmd，RunFrames 使用空上下文、空请求及固定代次 1。接入项目会话、回调和真实代次，复用 DesktopSurface、RequestQueue。 |
| `Tests/Window/`、`Tests/Renderer/`、`Tests/SceneGraph/` | 分别验证事件与 APK、渲染解绑、门轨迹。现有 DoorParity 仅在 Linux / macOS 的 Editor 测试图注册。 |
| `Templates/Android/app/build.gradle.kts`、`Tests/Window/Android/` | 常规 APK 保留 NativeActivity。可观察构建沿用 presentationProbe，自动化与观测代码放 Tests。 |

### 执行约定

从仓库根目录运行。先执行 `cmake --preset windows-tests`。下列 PowerShell 函数供各任务引用，红灯必须来自新增断言或预期缺失的接口。先列举并核对用例，空集合、错误配置和设备离线均不能算红灯或绿灯。

```powershell
function Invoke-StageFiveTest([string]$Target, [string]$Pattern) {
    cmake --build --preset windows-full --target $Target
    if ($LASTEXITCODE) { throw "Build failed $Target" }
    ctest --preset windows -N -R $Pattern
    if ($LASTEXITCODE) { throw 'Discovery failed' }
    ctest --preset windows --no-tests=error --output-on-failure -R $Pattern
    if ($LASTEXITCODE) { throw "Test failed $Pattern" }
}
$project = (Resolve-Path Projects/OriginGame).Path
function Invoke-OriginPackage([string]$Mode, [string]$Action = 'assembleAgdkDebug', [switch]$Observe) {
    .\Templates\Android\gradlew.bat -p Templates/Android ":app:$Action" "-PpanguProject=$project" "-PpanguLinkMode=$Mode" "-PpanguPresentationProbe=$($Observe.IsPresent.ToString().ToLowerInvariant())"
    if ($LASTEXITCODE) { throw "Gradle failed $Mode" }
}
```

每次提交前，对本任务变更的 C++ 文件执行 `clang-format --dry-run --Werror <文件>`、`clang-tidy -p <实际目标编译数据库目录> <翻译单元>`，NDK 源使用对应 ABI / 模式的数据库。执行 `git diff --check`，只暂存该任务文件，更新本计划的勾选与证据。临时脚本和日志归入 `.superpowers/sdd/2026-12-24-android-window-input/`，永久验收脚本必须纳入 Tests。

### Task 1: 让 Android ProjectHost 能读取包内输入映射

**Files**
- 修改 `cmake/PanguProject/CMakeLists.txt`、`cmake/PanguProject/MobileGameConfig.h.in`、`Source/Runtime/ProjectHost/AndroidGame.cpp`。
- 新建 `Source/Runtime/ProjectHost/MobileInput.h`、`Tests/Window/MobileInputTests.cpp`、`Tests/Window/Android/CheckPackage.ps1`，修改 `Tests/Window/CMakeLists.txt`。

**Interfaces**
- 消费 `pangu_project_desktop_settings(output description)` 生成的规范化 JSON、`project::ReadDesktopSettings(std::string_view json, ProjectSelection& out, std::string& error) -> Status` 及 `input::LoadRecipes(const InputManifest&, const ReadAsset&, std::string&) -> Result<MappingBundle>`。
- 提供 `pg::project::ReadMobileInput(std::string_view settings, const input::ReadAsset& read, std::string& diagnostic) -> Result<input::MappingBundle>`，`pg::app::detail::GameInputSettings() -> std::string_view`。包成员读取器返回 `Result<std::vector<std::byte>>`。

- [x] **1. 写失败测试。** 在 PanguDesktopHostTests 加入 MobileInputTests。用真实 Cook 产物和记录读取顺序的回调，未激活成员用已有 PanguInputParityAssets 的两映射项目。OriginGame 正例按 Tests/SceneGraph/CMakeLists.txt 的 input-cook、input-index 命令在当前测试二进制目录的 MobileRecipes 下生成，显式加入测试目标依赖，不依赖先构建 APK。覆盖无声明、错误路径、缺失、截断、摘要错误、未激活成员损坏、部分读取及完整读取。断言如下。

```cpp
// MobileInput.EmptyManifestNeverReads
ASSERT_TRUE(bundle);
EXPECT_TRUE(bundle->Mappings.empty());
EXPECT_TRUE(reads.empty());
// MobileInput.OriginRegistersGameplay
ASSERT_EQ(bundle->InitialMappings.size(), 1U);
EXPECT_EQ(bundle->InitialMappings.front().Priority, 0);
EXPECT_EQ(reads.front(), "Input/index.json");
EXPECT_EQ(reads.back(), "Input/00000000000000000000000000003000.input.recipe");
// MobileInput.CorruptInactiveMemberFailsStartup
EXPECT_FALSE(corrupt);
EXPECT_FALSE(diagnostic.empty());
```

- [x] **2. 确认红灯。** `Invoke-StageFiveTest PanguDesktopHostTests 'MobileInput[.]'`，应缺少 ReadMobileInput。
- [x] **3. 生成配置。** 仅对 Android 的项目宿主调用现有 JSON 生成函数，按字节数组或经过转义的字符串生成 GameInputSettings，保留 UTF-8、ID、路径、初始顺序及有符号优先级。用 `_pangu_attach_desktop_settings` 和 `ThirdParty::NlohmannJson` 复用解析器，仅取 Input 字段，不应用桌面窗口配置。确认 ProjectSelection 在同一目标的所有翻译单元定义一致。
- [x] **4. 读取包。** 在 MobileInput.h 先解析再 LoadRecipes。AndroidGame.cpp 用 `ReadActivityInputFile(AAssetManager* manager, std::string_view member) -> Result<std::vector<std::byte>>` 打开 `CompiledAssets/` 下已验证的成员，按长度检查、循环读满、RAII 关闭。无映射允许空包，声明后任何失败带成员诊断退出，禁止回退作者 JSON。RunAndroidProject 在启动宿主前读取一次，任务 3 传入会话。
- [x] **5. 核对部署。** CheckPackage.ps1 接收 `-Mode Monolithic|Modular`，按 output-metadata.json 定位唯一 APK。检查 `assets/CompiledAssets/Input/index.json`、上述 ID 的 Recipe 和场景 Recipe，确认无映射源文件，用 AssetRoot.txt 指向的 Stage 产物逐字节比较。用临时 ZIP 副本删掉映射成员，脚本须非零退出且指出成员。
- [x] **6. 验绿。** 重跑步骤 2，另对两种模式运行 `Invoke-OriginPackage $mode` 和 `.\Tests\Window\Android\CheckPackage.ps1 -Mode $mode`，全部通过。保留两种模式的成员清单与 APK 摘要。
- [x] **7. 提交。** `git commit -m "feat: 加载 Android 项目的包内输入映射"`

任务 1 验收：Windows 新增用例先因缺失 MobileInput.h 构建失败，修复后 CTest 发现并通过 9/9。Android SDK 37、NDK 30.0.16248370、ARM64 agdkDebug 的 Monolithic 与 Modular 均完成最终链接和 APK 包检查。两包的 Input 索引、游戏映射 Recipe 和场景 Recipe 与 Stage 逐字节一致，移除映射成员的副本均以非零退出并报告成员路径。三套实际编译数据库的定向 clang-tidy 与 clang-format 通过。接入游戏会话和真机交互由后续任务验收。

- Monolithic APK SHA-256 `C04A9AE4929A314F2AE057A8F17E07CE8584ABD6C09B131442A8A218D9819CC5`
- Modular APK SHA-256 `16039EB47A5D7912CF0895E03B4C5D7EFB6812DF27377A38017BC5E0060FF674`

### Task 2: 在 Window 中转换 Android 多触点与窗口度量

**Files**
- 修改 `CMakeLists.txt`、`Source/Runtime/Window/CMakeLists.txt`、`cmake/PanguApplication.cmake`、`Source/Runtime/ProjectHost/AndroidGame.cpp`。
- 新建 `Source/Runtime/Window/Public/AndroidWindow.h`、`Source/Runtime/Window/Private/Android/Touch.cpp`、`Source/Runtime/Window/Private/Android/Native.cpp`、`Tests/Window/AndroidTouchTests.cpp`，修改 `Tests/Window/CMakeLists.txt`。

**Interfaces**
- `pg::window::android` 内定义 `Point{std::int32_t Id, float X, float Y}`、`Motion{std::int32_t Device, Action Kind, std::size_t Index, std::span<const Point> Points}`，Action 区分 Down、PointerDown、Move、PointerUp、Up、Cancel。每个历史时刻按一组 Move 处理。
- 提供 `TouchStream::Accept(const Motion& motion, float scale, std::vector<Contact>& out) -> Status`、`TouchStream::Reset() noexcept -> void`。Contact 按值包含 Device、Id、逻辑 X/Y 和 Phase（Start、Move、End、Cancel）。Android 专有 `ReadTouch(const AInputEvent& event, float scale, TouchStream& stream, std::vector<Contact>& out) -> Result<bool>` 和 `ReadMetrics(ANativeWindow& window, const AConfiguration& config) noexcept -> Metrics`，Metrics 同时提供像素宽高、逻辑宽高和 Scale。NDK 类型仅用平台条件下的前置声明。

- [x] **1. 写失败测试。** 在 Windows 测试图将 Touch.cpp 编入 PanguWindow，PanguWindowTests 通过导出的 TouchStream 接口调用，避免在消费者中定义 dllimport 符号。AndroidTouch.IndexIsNotIdentity 依次送入 ID 7、3，抬起索引 0，剩余 3 移动，再加入 9。AndroidTouch.CancelAll 在无点列表时取消设备全部存活触点，另一设备同号触点不受影响。AndroidTouch.BadIndexIsAtomic 覆盖越界、重复 ID 和非有限坐标。

```cpp
EXPECT_EQ(ids, (std::vector<int>{7, 3, 7, 3, 9}));
EXPECT_EQ(phases, (std::vector{Phase::kStart, Phase::kStart, Phase::kEnd, Phase::kMove, Phase::kStart}));
EXPECT_FLOAT_EQ(moved.X, 60.F); // 物理 120，缩放 2
EXPECT_FLOAT_EQ(moved.Y, 30.F);
EXPECT_EQ(canceledIds, (std::vector<int>{3, 9}));
EXPECT_FALSE(invalid);
EXPECT_TRUE(rejectedEvents.empty());
```

- [x] **2. 确认红灯。** `Invoke-StageFiveTest PanguWindowTests 'AndroidTouch[.]'` 应缺少 TouchStream。
- [x] **3. 实现转换。** 先验证整批再更新接触表。仅接收触摸屏 Motion，过滤鼠标、键盘及触摸合成鼠标。按 action mask 和 index 提取边沿，Move 按历史时间、指针顺序逐样本复制。Cancel 使用最后有效位置并按开始顺序结束该设备整组，带取消标志的单指抬起只取消该指。Reset 后忽略孤立 Move、Up、PointerDown，直到新的 Down。主指判定留给 Input。
- [x] **4. 实现度量和接线。** 以有效 density / 160 为缩放，缺失或特殊密度回退 1，非正尺寸报告零。配置和窗口尺寸变化重新采样。根构建纳入 Android PanguWindow，Window 链接 android，Android 图形入口及最终宿主链接 Pangu::Window，在项目 kQueries 加入 QueryWindowModule。保持引擎生产、导入及静态目录一致，清屏夹具不要求项目资产。
- [x] **5. 验绿。** 重跑步骤 2、两种模式 Invoke-OriginPackage。检查 Modular APK 含 Window 运行库及其依赖，Monolithic 由最终入口链接 Window，无新增独立 Window 动态库。
- [x] **6. 提交。** `git commit -m "feat: 接入 Android 窗口度量与多触点转换"`

验收记录（Windows 宿主，Android SDK 37 / NDK 30.0.16248370 / arm64-v8a / agdkDebug）

- 新增测试首次构建因缺少 AndroidWindow.h 失败。实现后 AndroidTouch 发现并通过 4 项，覆盖索引重排、设备隔离、非法批次、单指取消与 Reset。
- OriginGame 两种模式均构建成功。Modular APK 中的 PanguWindow 依赖随包部署，Monolithic 宿主含 QueryWindowModule 符号，且 APK 无单独 Window 共享库。
- clang-format 与 diff 检查通过。clang-tidy 使用 Windows 及两个 Android 模式的实际编译数据库，生成的 MobileGameConfig.h 保留既有诊断。配置与尺寸变化的重采样、清屏夹具实跑和设备窗口行为由后续任务验收。

### Task 3: 将项目输入会话和生命周期接入唯一模拟循环

**Files**
- 修改 `Source/Runtime/Application/Private/` 下的 `GameEntry.cpp`、`GraphicsApplication.h`、`GraphicsApplication.cpp`、`Platform/Android.cpp`，新建 `MobileInputSession.h`、`MobileInputSession.cpp`。修改 `Source/Runtime/Application/CMakeLists.txt`、`Source/Runtime/ProjectHost/AndroidGame.cpp`。
- 新建 `Tests/Window/MobileSessionTests.cpp`，修改 `Tests/Window/CMakeLists.txt`，复用 `Tests/Window/GameHostFixture.h`。

**Interfaces**
- 消费任务 1 的 MappingBundle、任务 2 的 Contact，以及 `GameInput::Start(const engine::EngineHost&, input::InputSystem&, const input::MappingBundle&, bool pie) -> Status`。在 `pg::app::detail` 内定义 PG_APPLICATION_API MobileInputSession，拥有一个 InputSystem 和一个 GameInput，后者先析构。
- 提供 `Start(const engine::EngineHost& host, const input::MappingBundle& bundle) -> Status`、`SetState(bool resumed, bool drawable, bool focused) -> Status`、`Submit(input::Event event) -> Status`、`TakeClockReset() noexcept -> bool`、`Advance(GameEntry& entry, double deltaSeconds) -> Result<bool>`、`BeginStop() -> void`、`FinishStop() -> void`。提供 `System() -> input::InputSystem&`、`Game() -> GameInput&` 供绑定与测试。
- 在 GraphicsApplicationPlatform 增加内部借用槽 `BindMobileInput(MobileInputSession* session) noexcept -> void`、`MobileInput() const noexcept -> MobileInputSession*`，默认空。扩展带 Recipe 的 RunActivityEntry 重载，在末尾增加 `const input::MappingBundle& mappings`，原无 Recipe 入口转发空映射。RunGraphicsSession 调用签名保持不变。

- [x] **1. 写失败测试。** PanguDesktopHostTests 中以真实 EngineHost 开启映射，按测试名构造下列顺序。在实际 BeginStep / EndStep 间复制动作与原始事件，验证重复暂停、首次释放和会话身份。

```cpp
// MobileSession.PauseResumeInOnePoll：已交付持续态，失焦，暂停两次，再恢复并接收新按下
EXPECT_EQ(reasons, (std::vector{input::CancelReason::kFocusLost}));
EXPECT_EQ(firstPressCount, 1U);
EXPECT_TRUE(session.TakeClockReset());
EXPECT_FALSE(session.TakeClockReset());
EXPECT_EQ(session.Game().Context(), before);
// MobileSession.SuspendDropsUnseenTouch：步前按下，暂停，恢复，旧移动和抬起
EXPECT_EQ(presses, 0U);
EXPECT_TRUE(raw.empty());
// MobileSession.SuspendEndsOnlyDeliveredState：跨步暂停，恢复两步
EXPECT_EQ(cancels, (std::vector{input::CancelReason::kSessionSuspended}));
EXPECT_EQ(secondChanges, 0U);
// MobileSession.ReleaseBeforePause：正常抬起后暂停
EXPECT_TRUE(released);
EXPECT_TRUE(cancels.empty());
```

- [x] **2. 确认红灯。** `Invoke-StageFiveTest PanguDesktopHostTests 'MobileSession[.]'` 应缺少 MobileInputSession。
- [x] **3. 绑定寿命。** AndroidGame.cpp 传递已加载 bundle。GameEntry.cpp 在 WithGameEntry 外层启动非 PIE 会话，启用已有 waitForWorld 重试。进入图形循环前绑定，停止回调及请求后 BeginStop，确保所有路径在 World 退休后才 FinishStop，清除平台借用。WithGameEntry 返回前的循环回调结束时解除平台指针，BeginStop 允许重复调用。启动失败不得进入首帧。保持无项目清屏夹具的原空上下文路径，项目路径不再另建上下文。
- [x] **4. 接入回调。** Android.cpp 成对注册和注销 `DispatchInput(android_app* app, AInputEvent* event) noexcept -> std::int32_t`。使用 ReadTouch，已处理返回 1，其他返回 0。按顺序将 Contact 转成 input::TouchEvent，设备号按原 32 位位型无损扩宽，Contact 保留 pointer ID，WindowId 为同一宿主稳定标识。复制值并用 steady_clock 标记接收时间，失败保留首错交给 PollEvent。不得保留 NDK 借用或在回调中推进模拟。
- [x] **5. 处理焦点与暂停。** INIT、TERM、RESUME、PAUSE、GAINED_FOCUS、LOST_FOCUS、尺寸或配置变化逐次调用 SetState，WaitForEvent 内同样处理。普通失焦用 LoseWindowFocus，暂停先 SetSuspended，再按需移交焦点，不抢先伪造 Cancel。初始为暂停且无焦点，只有 resumed 且 drawable 才解除 SetSuspended，focused 时用 SetFocus 交还上下文。每次失焦或暂停 Reset 触点，暂停期间及重获焦点前忽略输入。恢复仅允许新 Down。暂停跨越同一 Poll 时也锁存时钟重置，首步从新基准取正时长。
- [x] **6. 驱动模拟与请求。** RunFrames 中有绑定时调用 Advance，内部恰好一次 `entry.AdvanceInput(deltaSeconds, System(), Game().Context(), Game().Requests())`，退出或错误不再 Frame。向 GameInput::Queue 发布实际焦点和会话策略，将标题、尺寸、模式、捕获和相对鼠标能力置 false。主线程用 TakeReady、CanExecute、Finish 完成 ExitGame 并退出，停止后旧票据取消。无 World 场景仍消费输入。
- [x] **7. 验绿。** 重跑步骤 2，增加 MobileSession.ExitAndUnsupportedRequests 检查合法但不支持的标题请求为 `kUnsupported`、退出为 `kSucceeded`、停止遗留请求为 `kCanceled`。另跑 `Invoke-StageFiveTest PanguInputTests 'Touch|Lifecycle'`、`Invoke-StageFiveTest PanguWorldInputTests 'WorldInput'`，两模式重新打包。
- [x] **8. 提交。** `git commit -m "feat: 在 Android 游戏会话交付触摸并处理暂停恢复"`

任务 3 验收：Windows 新增用例先因缺失 MobileInputSession.h 构建失败。通过 7 项 MobileSession、13 项 Input Touch/Lifecycle 和 5 项 WorldInput 用例。新增用例还验证普通失焦后以新 Down 开始手势，以及真实 World 在第二步通过游戏请求退出。Android SDK 37、NDK 30.0.16248370、arm64-v8a、agdkDebug 的 Monolithic 与 Modular 均完成最终链接和 APK 打包。设备上的原生回调、画面恢复与门行为由后续任务验收。

### Task 4: 按原生代次同步撤销和重建 Vulkan 表面

**Files**
- 修改 `Source/Runtime/Application/Private/GraphicsApplication.h`、`Source/Runtime/Application/Private/GraphicsApplication.cpp`、`Source/Runtime/Application/Private/Platform/Android.cpp`、`Tests/Renderer/GraphicsApplicationTests.cpp`。
- 复用 `Source/Runtime/Application/Private/Desktop/DesktopSurface.cpp`、`Source/Runtime/Application/Private/Desktop/RendererShutdown.h` 和 `Tests/Window/SurfaceTests.cpp` 的契约。

**Interfaces**
- 消费 `DesktopSurface::Sync(const Drawable&, std::uint64_t) -> Status`、`Retire(std::uint64_t nativeGeneration) -> Status`、任务 3 的 MobileInput 和 SetState。
- DesktopWindow 增加虚函数 `NativeGeneration() const noexcept -> std::uint64_t`，默认 1，Android 返回单调窗口代次。DesktopWindow 和 GraphicsApplication 各增 `RetireDrawable(std::uint64_t generation) noexcept -> Status`，保留无参版本。GraphicsApplication 增加 `Frame(GameEntry& entry, const Drawable& drawable, std::uint64_t generation) noexcept -> Result<LoopControl>`，使旧请求可被单独验证。

- [x] **1. 写失败测试。** 在现有假后端上用同一窗口地址经历两代。将同步退休重试实现在跨平台的带代次 RetireDrawable 中，测试和 Android 回调共用同一路径。MobileSurface.RetiresBeforeCallbackReturns 令首次 Detach 返回 retirement pending，第二次成功。MobileSurface.IgnoresStaleWork 注入第一代尺寸、帧和撤销。MobileSurface.PauseWithoutTerm 验证零尺寸暂停后相同原生代次允许重新挂接。

```cpp
EXPECT_EQ(order, (std::vector<std::string>{"pause", "detach-busy", "detach-ok", "return"}));
EXPECT_NE(firstAttachment, secondAttachment);
EXPECT_EQ(afterStaleResize, secondSize);
EXPECT_EQ(drawsAfterStaleFrame, drawsBefore);
EXPECT_EQ(detachesAfterStaleTerm, detachesBefore);
EXPECT_EQ(worldStarts, 1U);
```

- [x] **2. 确认红灯。** `Invoke-StageFiveTest PanguRendererTests 'MobileSurface[.]'`，应缺少代次重载或观察到提前返回。
- [x] **3. 传递代次。** Android INIT 为每个新窗口分配非零 64 位代次，重复 INIT 不递增。Poll 返回时同步取该快照的代次，替换零尺寸路径固定值 1。通过 GraphicsApplication::Sync 更新 Present 使用的 NativeGeneration，绑定与解除 GameInput 的请求队列。已封存或更旧的代次在调用玩法、重设 CurrentDrawable、绘制及退休前全部挡住。DesktopSurface 的 Attempt 仍独立递增。原生同步触摸立即处理，跨代清空接触表。MobileSurface.StaleTouch 在 TERM 后给新窗口送旧 Move / Up，断言零次交互，新 Down 恰好一次。
- [x] **4. 同步撤销。** TERM / DESTROY 先暂停，再清除当前 Drawable 并调用带代次 Retire。仅 pending 沿用 kSurfaceRetirementRetryDelay 有界重试，失败时在窗口仍有效时调用 CloseRendererWithSurface，保留原错误并终止循环，持借用时遵循已有 Fatal 保护。解绑完成才写 window-retired，返回后不得访问旧地址。重复撤销幂等。无窗口时阻塞等事件，避免轮询空转。
- [x] **5. 验绿。** 重跑步骤 2，再运行 `Invoke-StageFiveTest PanguRendererTests '^Application[.]|MobileSurface[.]|SceneRecovery[.]'`。核对不可恢复错误、等待中销毁、未挂接即 TERM、相同地址重建和一次正常恢复。两模式打包通过。
- [x] **6. 提交。** `git commit -m "fix: 在 Android 窗口归还前同步解除 Vulkan 表面绑定"`

任务 4 验收：Windows 首次构建因缺少带代次的 Frame 和 RetireDrawable 重载失败。新增 7 项 MobileSurface 用例通过，与 Application、SceneRecovery 和 DesktopSurface 合计 27 项定向回归通过。Android SDK 37、NDK 30.0.16248370、arm64-v8a、agdkDebug 的 Monolithic 与 Modular 完成最终链接和 APK 打包。真机 Vulkan 恢复与门行为由任务 6 验收。

### Task 5: 用生产门逻辑建立触摸与 E 键的逐步对照

**Files**
- 修改 `Tests/SceneGraph/DoorParityTests.cpp`、`Tests/SceneGraph/CMakeLists.txt`、`Tests/SceneGraph/README.md`，新建 `Tests/SceneGraph/DoorReplay.h`。消费 `Projects/OriginGame/Assets/Scenes/origin.scene.json`、`Projects/OriginGame/Assets/Input/Gameplay.input.json` 和 `Projects/OriginGame/Source/OriginGame/Door.cpp`，不修改这些产品文件。

**Interfaces**
- 复用 DoorParity 的真实 Cook Game、源映射 Play、ObserveStep 和节点 `0x1003`。将 ObserveStep 的末尾增加 `double deltaSeconds = kDeltaSeconds`，替换内部固定实参。提供 `ReadDoorReplay(std::string_view path) -> Result<std::vector<DoorSample>>`，DoorSample 保存 Step、DeltaSeconds、Presses、Held 和 X。读取任务 6 导出的 TSV，每行依次为从 1 开始的连续步号、正有限秒数、非负次数、0/1、有限世界 X。

- [x] **1. 写失败测试。** DoorParity.TouchMatchesKeyboard 在独立 World 送入触摸，Play 送等效 E。按 0.25 秒逐步执行首指按下、附加指按下、主指抬起、剩余指移动并新增一指、全抬起后新按下。另测同一步两次完整点击、步前取消、跨步取消和暂停清理。DoorParity.ReplayRejectsGaps 拒绝缺步、空文件、NaN 和尾随数据。

```cpp
EXPECT_EQ(presses, (std::vector<std::size_t>{1, 0, 0, 0, 1}));
EXPECT_EQ(held, (std::vector<bool>{true, true, false, false, true}));
EXPECT_NEAR(x.at(4), 0.45 + 0.27 * 0.36, 1e-12);
EXPECT_EQ(doubleTap.Presses, 2U);
EXPECT_EQ(canceledBeforeStep.Presses, 0U);
EXPECT_EQ(canceledAfterStep.Presses, 0U);
EXPECT_EQ(touch.Pose, keyboard.Pose);
EXPECT_FALSE(missingStep);
```

- [x] **2. 确认红灯。** 从 Windows 执行以下命令，预期缺少回放接口。若已有同配置测试树，复用它。这里仅运行无实窗测试。

```powershell
ssh -o BatchMode=yes moozen-ubuntu 'cd /home/moozen/WindowsGit/PanguEngine && cmake --preset linux-tests -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON && cmake --build --preset linux-full --target PanguSceneEditorFrontendTests && ctest --preset linux --no-tests=error --output-on-failure -R "DoorParity[.]"'
```

- [x] **3. 实现对照。** 拆出共享 World 准备与采样，保留原键盘、手柄和 PIE 用例。逐步检查次数、Held、完整变换以及位移序列 0.09、0.18、0.27、0.36、0.27。步前取消保留原始 Start / Cancel，跨步只发一次 SystemCanceled，暂停恢复首步不重复按下。复跑已有 TouchTests 的多来源撤销顺序。
- [x] **4. 实现实录回放。** DoorParity.TouchMatchesKeyboard 常规使用固定向量。设置 `PANGU_DOOR_REPLAY` 时额外从闭门初态另起 World，按实录次数及最终 Held 生成配对 E 按下和释放，记录回放文件与总步数，使用原始 delta 推进一次，逐步比较提交后的 X，误差限 1e-6。原始触摸与预期次数由任务 6 独立核验，不能用实测 X 生成输入。指定文件缺失时必须失败。
- [x] **5. 验绿。** 重跑步骤 2，固定向量及原用例通过。另用首行 `1<TAB>0.25<TAB>1<TAB>1<TAB>0.4824` 验证回放，改为 0.45 必须报第 1 步不符。
- [x] **6. 提交。** `git commit -m "test: 对照主触点与键盘驱动的门轨迹"`

任务 5 验收：Ubuntu Editor Modular 的实际编译数据库验证新增测试因缺少 `DoorReplay.h` 编译失败。最终目标成功链接，无窗口 DoorParity 3/3，InputTouch 7/7。单步回放的世界 X 为 0.4824 时通过，改为 0.45 时在第 1 步失败，指定缺失文件也失败。设备实录回放由任务 6 验收。

### Task 6: 使用 OriginGame 完成双模式真机验收和证据归档

**Files**
- 新建 `Tests/Window/Android/DoorObserver.cpp`、`Tests/Window/Android/ObserveDoor.ps1`、`Tests/Window/Android/CheckDoorTrace.py`、`Tests/Window/Android/test_door_trace.py`。修改 `Templates/Android/app/build.gradle.kts`、`cmake/PanguProject/CMakeLists.txt`。
- 新建 `Source/Runtime/Application/Private/MobileObservation.h`，修改同目录 `GameEntry.cpp`、`GraphicsApplication.cpp`、`Platform/Android.cpp`。更新 `Tests/Window/README.md`、`Tests/README.md`、`wiki/runtime/window.md`、`wiki/runtime/input.md`、`wiki/foundation/platform.md` 与本计划。

**Interfaces**
- 在 Application 内部提供 `BindMobileObservation(MobileObservation* observer) noexcept -> void`，以 PG_APPLICATION_API 导出给同一线程的平台入口，仅借用到 RunActivity 返回前。观察接口 `Loaded(ecs::World& world, std::span<const scene::InstanceBinding> published) -> void`、`Advanced(ecs::World& world, double deltaSeconds) -> void`、`Stopping() -> void`。生产默认空，接口不含产品动作、场景键和测试判定。
- ObserveDoor.ps1 参数为 `-Mode Monolithic|Modular -Serial <设备> -Output <目录> [-Observe]`，读取本次模式的 APK 元数据，输出 logcat、截图、窗口时间线、设备和包信息。CheckDoorTrace.py 接收 `--log <文件> --out <TSV>`，失败非零且指出首个异常步，输出遵循任务 5。

- [x] **1. 写观察器反例。** 在 test_door_trace.py 用小型内存记录分别改变一项。覆盖进程或 Activity 替换、World 或上下文重建、旧代次呈现、缺失同步退休、后台推进、恢复补时、取消误触、附加指触发、漏步及缺失真实多指证据。

```python
def test_same_address_new_generation(self):
    self.assertEqual(check(self.valid_trace), self.expected_rows)

def test_restart_cannot_prove_resume(self):
    with self.assertRaisesRegex(ValueError, "session"):
        check(self.changed_session)

def test_second_finger_cannot_toggle(self):
    with self.assertRaisesRegex(ValueError, "press"):
        check(self.extra_press)
```

- [x] **2. 确认红灯。** `python -m unittest discover -s Tests/Window/Android -p test_door_trace.py` 应缺少 CheckDoorTrace。
- [x] **3. 接入只读观察。** 将已有 panguPresentationProbe 开关传给项目 CMake，仅为开启观察的 OriginGame 图形宿主编入 DoorObserver.cpp，常规包及独立项目不得依赖 Tests。GameEntry 在 LoadSceneRecipe 成功后通知 Loaded，使用根 InstanceBinding 和节点 0x1003 定位门。观察器沿用 DoorParity 的 OnUpdate 读取 Actions，在 AdvanceInputSimulation 成功后 Advanced 采样 WorldTransform，销毁 World 前 Stopping 注销。禁止修改步长、触摸、门或模拟状态。无观察器时不遍历实体、不输出逐帧日志。
- [x] **4. 记录证据。** 每次实跑保存 APK 哈希、链接模式、设备序列号、系统版本、Activity 身份、PID、画面和生命周期。以下内部数据仅在观察包采集，常规包对应字段标为不可观测。观察包额外记录会话序号、World 与 Context 身份、映射 ID 与优先级。记录焦点、暂停、重置基准、原生和挂接代次、回调进出、解绑结果、输入设备与接触 ID、阶段及坐标。按实际模拟步输出连续序号、可往返的秒数、PressCount、Held、取消原因及门世界 X。使用同一轮次标记关联日志，禁止拼接多次启动的记录。
- [x] **5. 实现核验。** `CheckDoorTrace.check(records) -> list[tuple[int, float, int, bool, float]]` 按原生接触序列独立推导主指资格，区分步前取消与已交付取消，检查窗口撤销顺序和暂停期间零步、零呈现。按恢复时的时钟基准和首步时间核对 delta。验证运动中撤销、原进度连续、恢复后新触摸有效。拒绝空轨迹、缺项和测试反例。重跑步骤 2，全部通过。
- [x] **6. 准备设备。** 遵守 [Android 真机操作指南](../../misc/unlock-android-screen.md)，运行 `adb devices -l` 并选定唯一授权设备，设置 `$env:ANDROID_SERIAL`。ObserveDoor.ps1 用对应序列号，先核对安装包与本次构建匹配，显式传 `--es scene Scenes/origin.scene.json`。普通包启动 android.app.NativeActivity，观察包启动现有 PresentationProbeActivity。复用 [现有呈现验收](../../../Tests/Renderer/PresentationCheck/AndroidStudio/README.md) 的 SurfaceFlinger 与 PixelCopy，普通包用前台实屏截图。超时、崩溃、场景错误、截图来源不明均保留现场。
- [x] **7. 分别安装两种构建并实测。** 从仓库根运行下列循环。脚本逐项提示操作者，等待对应证据后再继续。常规包先完成实际触摸、前后台和画面验收，随后安装观察包。每次启动前由 ObserveDoor.ps1 保存当前包的 APK 和元数据到对应输出目录，避免被同模式下一次构建覆盖。

```powershell
foreach ($mode in 'Monolithic','Modular') {
    foreach ($observe in $false,$true) {
        $output = "Build/Android/Tests/Window/$mode/Observe-$observe"
        Invoke-OriginPackage $mode installAgdkDebug -Observe:$observe
        .\Tests\Window\Android\CheckPackage.ps1 -Mode $mode
        .\Tests\Window\Android\ObserveDoor.ps1 -Mode $mode -Serial $env:ANDROID_SERIAL -Output $output -Observe:$observe
        if ($observe) {
            python Tests/Window/Android/CheckDoorTrace.py --log "$output/device.log" --out "$output/door.tsv"
            if ($LASTEXITCODE) { throw "Trace failed $mode" }
        }
    }
}
```

| 真机操作 | 必须取得的结果 |
| --- | --- |
| 冷启动指定场景，门外任意位置按下并保持，拖动 | 闭门 X 为 0.45，首指按下即开门，未抬起已运动，移动不重复切换。 |
| 保持第二指，抬主指，再加第三指，最后全部离开 | 只产生一次交互。下一组按下有效，门运动途中可反向。 |
| 持指触发系统手势拦截 | 观察实际 ACTION_CANCEL 及后续全新按下。普通 UP、失焦或仅切后台不能证明系统取消。 |
| 门运动中切后台，再回同一 Activity | 无追帧、无旧触点重放、恢复后可再次反向。若切换未触发 TERM，单列暂停成功，继续取得实际 TERM / INIT。 |
| 同进程同 Activity 失去并恢复窗口 | 两代窗口均有真实呈现和画面，解绑早于 TERM 返回，映射、会话、World 及门进度连续。系统杀进程的轮次单列。 |

- [x] **8. 回放实录。** 对每个模式执行以下命令。必须实际读到对应文件并打印核对步数，逐步一致。Ubuntu 从共享路径读取版本化测试和设备产物。

```powershell
foreach ($mode in 'Monolithic','Modular') {
    ssh -o BatchMode=yes moozen-ubuntu "cd /home/moozen/WindowsGit/PanguEngine && PANGU_DOOR_REPLAY=/home/moozen/WindowsGit/PanguEngine/Build/Android/Tests/Window/$mode/Observe-True/door.tsv ctest --preset linux -V --no-tests=error -R 'DoorParity[.]TouchMatchesKeyboard'"
    if ($LASTEXITCODE) { throw "Replay failed $mode" }
}
```

- [x] **9. 跑相邻回归。** 按 [Android Vulkan 真机验收](../../../Tests/Renderer/PresentationCheck/AndroidStudio/README.md) 的命令对两种模式各运行原五场景、默认场景和独立 FirstFrame 生命周期。按模式重新安装匹配的包。分别核对两代呈现、宿主关闭和清屏夹具无项目依赖。Windows 执行 `cmake --build --preset windows-full` 后运行 `ctest --preset windows --no-tests=error --output-on-failure -R '^(Input[.]IndependentProject|Window[.]IndependentProject|Renderer[.]Headless)$'`，逐名确认独立项目和无窗口检查被选中。
- [x] **10. 归档与提交。** 恢复设备现场。同步 Wiki 和 Tests 入口，在下表按源码 tree、关键提交、Windows 宿主、设备、模式、包类型、测试计数、证据路径记录状态。缺少物理操作、权限或条件时逐项说明，其他可执行检查继续。执行 `git diff --check` 后 `git commit -m "test: 验证 Android 真机触摸与 Vulkan 窗口恢复"`。

## 第五阶段验收记录

Android 包内映射、触点分组、Application 暂停与窗口解绑由任务 1–5 接入。任务 6 只读观察提交为 `80e11d7`（tree `40047e7252da45a0bad29273a66d7b883c2440e5`），取消回调诊断与采集确认门为 `edad3b7`（tree `a65ac93449391165d63be683b55fb00b4964af9b`）。PixelCopy 测试夹具修复为 `f575538`（tree `33dbd4bbfe1b81dd024a8151d18323d5701bc1a2`）。Windows 宿主使用 SDK 37、NDK `30.0.16248370`、ARM64 `agdkDebug`。设备为 Xiaomi 23127PN0CC（houji），Android 16 / API 36，Adreno 750。每轮 `run.json` 记录完整 APK SHA-256、设备序列号、PID、Activity、链接模式和物理输入来源。

| 验收项 | 状态 | 证据 |
| --- | --- | --- |
| 映射与包内容、无窗口隔离 | 两模式普通与观察 APK 均完成最终链接、成员比对和缺少 Recipe 的负对照。Windows `windows-full` 构建通过，`Input.IndependentProject`、`Window.IndependentProject`、`Renderer.Headless` 共 3/3。 | `Build/Android/Tests/Window/<模式>/Observe-<类型>/final-artifact/package-check.log`，`Build/Android/Tests/Window/Stage5-20261224/windows-full-clean.log`、`windows-isolation-clean.log`。 |
| 触摸、暂停、代次与同步解绑 | Windows 定向 80/80（`80e11d7`）。Python 红灯为缺少 `CheckDoorTrace`，初次 17/17，终审修复后 24/24。两模式 NDK 编译数据库的任务源码无静态检查诊断。 | `Build/Android/Tests/Window/Stage5-20261224/windows-focused.log`、`task-6-green-final.log`、`task-6-tidy-*.log`、`final-fix-report.md`。 |
| 固定步与实录回放 | Ubuntu 部分覆盖回放实际读取 Monolithic 19396 步、Modular 首轮 7431 步和操作者确认的重试 43836 步，各 1/1。每轮门 X 对照的最大绝对差为 1.11e-16，无失败步。这三轮未取得主指系统取消，严格补测结果见下文。 | 每模式 `Observe-True/physical/partial-door.tsv`，Modular `Observe-True/physical-retry/partial-door.tsv`，`task-6-replay-*.log`。 |
| Monolithic 常规包 / 观察包 | 常规包实体多指只切一次、恢复后可反向，同一 Activity 两代实屏。观察包有设备 ID 7 的多指序列、两代 PixelCopy 与同步 TERM、恢复首步 1 ns。首轮缺少系统取消及运动中撤窗，后续已在同一轮补齐。独立 ADB 补测因真机拒绝 `INJECT_EVENTS` 未取得触摸。 | `Build/Android/Tests/Window/Monolithic/Observe-False/physical-ready/`、`Observe-True/physical/`。 |
| Modular 常规包 / 观察包 | 常规包有实体多指，实体轮发生 Activity 重建，另以 ADB 独立补验同一 Activity 两代。早期观察轮有运动中撤窗（X=0.5754620475648，恢复首步 1 ns）及两代 PixelCopy，但结束前未等到操作者确认。确认后的重试核对实体多指、手动后台返回、恢复后的新触摸及两代 SurfaceFlinger。重试第 2 代只有实屏，PixelCopy 同代资源更新导致超时。通知栏只记录失焦取消，局部截屏没有观察到原生取消回调。 | `Build/Android/Tests/Window/Modular/Observe-False/{physical,automatic}/`、`Observe-True/{physical,physical-retry}/`。 |
| 既有图形场景与清屏夹具 | 修复测试 Activity 同代 PixelCopy 有界重试后，两模式的五个既有场景和默认场景共 12/12。独立 FirstFrame 生命周期 2/2，APK 无项目成员。两模式普通 APK 的 DEX 均无观察 Activity。 | `Build/Android/Tests/Window/<模式>/RendererRegression-4/`、`RendererRegression-2/first-frame.log`、`task-6-pixelcopy-final-apk-boundary.log`。 |

自动 HOME、普通失焦和 Activity 重建均单独记录。严格触摸取消要求路由到仍具主指资格触点的 `ACTION_CANCEL`，以及之后交付到模拟步的新按下。带 `FLAG_CANCELED` 的 `UP` 或 `POINTER_UP` 按单触点取消校验。独立日志不拼接。详细命令、首轮失败和遗留范围见 `Build/Android/Tests/Window/Stage5-20261224/task-6-report.md`。

终审修正观察日志的原生标志记录和取消覆盖判定。Python 回归由 19 项增至 24 项，修正前 2 项断言失败、2 项拒绝了合法轨迹，修正后 24/24。三份封存日志重新导出的部分覆盖 TSV 与原文件逐字节一致，严格校验均因缺少实际路由的系统取消退出 1。两种模式的普通包和观察包共 4 个 APK 重新构建通过，两套观察包 NDK 编译数据库的 `Android.cpp` 静态检查无任务源文件诊断。新增日志字段的验证覆盖编译、链接和合成轨迹，真机证据来自先前取证包。

以下取证包分别通过指定场景的真机 ADB 窗口恢复，保留各自两代画面。观察包取图修复的自动轮证据与早先实体轮单列。
| 模式 | 普通 APK 的 SHA-256 | 首轮取图修复后观察 APK 的 SHA-256 |
| --- | --- | --- |
| Monolithic | `5D252526F1AD0490E1DCEB601AF9539157049E212F05E6EA59DC443593E38355` | `6BC0762327C8E34C14E2B0B4175AAA329E7D72F6CF012146E3F3A9043E61E1A7` |
| Modular | `EDB9FADBE0A3FE5B9F22A31B86A239416B13EF81579390A48BBED5FB3414E7AA` | `786F0ED439C5CDBF534A42A51EFE0790F3870E4319C9D02DE0FAEF22D34CFB90` |

结束后返回原 Launcher，息屏设置核对为原值 300000 ms，保留设备数据。详细证据目录为 Monolithic 普通 `Observe-False/automatic-final/`、Modular 普通 `Observe-False/automatic/` 与各模式最终观察 `Observe-True/automatic-capture-final/`。

- [x] 整分支评审与遗留项复核。

以与 `main@604190e` 同树的 `c6c48fd` 为基线，评审至 `7ed6283`。主指取消覆盖和带取消标志的单指抬起两项修复已在 `04cb778` 复审通过。未发现新的阻塞问题。任务 6 第 7、8 步已由双模式严格补测完成。

Windows 在 `04cb778` 上运行 `cmake --build --preset windows-full` 成功，`ctest --preset windows-full --no-tests=error --output-on-failure` 首次通过 678/680。两项失败已分别复验。

- `LogInitializationFailures` 的 `minimum-stack` 子进程超时。同一提交单独运行 `--repeat until-fail:3` 连续通过三次，未复现超时。
- `TestInfrastructure.BenchmarkIsolation` 的独立引擎目录缺少 OriginGame。修复 `92e97c9`（tree `7cd9886d1574491682be28f6617862c6c2f148bc`）仅按清单是否存在启用五项依赖 OriginGame 的测试。完整仓库仍枚举 680 项，BenchmarkIsolation、MobileInput、MobileSession、MobileSurface 合计 24/24 通过，修复已复审。修复后只复跑相关测试。日志见验收归档目录的 `final-ctest.log`、`log-retest.log` 和 `isolation-verification.log`。

保留的测试边界包括旧帧直接进入 OnFrame 的计数断言、跨步取消后再加空步检查，以及永久持有 GPU 借用触发 Fatal 的极端分支。首次 Modular 增量构建缺 Window，后续单次增量及双模式包检查均通过。已有 XInput 链接警告、生成头与共享夹具静态诊断未在本阶段处理。

### 双模式严格补测通过

2026-12-24 在上述 Xiaomi 真机上复测提交 `6b1311c`（tree `648cbfca8d8e3b3f9d6abc9e8ab4c1f8718d1c50`）。重新构建两个 ARM64 观察包并逐包核对安装哈希、场景、映射与缺失成员反例。以下目录相对 `Build/Android/Tests/Window/`，宿主日志与任务报告归档在 `Stage5-20261224/`。

| 模式与独立轮次 | 进程与 Activity token | 主指取消、下一次有效按下 | TERM 前末步 → 恢复首步的世界 X | 严格校验与 Ubuntu 回放 |
| --- | --- | --- | --- | --- |
| `Monolithic/Observe-True/retest-03` | 31371 / 175043874 | 第 2758 步已按下，第 2759 步仅一次 SystemCanceled，第 3274 步新按下 | 第 7534 步 0.5798207722608 → 第 7535 步 0.5798207721312 | 8517 步，1/1 通过 |
| `Modular/Observe-True/retest-01` | 21417 / 55738684 | 步前取消，未提交按下，第 4500 步新按下 | 第 9838 步 0.473271556608 → 第 9839 步 0.4732715567376 | 10646 步，1/1 通过 |

两轮均先由操作者拖动、追加手指、抬主指、再加一指和全抬起，确认只切换一次。小米三指快速下滑截屏产生 `receives=1` 的原生 `ACTION_CANCEL`，主指和两个附加触点均记录 `phase=3 action=3 flags=32`。恢复后的新按下分别在第 7874 和 10004 步交付，操作者确认门反向。

切后台由 Windows 监听指定的实体按下交付后执行 ADB HOME，等待 3 秒再启动原 Activity。未通过 ADB 注入触摸。`-FileGate` 生成的 `run.json` 默认把窗口切换记为手动，实际来源以每轮的 `transition-trigger.log` 和 `transition-source.txt` 为准。两轮均在运动中同步解绑，恢复首步为 1 ns。两代 PixelCopy、SurfaceFlinger、PID、Activity、World、Context 和映射均已核对。

对每轮的 `device.log` 使用 `CheckDoorTrace.py` 默认严格模式生成 `door.tsv`，再以该文件的共享绝对路径运行 Ubuntu `DoorParity.TouchMatchesKeyboard`。两份 `replay.log` 均打印实际路径和步数，E 键逐步对照误差均在 1e-6 内，无失败步。另按实录步长、按下次数和门速度独立复算，两轮最大 X 绝对误差均为 1.11e-16。

- Monolithic 观察包 SHA-256 为 `02F2F709D9A6F062AD9A0C67B5CFD35065B25AAEC05621C652B4CE2ACC73C32D`。
- Modular 观察包 SHA-256 为 `8745376D33D57D1B25054E4973BDCAD55922AD2D5F2D4A456F5CF3749008AFE9`。
- Monolithic 的 `retest-01` 在启动前识别出常规包，`retest-02` 缺第 8553 步，严格检查拒绝该轮。保留失败现场，未补写或拼接日志。
- 结束后恢复原 Monolithic 常规包并验证 SHA-256 与上表一致，回到原 Launcher，息屏设置为 300000 ms。
