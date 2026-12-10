# 平台宏与目标平台枚举实施计划

> 执行者按复选框记录进展。可使用 `superpowers:subagent-driven-development` 分任务实施并评审，或使用 `superpowers:executing-plans` 在当前会话实施。

**目标**　统一五个平台的条件编译，允许宿主构建工具用强类型表达其他目标平台。

**架构**　Foundation 提供自包含的公共头。Runtime 和 OriginGame 用宏选择声明与代码。宿主工具在命令行入口解析目标，在布局校验处应用用途规则。

**技术栈**　C++23、Clang、CMake 4.0+、Ninja、CTest。源码规则检查使用 Python 3 标准库。

**已批准规格**　[平台宏与目标平台枚举](../specs/2026-12-10-platform-macros-and-target-platform-design.md)。2026-12-10 已完成实施、分支评审及验收。

## 全局约束

- 五个互斥的 0/1 宏各对应一个 `pg::Platform` 枚举值。`PG_PLATFORM_APPLE` 是派生宏。`pg::kCurrentPlatform` 取决于编译当前翻译单元的工具链。
- Foundation 公共头可由独立宿主工具直接包含。平台名的文本转换属于工具入口。沿用现有布局 JSON、状态文件格式和各平台公共类型的成员布局。
- 按 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[测试维护规范](../../../Tests/README.md)及其分层规则接线。Windows、Ubuntu、Mac 分别使用仓库约定的源码挂载与 BuildRoot。

## 评审重点

1. Android 也定义 Linux 原生宏。目标断言使用 CMake 的预期平台作为独立依据（任务 1）。
2. Apple 共用分支和 UIKit / AppKit 分支覆盖范围不同。macOS 与 iOS 分别编译 Renderer（任务 3）。
3. 宿主、显式目标、参数省略和无效拼写有四种不同语义（任务 2）。
4. 项目消费图要感知独立工具所用公共头的变化。用可修改的工具镜像做增量测试（任务 2）。
5. 存在性判断可能跨行，也可能只出现在注释或字符串中。源码检查要给出准确的诊断位置（任务 4）。

### 任务 1　Foundation 平台接口与独立编译断言

**文件**　新建 `Source/Runtime/Foundation/Public/PanguPlatform.h`、`Tests/Toolchain/Module/PlatformContract.cpp`。修改 `cmake/PanguPlatform.cmake`、`Tests/Toolchain/Module/CMakeLists.txt` 和 `Tests/Toolchain/README.md`。

- [x] 在 `cmake/PanguPlatform.cmake` 设置 `PANGU_TARGET_PLATFORM` 的五分支中，将首支改为 `if(CMAKE_SYSTEM_NAME STREQUAL "Android")`。用五个平台 preset 配置时，核对已有的 `Pangu target` 输出依次与对应引擎平台名一致，特别是 `Darwin` 映射为 `macOS`。其余局部的平台、宿主与编译器条件按原语义处理。
- [x] 将测试源加入已有的 `PanguToolchainProbe`。按已归一化的 `PANGU_TARGET_PLATFORM` 选择测试用枚举成员名，并作为私有定义传入探针，断言 `static_assert(pg::kCurrentPlatform == pg::Platform::PG_TEST_EXPECTED_PLATFORM);`。对六个宏各检查取值为 0 或 1、五个目标宏之和为 1，并检查 Apple 派生值及每个目标宏与对应枚举的等价关系。在 Windows 测试图构建此目标，确认首次失败原因为缺少新头。
- [x] 实现规格表中的六个宏、`enum class pg::Platform : std::uint8_t` 和 `pg::kCurrentPlatform`。条件冲突或目标未知应给出编译诊断；Apple 条件头仅在 Apple 分支包含。探针使用 Foundation 公共头目录，以同时验证无生成头、无 Runtime 链接依赖的消费方式。
- [x] 执行下方矩阵中的探针构建。确认所有目标均通过静态断言，五个枚举成员在任一目标均可引用。提交 `feat: 增加编译平台宏与目标平台枚举`。

### 任务 2　目标平台进入布局请求

**文件**　`BuildTools/PanguBuildTool/{CMakeLists.txt,Private/Main.cpp,Private/BuildLayout.h,Private/BuildLayout.cpp}`、`cmake/{PanguBuildLayout,PanguPlugins}.cmake`、`Tests/BuildSystem/ProjectContracts/{Layout,Incremental}.cmake`。

