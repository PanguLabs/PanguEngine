# iOS 窗口、触摸输入与 Metal 恢复第六阶段 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 iOS OriginGame 从 App 读取场景与输入 Recipe，通过 UIKit 触摸驱动原有模拟，在前后台切换与 Metal layer 重建后保留会话，并通过 iOS ARM64 原生编译与最终链接。

**Architecture:** UIKit 持有窗口、视图、CAMetalLayer 和 CADisplayLink，Window 把视图度量和触点转换成平台无关的值。ProjectHost 在主线程把回调交给 Application，复用 MobileInputSession 和 GraphicsApplication 的代次接口。显示回调每个可运行帧先推进一次模拟，再绘制一次。

**Tech Stack:** C++23、Objective-C++23 / ARC、UIKit、QuartzCore、Metal / The Forge、MacPorts Clang 23、iPhoneOS 18.2 SDK、CMake 4.0+、Ninja、GoogleTest / CTest。

**Spec:** [窗口、输入与场景编辑器设计](../specs/2026-12-16-window-input-scene-editor-design.md#ios-前置专项)，同时阅读其中的表面代次、触摸分组、会话初始化和 OriginGame 行为对照。参考 [Window](../../../wiki/runtime/window.md)、[Input](../../../wiki/runtime/input.md)、[Apple 工具链](../../../wiki/foundation/apple-toolchain.md)、[Tests 维护规范](../../../Tests/README.md#平台验证与验收记录)。

## Global Constraints

- 按 2026-12-24 用户确认的范围，iOS 只要求默认 `ios-arm64` Release Monolithic 的原生编译及 OriginGame 最终链接。设备签名、Provisioning、安装、模拟器、真机运行、Metal 字节码和实际呈现均不阻塞本阶段。Modular 保持代码兼容，本轮不要求第二套构建。
- 只在 Mac 的 `/Users/moozen/WindowsGit/PanguEngine` 上使用共享源码，产物写入 `$HOME/PanguEngineBuild/iOS`。不复制源码，不修改系统 Developer Directory，不下载 Xcode，不向 App 填充占位着色器。
- 保留 `--scene Scenes/origin.scene.json` 的显式选择方式、空选择和其他项目行为。门只响应 `OriginGame.Interact`，不改默认场景、Mapping、Door 或 Cook 格式，不模拟 E 键。无窗口目标及 Cook 不引入 UIKit、Window 实现或图形依赖。
- Window 不依赖 Input、Renderer 或玩法。Input 不依赖 Window。原生回调不直接操作 World。按接收顺序提交原始事件，由 InputSystem 分配序列号。逻辑坐标左上为原点，X 向右、Y 向下，仅 Renderer 使用物理像素。
- 复用 EngineHost、Game Module、World、InputSystem、InputContext、激活映射和优先级。同一宿主恢复不重走启动流程。进程重启恢复、移动编辑器、Overlay、软键盘、外设和 App 发行流程均不在范围内。
- 遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md) 与 [CMake 命名](../../../wiki/foundation/cmake-naming.md)。使用 Result / Status、无异常、保留 RTTI。新改 CMakeLists.txt 使用最低版本 4.0，校验目标语言 Clang。测试夹具、验收脚本不进入产品。
- 本计划只记录新代码的验证结果。Windows 合成测试属于开发回归，Mac 宿主检查只证明产物结构。不得把两者记作 iOS 运行验证。

## Review Focus

1. 同批多指开始，主指先离开，另外一指此时加入。只有全抬起后的新组才能再次触发（任务 2、3）。
2. 系统只取消被打断的触点。步前取消撤回未交付按下，跨步取消只结束一次，其他触点仍能收到结束事件（任务 2、3）。
3. 一次显示间隔内先失焦再后台又恢复。首次取消原因、旧事件清理和首步时长都要正确（任务 3）。
4. 零尺寸后以同一个 layer 地址恢复，旧显示回调、尺寸和触点不能影响新代次，退出或失败时不得多画一帧（任务 3、4）。
5. 设备 App 中有场景却缺映射或索引，或未激活成员损坏。启动必须失败并给出诊断，不能静默禁用操作（任务 1、4）。

---

## 基线、文件分工与验证入口

基线 `53475a5` 已在 Mac 上链接旧版 OriginGame。旧版 `IOSGame::Frame` 直接绘制，`GameInputSettings()` 仅对 Android 生成，根构建图也未为 iOS 创建 Window。基线 App 的 `CompiledAssets` 已有 `Scenes/origin.scene.recipe`、`Input/index.json` 和 `Input/00000000000000000000000000003000.input.recipe`。沿用现有资源部署。

| 单元 | 职责 | 验证 |
| --- | --- | --- |
| PanguProject、ProjectHost/GameInputAssets | 生成项目配置，沿用受限文件读取器，加载 MappingBundle | MobileInput、iOS 链接 |
| Window/IOSWindow | 触点身份、逻辑位置、像素尺寸 | IOSWindow |
| Application/Private/IOSFrameLoop | 生命周期、代次、触摸提交、时钟和推进顺序 | MobileSession、MobileSurface |
| ProjectHost/IOSApplication.mm | UIKit 桥接、原生对象存活期、失败收尾 | OriginGameForGame、宿主产物检查 |

