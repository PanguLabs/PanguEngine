# 平台宏与目标平台枚举

状态：设计已批准，已实现并完成本规格约定的验收（2026-12-10）。详见[验收记录](../plans/2026-12-10-platform-macros-and-target-platform.md#验收记录)。

## 目标

Runtime 用统一的预处理条件选择系统头文件、声明和实现。C++ 调用方用同一个类型表达任意受支持目标。Windows 宿主工具处理 Android 项目时，其自身编译目标为 Windows，布局请求的目标为 Android。两个值各有来源，能够同时成立。

## 方案取舍

| 方案 | 做法与取舍 |
| --- | --- |
| A（已选） | 在命令行入口将平台名解析为枚举，布局请求携带可选的目标平台。配置规则在消费目标平台的位置决定 Game / Editor 约束。需要同步更新请求、校验及相关测试。 |
| B | 入口解析枚举后立即换算为现有的 `Mobile`。变动集中在入口，但布局层只能知道目标是否为移动平台。 |

## Foundation 接口

在 `Source/Runtime/Foundation/Public/PanguPlatform.h` 定义下表中的宏与 `pg::Platform`（底层类型 `std::uint8_t`）。所有受支持目标都能引用全部五个枚举成员。枚举值用于进程内表达，磁盘与命令行的映射由对应格式负责。

| 平台宏 | 枚举成员 | 当前编译目标的判定 |
| --- | --- | --- |
| `PG_PLATFORM_WINDOWS` | `kWindows` | `_WIN32` |
| `PG_PLATFORM_LINUX` | `kLinux` | `__linux__` 且未定义 `__ANDROID__` |
| `PG_PLATFORM_MACOS` | `kMacOS` | 在 Apple SDK 下判断 `TARGET_OS_OSX` |
| `PG_PLATFORM_ANDROID` | `kAndroid` | `__ANDROID__` |
| `PG_PLATFORM_IOS` | `kIOS` | 在 Apple SDK 下判断 `TARGET_OS_IOS && !TARGET_OS_MACCATALYST` |

五个宏始终定义为整数常量 0 或 1，且总和等于 1。未识别的编译目标或冲突结果产生编译错误。在 `__APPLE__` 条件内包含 `<TargetConditionals.h>`，按值检测 Apple SDK 宏。iOS 模拟器属于 iOS，这一分类独立于仓库现有的设备构建验证范围。派生宏 `PG_PLATFORM_APPLE` 表示 macOS 或 iOS。

`pg::kCurrentPlatform` 是命名空间级的 `inline constexpr Platform` 常量，采用仓库的 `kCamelCase` 命名，由五个平台宏推导。调用处直接包含此头，按 `#if PG_PLATFORM_ANDROID` 或 `#elif PG_PLATFORM_IOS` 选取预处理分支。

第一方 C++ 和 Objective-C++ 源码（含公共头）通过自动检查约束 `PG_PLATFORM_*` 的用法，包括派生宏 `PG_PLATFORM_APPLE`。在条件指令中对这些宏使用 `#ifdef`、`#ifndef`、`#elifdef`、`#elifndef` 或 `defined`（含有括号和无括号的写法）时，检查失败并提示按值判断。例如，`#ifndef PG_PLATFORM_ANDROID` 应写成 `#if !PG_PLATFORM_ANDROID`。宏取值为 0 时仍然已定义，按存在性判断会选错分支。

头文件的依赖限于编译器、标准头及 Apple 目标条件头。独立构建的宿主工具可通过 Foundation 公共头目录使用它，无需链接引擎库或等待生成头。使用该头的目标须在独立配置、项目消费及增量重建路径上都能找到并追踪它。

## Runtime 和 OriginGame 迁移

将 `Source/Runtime` 下自有 C++ / Objective-C++ 实现和公共头内的操作系统判断迁移到上述接口，涉及 Application、Log、ProjectHost 和 Renderer。保留原条件覆盖的目标集合，尤其是 Android 专用分支、Linux 桌面窗口声明、Apple 共用实现以及 UIKit / AppKit 的细分。公共类型在每个目标上的成员布局应与迁移前一致。

[OriginGameModule.cpp](../../../Projects/OriginGame/Source/OriginGame/OriginGameModule.cpp) 通过正常 Project 依赖包含公共平台头，将两处 `#ifdef __ANDROID__` 改为 `#if PG_PLATFORM_ANDROID`。

图形后端与调试能力继续使用各自的条件，如 `DIRECT3D12`、`METAL` 和 `ENABLE_GRAPHICS_VALIDATION`。Forge 集成中与 D3D12 验证组合的 `_WINDOWS` 属于需保留原语义的第三方配置条件。此次工作集中在平台识别及其调用点，Renderer 文件拆分、第三方源码、其他独立工具的全面迁移和专门验证编译器原生宏的夹具另行处理。

## CMake 目标平台识别

`cmake/PanguPlatform.cmake` 在设置 `PANGU_TARGET_PLATFORM` 时，统一按 `CMAKE_SYSTEM_NAME` 做互斥映射。`Windows`、`Linux`、`Android`、`iOS` 沿用原名，`Darwin` 映射为 `macOS`；遇到其他系统名时配置失败。各平台仍从对应的 `Platform/<平台>/Settings.cmake` 加载配置。

局部条件按实际用途书写：Apple 共用逻辑可用 `if(APPLE)`，Windows 专用逻辑可用 `if(WIN32)`，宿主工具判断使用 `CMAKE_HOST_*`。

## PanguBuildTool 布局请求

`layout --platform` 是可选参数。入口按 CMake 的实际拼写解析，`Windows`、`Linux`、`Darwin`、`Android`、`iOS` 分别映射到对应枚举，尤其注意 `Darwin` 对应 `kMacOS`。字符串转换留在工具入口；脚本层已有的平台参数仍由脚本处理。

`pg::build::layout::Request` 以 `std::optional<pg::Platform> TargetPlatform` 取代 `bool Mobile`。仅在省略 `--platform` 时传空值，按原有的非移动布局规则校验。显式传值时严格匹配上述五种拼写。传入未知名称（如 `Andriod`）或大小写错误（如 `android`）时，命令行入口报告无效值，列出有效拼写并返回失败。缺失选项所需参数值等语法错误沿用原参数解析规则。

布局校验从请求值识别 Android 和 iOS 的移动规则。默认用途为移动目标或 Monolithic 选 Game，其余选 Editor；显式 Editor 遇移动目标或 Monolithic 时沿用原诊断。`config-root` 继续使用其原有的无目标平台校验路径。此次变更无需为布局 JSON、状态文件或项目清单新增平台字段。

## 验收与实施边界

- 通过仓库五个正式目标的编译检查宏值互斥、Apple 组合值、当前平台枚举和工具链预期目标的一致性。让目标断言能发现平台被错归类的情况。桌面运行测试与移动目标编译分别记录。
- 复用 `Tests/BuildSystem/ProjectContracts/Layout.cmake` 的五平台默认用途和移动 Editor 拒绝用例。对 Modular 验证省略平台时默认 Editor、桌面宿主指定 Android 时默认 Game。验证未知名称及大小写错误均失败，并检查诊断中的有效拼写。
- 通过 OriginGame 的 Android 和桌面目标编译分别验证两处条件的正反分支及公共头可见性。源码检查的回归用例覆盖上述存在性判断、合法的按值判断，以及检查范围外的编译器原生宏。
- 验证独立宿主工具、消费 Runtime 公共头的项目和已有构建树的增量依赖。验收后同步 [平台基线](../../../wiki/foundation/platform.md) 和涉及工具契约的[构建规范](../../../wiki/foundation/build-system.md)。
- 具体的内部解析函数、CMake include 传播方式和定向测试落点由实施者结合现有结构决定。首次实现无需公开通用字符串转换、移动平台分类 API 或新增 Platform Module。
