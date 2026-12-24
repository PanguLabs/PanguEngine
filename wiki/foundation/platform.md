# Pangu 平台支持基线

> 状态：Partially Frozen（目标平台与访问环境已确定；Runtime/HAL 与完整 CI 尚未冻结）
> 更新：2026-12-10

## C++ 编译目标与平台值

第一方 C++ 与 Objective-C++ 代码直接包含 `<PanguPlatform.h>`。Foundation 为每个编译目标定义五个互斥的 0/1 宏，另提供派生宏 `PG_PLATFORM_APPLE` 表示 macOS 或 iOS。条件编译使用 `#if PG_PLATFORM_ANDROID`、`#elif PG_PLATFORM_LINUX` 或 `#if !PG_PLATFORM_WINDOWS`。按存在性判断会使值为 0 的宏也进入分支，桌面 precommit 中的 `PlatformMacroUsage` 会报告这类用法。

| 目标 | 预处理宏 | C++ 平台值 |
| --- | --- | --- |
| Windows | `PG_PLATFORM_WINDOWS` | `pg::Platform::kWindows` |
| Linux 桌面 | `PG_PLATFORM_LINUX` | `pg::Platform::kLinux` |
| macOS | `PG_PLATFORM_MACOS` | `pg::Platform::kMacOS` |
| Android | `PG_PLATFORM_ANDROID` | `pg::Platform::kAndroid` |
| iOS | `PG_PLATFORM_IOS` | `pg::Platform::kIOS` |

`pg::kCurrentPlatform` 是当前翻译单元编译目标的常量。需要表达任意目标的接口传递 `pg::Platform`。例如，Windows 版构建工具处理 Android 项目时，自身的 `kCurrentPlatform` 为 `kWindows`，请求的目标值为 `kAndroid`。公共头可由宿主工具独立包含。[平台头](../../Source/Runtime/Foundation/Public/PanguPlatform.h)

## 目标平台与验证状态