### Windows 定向回归

从仓库根运行 `cmake --preset windows-tests`，在同一 PowerShell 会话定义以下函数。各任务确认红灯来自指定缺失接口或断言，配置错误、空集合均不算有效结果。

```powershell
function Invoke-StageSixTest([string]$Target, [string]$Pattern) {
    cmake --build --preset windows-full --target $Target
    if ($LASTEXITCODE) { throw "Build failed $Target" }
    ctest --preset windows -N -R $Pattern
    if ($LASTEXITCODE) { throw 'Discovery failed' }
    ctest --preset windows --no-tests=error --output-on-failure -R $Pattern
    if ($LASTEXITCODE) { throw "Test failed $Pattern" }
}
```

### Mac 原生构建

用 `ssh -o BatchMode=yes moozen-macos` 登录，进入 Bash 后运行。第一次使用新项目构建目录，后续任务复用。命令均应退出 0。保留配置和构建输出到对应 BuildRoot，缺少 `xcrun --sdk iphoneos metal` 时允许现有原生构建继续。

```bash
set -euo pipefail
cd /Users/moozen/WindowsGit/PanguEngine
export LLVM_ROOT=/opt/local/libexec/llvm-23
export PANGU_IOS_SDK_PATH="$HOME/Library/Developer/SDKs/iPhoneOS18.2.sdk"
root="$HOME/PanguEngineBuild/iOS"
engine="$root/Game/Monolithic/Release"
project="$root/Tests/Stage6/OriginGameMonolithic"
app="$project/Bin/OriginGame.app"
mkdir -p "$root/Tests/Stage6"
build_ios_game() {
    cmake --preset ios-arm64 -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF \
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    cmake --build --preset ios-arm64 --target PanguGame -j 6
    cmake -S cmake/ProjectConsumer -B "$project" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/Platform/iOS/Toolchain.cmake" \
        -DPANGU_ENGINE_SOURCE_DIR="$PWD" -DPANGU_ENGINE_BUILD_ROOT="$engine" \
        -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF -DPANGU_TARGET_KIND=Game \
        -DPANGU_LINK_MODE=Monolithic \
        -DPANGU_PROJECT_MANIFEST="$PWD/Projects/OriginGame/Project.toml"
    cmake --build "$project" --target OriginGameForGame -j 6
    test -s "$app/OriginGame"
}
( set -e; build_ios_game ) > "$root/Tests/Stage6/task-1.log" 2>&1
tail -n 10 "$root/Tests/Stage6/task-1.log"
```

后续将构建和查看日志两行的任务号同步替换。每次提交前对该任务变更的自有源码执行 `clang-format --dry-run --Werror <文件列表>`，按实际编译数据库对变更翻译单元运行 `clang-tidy -p <构建目录> <翻译单元>`，头文件通过包含它的目标检查。Mac 上 Window 用 `$engine`，ProjectHost 用 `$project`，Windows 测试用 `Build/Windows/Tests/Engine`。记录工具缺失或诊断限制，执行 `git diff --cached --check` 后再提交。

### Task 1: 让 iOS 宿主加载包内输入映射

**Files:**
- Modify: `cmake/PanguProject/CMakeLists.txt`、`cmake/PanguProject/MobileGameConfig.h.in`
- Modify: `Source/Runtime/ProjectHost/CMakeLists.txt`、`Source/Runtime/ProjectHost/IOSApplication.mm`
- Modify: `Source/Runtime/ProjectHost/GameInputAssets.h`、`Source/Runtime/ProjectHost/GameInputAssets.cpp`
- Test: `Tests/Window/MobileInputTests.cpp`

**Interfaces:**
- Consumes: `pg::project::ReadDesktopSettings(std::string_view, ProjectSelection&, std::string&) -> Status`、`ReadGameInput(const ProjectSelection&, std::string&) -> Result<input::MappingBundle>`。
- Produces: `pg::app::detail::GameInputSettings() -> std::string_view` 在 iOS 可用。新增 `pg::project::ReadBundleInput(std::string_view settings, std::string_view assetRoot, std::string& diagnostic) -> Result<input::MappingBundle>`。IOSGame 拥有 `app::detail::MobileInputSession Inputs`。

- [x] **1. 写失败测试。** 在 MobileInputTests 复用双映射用例的配置与 `PG_MOBILE_PARITY_ASSETS`。在测试独占目录创建 `CompiledAssets`，只复制夹具 Input 子目录。每个反例从完整副本开始，不改共享 Cook 输出。以下为各用例核心断言，`bundle` 为调用 ReadBundleInput 的结果。