- [x] 扩充 Layout 现有矩阵。在 Modular 模式下断言省略参数得到 Editor，`Android` 和 `iOS` 均得到 Game，`Darwin` 得到 Editor。显式 `Andriod`、`android` 和空字符串须返回 CLI 参数错误并列出五种合法拼写。保留已有的移动 Editor 拒绝用例；确认旧实现对拼错平台的用例会错误成功。
- [x] 为独立 `PanguBuildTool` 私有引入相对于工具源码的 Foundation 公共头目录。在入口实现局部 `ParseTargetPlatform(std::string_view) -> std::optional<pg::Platform>`。有参数才解析，解析失败时报告原始输入并返回 CLI 参数错误码 2。仅省略时把空值交给布局层。
- [x] 将 `Request::Mobile` 改为 `std::optional<pg::Platform> TargetPlatform`。内部 `ValidateConfiguration` 的末参数接收该类型，按 Android/iOS 决定移动规则。`ResolveConfigRoot` 传空值。确认桌面工具选择另一目标时完全由请求值决定用途。
- [x] 在布局及插件消费图现有的宿主工具输入列表中追踪同一份平台头（相对于实际工具源码根定位）。在 Incremental 的 ToolMirror 中按原相对路径复制该头，修改镜像头触发重新配置与宿主工具重编，再次构建应恢复 no-op。对照镜像中未变的工具源，避免仅证明真实 Engine 因其他输入重建。
- [x] 在已满足仓库版本锁条件的提交上运行 `cmake -Dcase=Layout -P Tests/BuildSystem/ProjectContracts/Run.cmake` 及同入口的 `-Dcase=Incremental`。核对两项通过、未知平台在写布局状态之前失败。提交 `feat: 布局请求使用强类型目标平台`。如专项要求先提交，先提交再验收，在收尾记录结果。

### 任务 3　迁移 Runtime 与 OriginGame

**文件**　以下路径相对于 `Source/Runtime/`：

- `Application/Private/{GameEntry.cpp,GraphicsApplication.h}`
- `Log/Private/{LogFormat.cpp,NativeLogThread.h}`、`Log/Private/Platform/Posix/{LogFileStore.cpp,NativeLogIo.cpp,NativeLogThread.cpp}`
- `ProjectHost/{Main.cpp,ProjectLaunch.cpp}`
- `Renderer/{Private/Backends/ForgeBackend.cpp,Public/RendererTypes.h}`

项目消费点为 `Projects/OriginGame/Source/OriginGame/OriginGameModule.cpp`。