| 目标平台 | 开发 / 访问环境 | 当前验证状态 |
| --- | --- | --- |
| Windows | 主开发环境（homelab） | 已有针对性的 C++23 构建与 Runtime 探针测试；非完整 Engine 验收 |
| Linux | Ubuntu 真机（`ssh moozen-ubuntu`） | 已从共享源码原生构建平台探针，并通过桌面 precommit。原生 GNOME Wayland 和嵌套 Sway 均已验证双模式 Game 与 Modular Editor。原生桌面通过最小化与恢复、实体键鼠和 IBus 中文输入验收，另已验证 Sway 1.10.1 下的 Fcitx5 候选窗和 GTK3 剪贴板往返。Vulkan 受控重建与主动重挂通过，原生异常恢复待验。手柄按住 RT 热重连出现误触发。早期 WSL 验收单独记录。见[平台接口验收](../../docs/superpowers/plans/2026-12-10-platform-macros-and-target-platform.md#验收记录)、[第三阶段验收汇总](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#验收汇总)与[遗留问题](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#遗留问题与补验条件)。 |
| macOS | `ssh -o BatchMode=yes moozen-macos` | C++23 原生编译链接与无桌面回归已有记录。Metal 字节码、登录桌面和实体输入待验。[第四阶段验收](../../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录) |
| Android | Windows 上 Android SDK/NDK 工具链 | 四种 ABI 的 C++23 动态库编译与链接通过。ARM64 已验证 NativeActivity APK 打包、安装和真机生命周期，Forge Vulkan 已在真机呈现。OriginGame 的触摸、多指、系统取消及窗口恢复按普通包与观察包记录。见 [Android 工具链验收](android-toolchain.md#arm64-renderer-验收)与[第五阶段验收记录](../../docs/superpowers/plans/2026-12-24-android-window-input.md#第五阶段验收记录)。 |
| iOS | macOS 主机交叉编译 iPhoneOS Device | iOS ARM64 动态库编译与链接通过；签名、打包及真机/模拟器验证未完成 |

**目标支持不等于完整引擎实现或设备运行验证。** 上表只列出验证层级，不作为平台工具链版本、路径和参数的权威来源。

**基础诊断与Log（2026-11-13）**：Windows、WSL Linux、macOS的已实现领域均完成根Preset的
Monolithic→Modular Full；Android/iOS ARM64两模式完成根构建、MobileHost真实消费的最终链接和
架构/动态依赖宿主检查。此范围不等于完整引擎产品，也不扩展至其他移动ABI或设备文件/线程/Fatal运行。
分版本被测SHA/tree、失败轮次、复用依据与限制见[正式验收](../../docs/superpowers/plans/2026-11-12-foundation-diagnostics-validation.md)。

**源码 Plugin / 独立 Project 集成（2026-11-04）**：Windows 正式 Engine CTest 22/22、WSL Linux 与 macOS 各 21/21；三桌面独立 Build Tool 各 3/3。Android ARM64 与 iOS ARM64 使用正式 Preset 构建 Engine，独立 Project 的 Game/Editor 完成最终链接及显式 SHARED 文件部署。此记录不扩展到完整 App、签名、设备运行或生产 Loader。命令、源码状态、性能与 Linux 时钟修复见[验收记录](../../docs/superpowers/plans/2026-11-04-source-plugins-project-build-validation.md)。

**历史记录（ABI Collection 已按 ADR-0013 退役）**：截至 2026-10-27，五平台受管 STATIC Module 的 ABI Collection 曾完成验收：Windows x64、WSL Ubuntu Linux x64、macOS x64 通过完整 CTest，最近一轮分别为 **36/36、34/34、34/34（104/104）**；Android ARM64、iOS ARM64 通过真实目标编译/归档、Host 采集、增量 Guard 和完成引用摘要校验。Windows 另覆盖 Release MD、Debug MD、Release MT。该验收未执行 Android/iOS 目标程序，也不扩展至其他移动 ABI、Apple Silicon 或 Simulator。详见 [ABI Profile 实施状态](abi-profile-fingerprint.md)与[计划验收记录](../../docs/superpowers/plans/2026-10-23-abi-collection.md)。

- 统一的编译器、C++ 标准库和版本选择：见 [Toolchain](toolchain.md)。
- Android SDK/NDK、CMake、ABI 与验证细节：见 [Android 工具链](android-toolchain.md)。
- macOS / iOS MacPorts、SDK、目标平台链接与部署细节：见 [Apple 工具链](apple-toolchain.md)。

## 工程原则

1. 平台无关的 API 契约与 OS/SDK、文件系统、线程、虚拟内存、窗口系统实现分离。
2. 确定的目标平台差异优先编译期选择，真正需要动态能力检测时允许运行时判断。
3. 对外接口明确错误模式、线程约束与资源生命周期，不将平台私有码替代通用契约。
4. 同一源码在不同目标平台使用各自的工具链与 ABI 配置；**ABI 兼容性是同一目标进程内的契约**，不是跨系统二进制互操作承诺。普通同树构建不生成 AbiProfile。
5. 验证需覆盖各平台专属路径，不能以 Windows 探针通过代表移动端或其他桌面端已通过。

## 尚未冻结的跨平台边界

Platform HAL 的 Module 布局、Window/Input/File/Socket/Thread/VirtualMemory/Crash API、动态库装载、最低操作系统版本、沙盒限制、跨平台 CI、交叉编译与设备验收规则。

## 访问规范

从 Codex 进入时，使用当前 Agent 的本地文件和终端工具；从 ChatGPT Web 进入时，优先通过已授权的 Desktop Commander 访问本地仓库，不调用 Codex。Linux 通过 `ssh moozen-ubuntu` 登录 Ubuntu 真机，macOS 通过 `ssh moozen-macos` 登录。两者的自动化 SSH 命令均可加 `-o BatchMode=yes`。访问方式以根目录 [AGENTS.md](../../AGENTS.md) 为准；不同平台的路径、Shell、SDK 不能互换。实际 SDK 路径请查阅上述平台工具链文档。

相关契约：[ABI](abi.md)、[Memory](../core/memory-management.md)。

## 项目宿主与游戏包

桌面原生产品支持 Editor Modular、Game Modular 和 Game Monolithic。Windows 独立 RpgGame 已通过三种入口构建和启动，两种游戏包均在搬移后的独立目录通过首帧请求。Android arm64 的两种模式完成最终链接，正式 APK 各在真机运行五个场景和两代窗口。iOS 原生链接按设备架构、平台标记及依赖核验；签名、App 模板与安装验收留到其专项设计。各平台的测试计数、实际画面与设备范围见[项目交付验收](../../docs/superpowers/plans/2026-11-29-pangu-project.md#正式矩阵)。