```cpp
// MobileInput.BundleLoadsAll
ASSERT_TRUE(bundle) << diagnostic;
ASSERT_EQ(bundle->Mappings.size(), 2U);
ASSERT_EQ(bundle->InitialMappings.size(), 1U);
EXPECT_EQ(bundle->InitialMappings.front().Priority, 0);
// MobileInput.BundleRejectsMissingIndex、BundleRejectsMissingRecipe、BundleRejectsCorruptInactive
EXPECT_FALSE(bundle);
EXPECT_FALSE(diagnostic.empty());
// MobileInput.BundleWithoutMappings，settings 为 "{}"，目录不存在
ASSERT_TRUE(bundle);
EXPECT_TRUE(bundle->Mappings.empty());
```

- [x] **2. 确认红灯。** `Invoke-StageSixTest PanguDesktopHostTests 'MobileInput[.]Bundle'` 应报告 ReadBundleInput 未定义。
- [x] **3. 实现读取。** 在 GameInputAssets 中解析设置，把绝对 UTF-8 资源根赋给 `ProjectSelection::AssetRoot`，调用现有 ReadGameInput。沿用 ReadMember 的路径和完整读取校验、LoadRecipes 的索引与内容校验。缺失反例分别移除 index 和已激活 Recipe，损坏反例翻转未激活 Recipe 的一个字节。无声明时保持零读取。
- [x] **4. 扩展配置。** 在现有 `ANDROID OR IOS` 块内为两端生成 mobileSettingsBytes，模板以 `PG_PLATFORM_ANDROID || PG_PLATFORM_IOS` 暴露 GameInputSettings。仅在 iOS Game Host 调用 `_pangu_attach_desktop_settings`，加入 GameInputAssets.cpp 和 ThirdParty::NlohmannJson，保留现有 ARC、框架和模块候选路径。不要调用桌面平台适配器。
- [x] **5. 接入启动和关闭。** 在 IOSGame::Start 以现有 `NSBundle.mainBundle.resourcePath/CompiledAssets` 与 GameInputSettings 调用 ReadBundleInput，失败记录 diagnostic 并返回原错误。StartProjectHost 成功后、启动 World 前执行 `Inputs.Start(Host, *mappings)`。此时会话默认暂停。Stop 先 BeginStop，再 FinishWorld、关闭 Graphics 和释放借用，在卸载模块前 FinishStop。Graphics 构造后、Open 前以 `Graphics->GetSurface().BindRequests(&Inputs.Game().Queue())` 绑定请求队列，BeginStop 前用 `BindRequests(nullptr)` 解借用，未构造 Graphics 时跳过。部分初始化失败也走同一清理路径，保留首个错误。
- [x] **6. 验绿。** `Invoke-StageSixTest PanguDesktopHostTests 'MobileInput[.]'` 全过，含 OriginRegistersGameplay。执行 Mac 原生构建，确认 IOSApplication.mm、DesktopLaunch.cpp、GameInputAssets.cpp 在项目编译数据库中，OriginGame 链接成功。
- [x] **7. 提交。** 暂存本任务 Files 中的文件，执行 `git commit -m "feat: 为 iOS 游戏加载包内输入映射"`。

### Task 2: 适配 iOS 视图度量和触点身份

**Files:**
- Create: `Source/Runtime/Window/Public/IOSWindow.h`、`Source/Runtime/Window/Private/IOS/Window.cpp`
- Modify: `CMakeLists.txt`、`Source/Runtime/Window/CMakeLists.txt`、`Source/Runtime/ProjectHost/CMakeLists.txt`、`Source/Runtime/ProjectHost/IOSApplication.mm`
- Test: `Tests/Window/IOSWindowTests.cpp`、`Tests/Window/CMakeLists.txt`

**Interfaces:**
- Consumes: UIKit 转交的视图宽高（点）、contentScaleFactor、接触期间稳定的非拥有标识及位置。公共头不包含 UIKit。
- Produces: `pg::window::ios::Metrics Measure(double width, double height, double scale) noexcept`，Metrics 含 double 型 Width、Height、Scale 和 uint32_t 型 PixelWidth、PixelHeight。任一像素维为零即不可绘制。
- Produces: 同命名空间的 `enum class Phase : std::uint8_t { kStart, kMove, kEnd, kCancel }`、`Contact`（uint64_t Id、Phase Kind、float X 和 Y）。`TouchStream::Accept(const void* token, Phase phase, float x, float y) -> std::optional<Contact>` 和 `void TouchStream::Reset() noexcept`。导出函数及类用 PG_WINDOW_API。

- [x] **1. 写失败测试。** 在 Windows 的 PanguWindowTests 加入 IOSWindowTests.cpp。用两个局部对象地址作为 token，首指开始、移动、次指开始、首指取消、次指结束，再用原地址开始。Reset 后再送旧移动和结束。核心断言如下，取值前先断言 optional 有值。