- [x] 为上述调用点直接包含公共头，按原分支的目标集合逐项迁移。保留混合条件中的后端和功能宏，特别是 Forge 使用的 `_WINDOWS`。Linux 桌面独有的表面成员继续只在 Linux 桌面声明；原 Apple 共享路径使用 `PG_PLATFORM_APPLE`。
- [x] 将 OriginGame 两处条件改为 `#if PG_PLATFORM_ANDROID`。在已提交、版本锁满足的图上运行 `.\Scripts\build.ps1 build -Project .\Projects\OriginGame -Kind Game`。Android 按 [ProjectConsumer 示例](../../../Scripts/README.md#androidwindows-上交叉编译)用 `Projects/OriginGame/Project.toml` 配置本项目的 Android 图，构建该图的 `OriginGameForGame`，核对两个图均编译了 `OriginGameModule.cpp`。
- [x] 按下方矩阵构建实际 Runtime，在三桌面运行受影响的 Log、Renderer 等既有测试。复核已迁移文件内的原生平台判断与规格例外。提交 `refactor: 统一运行时与原始项目的平台判断`。

### 任务 4　预处理用法自动检查

**文件**　新建 `Tests/Toolchain/PlatformMacroUsage.py`，在 `Tests/CMakeLists.txt` 的桌面测试段注册 `PlatformMacroUsage`，在 `Tests/Toolchain/README.md` 记录入口。

- [x] 先写输入字符串形式的好坏用例。坏例覆盖四种指令 `ifdef/ifndef/elifdef/elifndef`、两种 `defined` 拼法、混合布尔表达式、续行及 `PG_PLATFORM_APPLE`。好例覆盖按值判断、`#ifdef __ANDROID__`、注释、普通字符串及含伪指令行的原始字符串。断言诊断含文件、行号、宏名及按值判断的提示。先运行这些用例验证能暴露未实现的扫描行为。
- [x] 实现 `python Tests/Toolchain/PlatformMacroUsage.py`，依次执行这些用例及仓库扫描，退出码区分成功与违规。扫描第一方 C++ / Objective-C++ 源及头文件，覆盖 Runtime、BuildTools、Projects、Plugins（含嵌套项目插件）、Tests、Benchmarks 以及 `cmake/` 等目录内的 `.cpp.in`、`.h.in` 源码模板。排除所有层级的构建产物、第三方和临时目录。先处理续行、注释和字面量，再检查预处理指令 token，允许宏定义本身。将该命令注册为 precommit 的 toolchain 契约测试。
- [x] 运行 `ctest --preset windows-precommit --no-tests=error -R '^PlatformMacroUsage$' --output-on-failure`。确认用例被实际执行且违规样本被检出，真实源码通过。提交 `test: 检查统一平台宏的存在性误用`。

### 任务 5　五平台验收与文档归档

| 地点 | 配置、构建与通过标准 |
| --- | --- |
| Windows、Ubuntu、macOS | 各自执行 `cmake --preset <p>-tests`，其中 `<p>` 为 `windows`、`linux`、`macos`。在对应测试图构建 `PanguToolchainProbe`，构建 `cmake --build --preset <p>-precommit`，运行 `ctest --preset <p>-precommit --no-tests=error --output-on-failure`。确认包含新的源码检查，并对实际注册的受影响测试补充定向运行。 |
| Windows → Android、Mac → iOS | 使用 `android-arm64`、`ios-arm64` configure preset，追加 `-DBUILD_TESTING=ON -DPANGU_BUILD_ENGINE_TESTS=ON` 后以对应 build preset 构建 `--target PanguToolchainProbe PanguEngineTargets`。核对实际 SDK、目标架构和 Renderer 编译成功。验证后恢复该构建根先前的测试配置。 |
| 独立工具和项目 | 核对任务 2 的 Layout / Incremental、任务 3 的桌面及 Android OriginGame 结果。Ubuntu 使用 `/home/moozen/WindowsGit/PanguEngine`，Mac 使用 `/Users/moozen/WindowsGit/PanguEngine`，按平台分离构建根。 |

- [x] 对改动的 C++ 文件运行仓库格式检查及基于各实际目标编译数据库的 clang-tidy。记录命令、受测平台、通过的测试数量及无法验证的部分。树相同时按仓库规则复用已有全量结果。
- [x] 更新 `wiki/foundation/platform.md`、`wiki/foundation/build-system.md`，记录公共接口、布局参数语义与实际验收范围。在本计划勾选任务并归档关键提交、结果和遗留问题。若执行期间使用 `.superpowers/sdd/`，在完成验收、归档且确认无运行任务依赖后清理本计划对应目录。提交 `docs: 记录平台接口与布局验收结果`。

## 验收记录

| 验证对象 | 命令与结果 |
| --- | --- |
| Windows、Linux | 在 Windows 本机与 Ubuntu 真机分别配置 `<平台>-tests`，构建 `PanguToolchainProbe` 和 `<平台>-precommit`，再运行对应 CTest preset。Windows 308/308、Linux 304/304。Windows 另构建并运行 `PanguRendererHostTests.Host.RendererOwnedByExactHost`，1/1。 |
| macOS | precommit 首次运行 301/302。当时新增的扫描器回归用例处于预期失败阶段。最终修订重建探针和 precommit 目标，用 `ctest --preset macos-precommit --rerun-failed --no-tests=error` 复跑 `PlatformMacroUsage`，1/1；再定向运行 Log、Renderer 测试，120/120。 |
| Android、iOS | `android-arm64` 与 `ios-arm64` 的 `PanguToolchainProbe`、`PanguEngineTargets` 构建通过，两端已恢复 `BUILD_TESTING=OFF`。iOS Renderer 归档的 `LC_BUILD_VERSION` 为平台 2、最低 18.0、SDK 18.2，构建架构为 arm64。 |
| OriginGame | Windows Game Modular 构建，以及 Android Game Monolithic 的 `OriginGameForGame` 构建通过。两图均实际编译 `OriginGameModule.cpp`。Android 宿主共享库含 AArch64 ELF 头与 Android 标识。 |
| 布局及增量 | Windows 分别运行 `cmake -Dcase=Layout -P Tests/BuildSystem/ProjectContracts/Run.cmake` 和相同入口的 `-Dcase=Incremental`，退出码均为 0。旧版接受 `Andriod` 并返回 Editor；新版拒绝无效名称。工具镜像分别修改源文件及平台头，两种输入都触发重建并恢复 no-op。 |
| 静态检查 | 已对本次改动的 C++ 文件运行 `clang-format --dry-run --Werror`。Windows 引擎、项目宿主、OriginGame、独立工具及 Ubuntu POSIX 实现使用对应编译数据库运行 `clang-tidy -p`。工具与探针新增诊断已修复。Ubuntu 的既有 `ModuleIdentity.h` 仍有三条命名及指针运算相关诊断。 |

**关键提交**　`d0dd9e0` 实现 Foundation 与探针。探针用 CMake 归一化的平台名选择预期宏，再逐个核对宏与枚举的对应关系。`508acce` 实现强类型布局请求，`d4ab05a` 迁移 Runtime 和 OriginGame，`c817778` 接入源码检查。

**修复与回归**　macOS 的 Ninja 曾把带 `../..` 和规范形式的同一头文件重复登记。`488f860` 统一追踪实际工具源码根下的规范路径。分支评审复现了源码检查对续行、跨行块注释、数字分隔符和生成目录的误判，`43b28ce` 补入回归并修复。移动验收范围为编译、链接和产物检查。