```cpp
// IOSWindow.PointsAndPixels
const auto metrics = Measure(390.5, 844.0, 3.0);
EXPECT_EQ(metrics.PixelWidth, 1172U);
EXPECT_EQ(metrics.PixelHeight, 2532U);
EXPECT_EQ(Measure(0.0, 844.0, 3.0).PixelWidth, 0U);
EXPECT_FLOAT_EQ(first->X, 12.5F);
EXPECT_FLOAT_EQ(first->Y, 20.F);
// IOSWindow.CancelOnlyOneContact
EXPECT_EQ(moved->Id, first->Id);
EXPECT_NE(second->Id, first->Id);
EXPECT_EQ(canceled->Kind, Phase::kCancel);
EXPECT_EQ(canceled->Id, first->Id);
EXPECT_EQ(ended->Id, second->Id);
// IOSWindow.ResetRejectsLatePackets
EXPECT_FALSE(stream.Accept(&finger, Phase::kMove, 1.F, 2.F));
EXPECT_FALSE(stream.Accept(&finger, Phase::kEnd, 1.F, 2.F));
EXPECT_NE(restarted->Id, first->Id);
```

- [x] **2. 确认红灯。** `Invoke-StageSixTest PanguWindowTests 'IOSWindow[.]'` 应缺少 IOSWindow.h。
- [x] **3. 实现 Window。** 在 Window.cpp 检查非有限、非正和像素溢出，返回不可绘制度量；有效尺寸只乘一次 scale 并四舍五入。TouchStream 只以 token 查找活动触点，开始分配递增非零 ID，结束或取消仅删对应项，Reset 清空活动项但保留计数器。忽略空 token、重复开始和没有开始的后续事件。触点不判定主次，坐标不乘 scale。
- [x] **4. 接线。** 根 CMake 在 iOS Game 创建已有 Window 目标，令 iOS PanguGame 依赖 PanguWindow，沿用 engineModules 发布。Window.cpp 只进入 iOS 和已有 Windows Engine 测试条件。iOS 项目宿主私有链接 Pangu::Window，在 IOSGame 的 resident queries 加入 `window::QueryWindowModule`，用 Measure 替换 Frame 内手写尺寸换算。保持 AppKit 分支隔离。
- [x] **5. 验绿。** `Invoke-StageSixTest PanguWindowTests 'IOSWindow[.]|AndroidTouch[.]'` 全过。执行 Mac 原生构建，检查 `test -s "$engine/Lib/libPanguWindow.a"`，OriginGame 最终链接含 Window 查询。
- [x] **6. 提交。** 暂存本任务文件，执行 `git commit -m "feat: 接入 iOS 窗口度量与触点跟踪"`。

### Task 3: 在显示回调之前协调输入、模拟和表面代次

**Files:**
- Create: `Source/Runtime/Application/Private/IOSFrameLoop.h`（由 iOS 宿主和宿主测试编译的内部 C++ 适配器）
- Test: `Tests/Window/MobileSessionTests.cpp`、`Tests/Window/CMakeLists.txt`
- Reuse: `Source/Runtime/Application/Private/MobileInputSession.h`、`Source/Runtime/Application/Private/GraphicsApplication.h`、`Tests/Renderer/GraphicsApplicationTests.cpp`

**Interfaces:**
- Consumes: 任务 2 的 Contact。沿用 `MobileInputSession::SetState(bool resumed, bool drawable, bool focused) -> Status`、`Submit(input::Event) -> Status`、`TakeClockReset() -> bool`、`Advance(GameEntry&, double) -> Result<bool>`。
- Produces: `pg::app::detail::IOSFrameLoop` 借用 MobileInputSession，构造函数 `explicit IOSFrameLoop(MobileInputSession& inputs)`。用 `Clock = std::chrono::steady_clock`。公开 `Status SetState(bool resumed, bool drawable, bool focused, const auto& retire)`、`std::uint64_t Generation() const noexcept`、`bool ReceivesInput() const noexcept`、`Status Submit(std::uint64_t generation, const window::ios::Contact& contact, Clock::time_point received)`。
- Produces: `Result<LoopControl> Tick(std::uint64_t generation, Clock::time_point now, const auto& advance, const auto& draw)`。同步借用回调 `retire(std::uint64_t) -> Status`、`advance(double) -> Result<bool>`、`draw(std::uint64_t) -> Result<LoopControl>`，不缓存回调或原生句柄。0 表示无有效代次。

- [x] **1. 写触摸测试。** Windows 复用 MobileSession 夹具，先 SetState(true, true, true, retire)。将任务 2 的 TouchStream 输出逐项 Submit。新测试放在 WIN32 测试条件内，与 Window.cpp 编译条件一致。对 PanguDesktopHostTests 显式链接 Pangu::Window（已有链接则沿用）。用 Step 取快照。

```cpp
// MobileSession.IOSPrimaryGroup，首步 A、B 开始，A 结束，C 开始
EXPECT_EQ(group.Presses, 1U);
EXPECT_EQ(group.Raw.size(), 4U);
EXPECT_FALSE(group.Held);
// B、C 结束后同一步完成两次独立的新按下与释放
EXPECT_EQ(next.Presses, 2U);
EXPECT_EQ(next.Raw.size(), 6U);
// MobileSession.IOSSystemCancel，同一步 A 开始、取消
EXPECT_EQ(unseen.Presses, 0U);
EXPECT_EQ(unseen.Raw.size(), 2U);
EXPECT_TRUE(unseen.Cancels.empty());
// 新一组按下已交付，再取消
EXPECT_EQ(delivered.Cancels, (std::vector{input::CancelReason::kSystemCanceled}));
EXPECT_TRUE(following.Cancels.empty());
```

- [x] **2. 写时序测试。** 以回调记录调用顺序、代次和 delta。先交付按下，再失焦、暂停、重复暂停，10 秒后以同一视图恢复。保存原 `Input().Game().Context()`，恢复后断言相同。通过 Tick 的 advance 回调执行 Step 并捕获 delta，旧代次的 Tick 不得消耗复位标志。模拟旧代次 Tick 和 Submit，再执行新代次 Tick。另测直接暂停、仅失焦、零尺寸、退出及错误。每个用例独立初始化。

```cpp
// MobileSession.IOSResumeSameLayer
EXPECT_GT(current, previous);
EXPECT_EQ(retired, (std::vector{previous}));
EXPECT_EQ(resumed.Cancels, (std::vector{input::CancelReason::kFocusLost}));
EXPECT_TRUE(resumed.Raw.empty());
EXPECT_EQ(calls, (std::vector<std::string>{"advance", "draw"}));
EXPECT_DOUBLE_EQ(delta, std::chrono::duration<double>(Clock::duration{1}).count());
// MobileSession.IOSZeroSize，直接失去可绘制尺寸，暂停和旧代次 Tick 均无调用
EXPECT_TRUE(callsWhileInvalid.empty());
EXPECT_EQ(afterZero.Cancels, (std::vector{input::CancelReason::kSessionSuspended}));
// MobileSession.IOSFocusOnly，仍可模拟与绘制
EXPECT_FALSE(loop.ReceivesInput());
EXPECT_EQ(draws, 1U);
EXPECT_TRUE(retired.empty());
// MobileSession.IOSStopBeforeDraw、IOSAdvanceError，分别返回 false 和 unexpected
EXPECT_EQ(stopped, LoopControl::kStop);
EXPECT_FALSE(failed);
EXPECT_EQ(draws, 0U);
```

- [x] **3. 确认红灯。** `Invoke-StageSixTest PanguDesktopHostTests 'MobileSession[.]IOS'` 应缺少 IOSFrameLoop。
- [x] **4. 实现状态转换。** 按回调顺序逐次调用 Inputs.SetState。仅 resumed 且 drawable 时持有有效代次，首次进入或重入分配更大的值。离开时立即使旧代次失效，对旧值同步调用 retire 一次，失败返回错误并由宿主立即关闭会话。单独失焦只禁用输入。Submit 先检查非零当前代次和焦点，再按同名阶段构造 input::TouchEvent，使用 Contact.Id、原始逻辑位置、接收时刻和单视图的 DeviceId、WindowId 各 1。禁止补造释放或主指晋升。
- [x] **5. 实现 Tick。** 过期或暂停返回 kContinue 且不消耗复位标志。首帧或 TakeClockReset 为真时令 previous 等于 now，沿用 GraphicsApplication::RunFrames 的最小一个时钟 tick。调用 advance 一次，错误原样返回，false 返回 kStop，成功且代次仍有效才调用 draw 一次。draw 返回 renderer::IsSurfaceRetirementPending 可识别的错误时清除上次时间点并返回 kContinue，下一帧重置计时。其余错误和 kStop 原样返回。原生代次与 Renderer 内部每次挂接尝试的表面代次保持独立。
- [x] **6. 通过真实入口验证。** 在 `MobileSession.IOSAdvancesWorldOnce` 用现有 AdvancesWorldWithTouchAndGameRequests 的 RunWithEntry 夹具。首次 Tick 前通过 Submit 注入一次开始，advance 调用 Input().Advance，第二次 Tick 触发夹具退出。断言 `EXPECT_EQ(game_fixture::Observed().Count, 1U)`、`EXPECT_EQ(game_fixture::Observed().ProgressCalls, 2U)`、`EXPECT_EQ(draws, 1U)`。增加 `MobileSession.IOSDrawFailure`，让 draw 依次返回可重试的表面回收等待、kStop（下一帧），独立一例返回不可恢复错误。断言 `EXPECT_EQ(retry, LoopControl::kContinue)`、`EXPECT_EQ(stop, LoopControl::kStop)`、`EXPECT_FALSE(failure)`，检查等待后的首步为一个 tick。另以 retire 回调返回失败，断言 `EXPECT_FALSE(status)`、`EXPECT_EQ(loop.Generation(), 0U)`。
- [x] **7. 验绿。** 依次执行 `Invoke-StageSixTest PanguDesktopHostTests 'MobileSession[.]'`、`Invoke-StageSixTest PanguRendererTests 'MobileSurface[.]'`、`Invoke-StageSixTest PanguInputTests 'Touch|Lifecycle'`。保留已有过期绘制、设备丢失、退出请求和多来源取消测试。
- [x] **8. 提交。** 暂存本任务变更，执行 `git commit -m "feat: 协调 iOS 输入交付与显示帧推进"`。

### Task 4: 连接 UIKit 回调并验证设备目标产物

**Files:**
- Modify: `Source/Runtime/ProjectHost/IOSApplication.mm`
- Create: `Tests/Window/CheckIOSBundle.cmake`
- Modify: `Tests/Window/README.md`、`wiki/runtime/window.md`、`wiki/runtime/input.md`、`wiki/foundation/apple-toolchain.md`、本计划
- Test: `Tests/Window/CheckIOSBundle.cmake`、任务 1 至 3 的宿主回归

**Interfaces:**
- Consumes: 任务 1 的 Inputs、任务 2 的 Measure 和 TouchStream、任务 3 的 IOSFrameLoop。使用 `GraphicsApplication::RetireDrawable(std::uint64_t generation) noexcept -> Status` 和 `Frame(GameEntry&, const Drawable&, std::uint64_t generation) noexcept -> Result<LoopControl>`。
- Produces: IOSGame 内部 `Status UpdateView(UIView* view, bool resumed, bool focused)`、`Status Receive(std::uint64_t generation, const void* token, window::ios::Phase phase, float x, float y)`、`Result<app::LoopControl> Frame(UIView* view, std::uint64_t generation)`。检查脚本入口 `cmake -DappRoot="$app" -P Tests/Window/CheckIOSBundle.cmake`。

- [x] **1. 写产物检查。** 用 CMake 4.0 脚本检查实际文件和 Mach-O，命令失败或条件不符均 FATAL_ERROR。按下表逐项断言，成功输出 `iOS OriginGame native link verified`。仅限 Mac 宿主显式运行，不向设备目标注册 GTest。

| 检查 | 断言 |
| --- | --- |
| `file`、`otool -l` | `OriginGame.app/OriginGame` 是 arm64 Mach-O executable，LC_BUILD_VERSION 的 platform 为 2，minos 18.0，sdk 18.2 |
| `nm -u`、`otool -L` | 有 _UIApplicationMain、UIKit、QuartzCore、Metal，无 AppKit 和桌面 Overlay 依赖 |
| `otool -ov` | PanguMetalView 实例方法包含 touchesBegan:withEvent:、touchesMoved:withEvent:、touchesEnded:withEvent:、touchesCancelled:withEvent:，代理实现 applicationDidEnterBackground:。核对方法定义，不只搜索 selector 引用 |
| App 的 `CompiledAssets` | 基线所列三项文件均存在且非空。索引的 entries 和 initialMappings 均包含 `00000000000000000000000000003000`，初始优先级为 0，资源根不能指向源码树 |

- [x] **2. 确认红灯。** 在任务 2 的 App 上执行脚本，应因 PanguMetalView 缺少触摸方法失败。保存原生工具输出以排除解析错误。不得用修改共享 SDK 或破坏已有 App 的方式制造失败。
- [x] **3. 接入视图。** 在 PanguMetalView 开启 multipleTouchEnabled。四个触摸方法遍历当次变化集合，只转交直接触摸，使用 `locationInView:self` 和接触期间的 UITouch 身份。按回调接收顺序立即交付，不按指针值排序，不重复提交 allTouches、预测样本或合成鼠标事件。同一无序集合中的同时开始按本次接收次序分配 ID，测试只要求一次主按下。使用弱代理，旧视图和无效代次的事件在修改 TouchStream 前丢弃。Receive 先查 ReceivesInput，再调用 Accept、Submit。回调不跨帧持有 UITouch。
- [x] **4. 接入状态。** IOSGame 按 Inputs、IOSFrameLoop、TouchStream 顺序持有成员。启动完成前不接收触摸。以 applicationDidBecomeActive: 恢复，applicationWillResignActive: 立即暂停，applicationDidEnterBackground: 幂等暂停，回前台等到 active。前台 key window 单独失焦只改变 focused。通过视图移入移出窗口、布局和 key window 通知在主线程执行 UpdateView，停止时移除通知。每次失去输入资格清空 TouchStream，恢复后等待新开始。
- [x] **5. 管理 layer 和代次。** UpdateView 使用 Measure，视图离窗、layer 不可用、任一像素维为零均视为 drawable=false。有效尺寸变化更新 CAMetalLayer.drawableSize 和 Drawable.Size，尺寸恢复由布局回调触发。替换视图或 layer 时先使旧代次失效，保持旧对象强引用直到带代次的 RetireDrawable 完成或 Renderer 关闭，再允许挂接。只在有效代次建立 CADisplayLink，退役时 invalidate；回调先比较 sender 和创建时绑定的代次，再采样尺寸或绘制。相同地址复用也必须换代。
- [x] **6. 接入显示帧与收尾。** 以 Frame 替换旧的直接绘制路径，向 Tick 传 steady_clock 当前值、调用 `Inputs.Advance(*Entry, delta)` 的回调，以及用当前 MetalSurface 和像素尺寸调用三参数 GraphicsApplication::Frame 的回调。不得另调 AdvanceInput 或 RunGraphicsSession。可重试的表面回收等待按已有图形循环语义延后到下次显示回调，在 Tick 内令下次可运行帧从新时钟基准起算并返回 kContinue，不在 UIKit 线程循环推进。kStop 正常停止，其他错误交 GraphicsExitCode。stopGame 先切断回调，退役有效表面，再执行任务 1 的 Stop。启动中断、重复退出和 applicationWillTerminate: 均需安全。
- [x] **7. 验证最终链接。** 在 Mac 重新执行下列命令。检查日志确实重新编译 IOSApplication.mm 并链接 OriginGame。若 Ninja 已无工作，核对本轮构建记录及产物路径。不要把旧版 Verify-53475a5 或仅静态归档计入结果。

```bash
( set -e; build_ios_game ) > "$root/Tests/Stage6/task-4.log" 2>&1
tail -n 10 "$root/Tests/Stage6/task-4.log"
cmake -DappRoot="$app" -P Tests/Window/CheckIOSBundle.cmake \
    2>&1 | tee "$root/Tests/Stage6/check.log"
```

- [x] **8. 复核并归档。** 对最终源码重跑受变更影响的 Windows 定向回归。静态核对全路径只有一次 Advance、停止后无绘制、旧 layer 在退役前存活。同步 Tests/Window 入口与三个 Wiki 的实现及验证状态。将源码提交、工作区差异、构建命令、日志相对路径、回归计数、警告与缺项写入下表。仅将已实际完成的步骤勾选，按仓库规范收尾临时工作区。
- [x] **9. 提交。** 暂存本任务文件，执行 `git commit -m "feat: 接入 UIKit 触摸与 Metal 表面恢复并记录编译验收"`。

## 第六阶段验收记录

| 目标与执行宿主 | 计划证据 | 当前状态 |
| --- | --- | --- |
| Windows x64 宿主 | `MobileInput[.]`、`IOSWindow[.]\|AndroidTouch[.]`、`MobileSession[.]`、`MobileSurface[.]`、`Touch\|Lifecycle` | 按组通过 14/14、9/9、20/20、7/7、31/31 |
| Mac → iOS ARM64 原生编译 | `ios-arm64` Release Monolithic，`PanguGame`、`PanguWindow` 与项目 `IOSApplication.mm` | 通过，重编 Objective-C++ 入口 |
| Mac → iOS ARM64 最终链接 | ProjectConsumer `OriginGameForGame` | 通过，重新链接设备 ARM64 Mach-O，platform 2、minos 18.0、SDK 18.2 |
| Mac 宿主检查 | `CheckIOSBundle.cmake`、框架、实例方法和部署成员 | 旧版 App 因缺少触摸方法失败。新版通过 |
| Metal Shader 字节码、签名、安装和设备运行 | 需完整 Apple 工具链和设备，后续专项单列 | 未验收，本期不要求 |

后续真机复验保留原规格。显式打开 `Scenes/origin.scene.json`，验证首指切换、拖动与附加手指不重复切换、全抬起后再按反向、系统取消、运动中后台返回和两代 layer 呈现。核对相同会话、世界进度、恢复首步及新输入，再按实录步长与桌面 E 键逐步对照。上述运行行为均不能由本计划的编译结果推定。

### 执行证据

- 输入资产、Window 适配和帧驱动的代码提交依次为 `e146777`、`4f07f33`、`a92e6ff`。UIKit 接线提交为 `bf8af6a`，基线为 `a92e6ff`。Mac 构建使用对应的 `IOSApplication.mm` 工作区差异与产物检查脚本，提交后 Windows 工作区干净。
- Windows 用 `cmake --preset windows-tests` 配置，按前文命令构建 `PanguDesktopHostTests`、`PanguWindowTests`、`PanguRendererTests`、`PanguInputTests`，分别发现并执行表中的五组用例。日志位于仓库根下 `Build/Windows/Tests/Stage6/task-4-windows.log`。
- Mac 沿用前文构建命令与共享源码。日志相对于 `~/PanguEngineBuild/iOS` 为 `Tests/Stage6/task-4.log`、`Tests/Stage6/check.log`。旧版 App 的红灯保存在同目录的 `task-4-red.log` 和 `task-4-red-native.log`，失败点为 `-[PanguMetalView touchesBegan:withEvent:]`。
- `clang-format --dry-run --Werror` 通过。Mac `clang-tidy` 完整执行复现此前 Objective-C++ 匹配器崩溃（退出 139）。禁用 `cppcoreguidelines-avoid-const-or-ref-data-members` 后退出 0，保留生成配置的字节数组诊断。日志为 `Tests/Stage6/task-4-tidy-mac-ios.log` 与 `Tests/Stage6/task-4-tidy-mac-ios-retry.log`。
- `xcrun --sdk iphoneos --find metal` 退出 72。通过 `PANGU_IOS_SDK_PATH` 使用独立 SDK 完成 C++ 与 Objective-C++ 编译和最终链接，Metal 字节码仍待具备工具的环境验证。
- Mac 对 SMB 上的 The Forge 报告 CRLF 差异，忽略行末空白后 Git diff 退出 0，Windows 检查同一子模块为干净。

### 终审修复验收

- 基于 `f8dd4af` 完成终审修复。UIKit 触点减去 `bounds.origin` 后使用视图左上角逻辑坐标。新增过期 Tick 后直接检查时钟复位标记的回归，并覆盖主指取消、次指结束和下一组首指重新触发的序列。
- Windows 复用前文配置、构建和 CTest 入口，五组定向回归依次通过 14/14、9/9、21/21、7/7、31/31。次指断言改为对照开始事件的触点 ID 后，重编并复跑 MobileSession，21/21 通过。日志位于 `Build/Windows/Tests/Stage6/wave-windows.log` 和 `Build/Windows/Tests/Stage6/wave-mobile-session-final.log`。
- Mac 通过前文 `ios-arm64` Release Monolithic 构建重编 `IOSApplication.mm`，重新链接设备版 OriginGame，宿主产物检查通过。独立检查夹具接受 JSON 数值 `0`，将优先级改为字符串 `"0"` 后按预期失败。日志位于 Mac 的 `~/PanguEngineBuild/iOS/Tests/Stage6/`，文件为 `wave-ios.log`、`wave-bundle.log`、`wave-bundle-fixture.log` 和 `wave-bundle-string-zero.log`。
- 两个变更编译单元均通过 `clang-format --dry-run --Werror`。Windows `clang-tidy` 退出 0，保留既有夹具告警，见 `Build/Windows/Tests/Stage6/wave-tidy-windows.log`。iOS 完整 `clang-tidy` 仍退出 139，临时排除既有崩溃检查 `cppcoreguidelines-avoid-const-or-ref-data-members` 后通过。Mac 同目录保留 `wave-tidy-ios.log` 与 `wave-tidy-ios-retry.log`。
- 设备运行、签名安装、模拟器、Metal 字节码与实际呈现仍待后续专项。

### 2026-12-24 补充验证

验证源码为 `ceb1d4d`，工作区干净。沿用 Windows 全量 CTest 703/703 的结果，日志为 `Build/Windows/Tests/Stage6/final-full.log`。以下 Mac 日志相对于 `~/PanguEngineBuild/iOS/Tests/Stage6/`。

- 在共享源码根目录沿用上文环境，以 `cmake --preset ios-arm64 -B "$root/Game/Modular/Release" -DPANGU_LINK_MODE=Modular -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON` 配置，按目录构建 PanguGame。ProjectConsumer 沿用上文命令，将引擎目录切换为该目录、项目目录切换为 `$root/Tests/Stage6/OriginGameModular`、链接模式改为 Modular。OriginGameForGame 编译了 IOSApplication.mm，成功链接设备版 OriginGame。两种模式均通过 CheckIOSBundle，见 `supplement-modular.log`、`supplement-monolithic.log`。
- Modular 的 Info.plist 通过 plutil 检查。用 otool 核对主程序及 11 个 dylib 的设备平台、最低版本、SDK、加载路径和包内依赖，均通过。主程序使用 `@executable_path/Frameworks`，库使用 `@loader_path`。见 `supplement-closure.log`。
- 两种模式的场景、输入索引、映射和两份纹理逐字节一致。两份网格的差异仅位于 The Forge 的 Geometry 偏移 128 及 ShadowData 偏移 0、16、80，对应加载时重建的绘制参数、索引及属性指针。顶点和索引内容一致。见 `supplement-assets.log`、`supplement-mesh.log`。
- MacPorts LLVM 23.1.2 使用 Monolithic 编译数据库对 IOSApplication.mm 完整执行 clang-tidy，在匹配 PanguMetalView 的 EventDelegate 时再次退出 139。单次排除 `cppcoreguidelines-avoid-const-or-ref-data-members` 后退出 0，仍有生成配置诊断。用 clang-query 补查主文件的 const 和引用数据成员，仅匹配一个 lambda 捕获，排除 lambda 后为 0。该补查不计为完整 clang-tidy 通过。见 `supplement-tidy.log`、`supplement-tidy-retry.log`、`supplement-fields.log`、`supplement-explicit-fields.log`。
- Mac 当前仅有 Command Line Tools 和独立 iPhoneOS 18.2 SDK，未找到 metal、simctl 或可用签名身份，USB 枚举未见 iPhone 或 iPad。两份 App 均未生成 metallib。签名、安装、模拟器、真机触摸及恢复和实际呈现仍未验收。
