# Engine 产物复用与独立 Project 构建图

设计已采纳。现行契约见 [ADR-0021](../../../wiki/decisions/0021-engine-project-build-graphs.md) 与[构建入口](../../../Scripts/README.md)。

## 目标与用户决定

开发者可以从任意工作目录传入项目目录或 `Project.toml` 构建一个游戏。内部、外部 Project 都拥有独立的消费图；使用同一 Engine checkout 和兼容配置时，共用 Engine 生产图。外部 Project 无需登记，移走后也不影响其他项目。根目录默认构建 Engine，不顺带构建内置游戏。Project 请求与 Engine 冲突的 ABI 选项时终止该次构建，不为它另建引擎。

所有正式 Engine 和 Project 构建产物的路径移除 `Native`、`External-<标识>` 两种图身份目录。开发期共享涵盖桌面 Modular 的宿主与动态库，也涵盖 Monolithic 可独立编译的引擎静态库。保留现有五平台 BuildRoot、C++23 工具链、模块所有权和交付策略。本次不引入安装版引擎 SDK、二进制插件兼容承诺或通用编译缓存。

## 讨论过的方案

| 方案 | 优点 | 取舍 |
| --- | --- | --- |
| 内部项目在引擎图，外部项目独立建图 | 最接近当前桌面 Modular 实现 | 项目移出仓库会改变其构建方式，Monolithic 和移动端要分别维护两条路径 |
| 内外部 Project 都加入同一张 Engine 图 | Ninja 可直接复用同一组真实引擎 target | 新增、移除外部项目改变共享图的配置，开发者要管理工作区中的项目集合 |
| **选定：Engine 生产图 + 每个 Project 独立消费图** | 输入项目路径即可构建；引擎目标只有一个生产者；可独立移动、部署项目 | 需要维护静态与动态目标的导出、配置校验以及跨图构建顺序 |

UE5 的参考点是按项目发现 Target、按所有者放置产物、按编译环境判断是否可共享。UBT 可以合并一次请求中多个 Target 的动作；源码引擎的普通 Monolithic Target 默认倾向独立环境。PanguEngine 使用现有 CMake/Ninja 图，并利用单 Module 单库与项目静态 Catalog 复用兼容的引擎静态库。对应本地 UE5 源码为 `UnrealBuildTool/System/NativeProjects.cs`、`Configuration/Rules/TargetRules.cs` 和 `Modes/BuildMode.cs`。

## 构建入口和所有权

### 从项目侧选择 Engine

本轮只定义 CMake 命令行开发流程。首次配置通过 `PANGU_ENGINE_SOURCE_DIR` 选择本机 Engine checkout，选择结果保存在该项目配置目录的 `CMakeCache.txt`。外部项目的 `Engine.commit` 随源码提交，记录要求的版本；本机 checkout 路径无需写入清单或全局注册表。

以下是重构完成后的 Windows / Editor / Modular / Release 示例。从带有正式顶层 `CMakeLists.txt` 的外部项目目录执行，假设仓库规定的工具链环境已就绪，项目清单名为 `RpgGame`。

```powershell
$engineRoot = 'D:/Git/PanguEngine'
$projectRoot = (Get-Location).Path
$projectBuild = Join-Path $projectRoot 'Build/Windows/Editor/Modular/Release'
$options = @(
    '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
    '-DPANGU_TARGET_KIND=Editor', '-DPANGU_LINK_MODE=Modular',
    "-DPANGU_ENGINE_SOURCE_DIR=$engineRoot",
    "-DCMAKE_C_COMPILER=$env:LLVM_ROOT/bin/clang.exe",
    "-DCMAKE_CXX_COMPILER=$env:LLVM_ROOT/bin/clang++.exe"
)
cmake -S $projectRoot -B $projectBuild @options
cmake --build $projectBuild --target RpgGameForEditor
```

只有清单的项目使用计划新增的公共 CMake 顶层。例如在同一 PowerShell 环境中构建内置 `OriginGame`，由 `-S` 选择入口，用清单指定业务源码，构建图仍归该项目所有。

```powershell
$projectRoot = Join-Path $engineRoot 'Projects/OriginGame'
$projectBuild = Join-Path $projectRoot 'Build/Windows/Editor/Modular/Release'
cmake -S "$engineRoot/cmake/ProjectConsumer" -B $projectBuild @options "-DPANGU_PROJECT_MANIFEST=$projectRoot/Project.toml"
cmake --build $projectBuild --target OriginGameForEditor
```

以后在任意目录运行相同的 `cmake --build` 即可。Engine 自带脚本已知自身 checkout，可继续直接接受项目路径。IDE 关联、工程文件生成和工作区集成留待后续讨论。

### 构建目标

| 入口 | 构建行为 |
| --- | --- |
| 根 preset 或脚本普通 build | 只配置 Engine 和已显式启用的测试等引擎侧目标。默认构建不发现、配置或编译内置游戏。CTest 仍可在显式运行集成测试时准备项目夹具。 |
| 按项目 build | 保留现有目录、清单、用途、链接模式和指定目标的调用语义。内置项目直接使用所在 Engine checkout，无需 `Engine.commit`。外部项目先校验自己的 `Engine.commit`。随后都只配置所选项目。 |
| CMake 首次配置 Project | 在工具链就绪、Engine 尚无构建产物的 checkout 上，首次 CMake 配置自动准备列出项目目标所需的宿主工具、导出信息和生成文件。Runtime 与宿主的编译留到首次构建相应目标。 |
| `cmake --build` 构建项目目标 | 构建 `<名称>ForEditor`、`<名称>ForGame` 等正式目标时，与按项目脚本一样自动刷新引擎依赖。自定义 CMake 目标可供 Editor 和 Game 共用，也可限定用途，并可用 `cmake --build <项目配置目录> --target <目标名>` 单独构建。按项目脚本继续只接受现有标准目标。 |
| Project Clean / Rebuild | Clean 只清理所选项目当前配置的产物。Rebuild 在此范围内重新构建项目，对 Engine 做正常增量检查。彻底重编共享引擎由开发者在 Engine 侧显式发起。 |
| 按项目运行、部署和 CI | 保留项目图上的 `<名称>ForGame`、`<名称>ForEditor` 及适用的 `<名称>DeployGame`。CI 如需验证全部内置项目，显式枚举清单，逐项调用同一入口。 |

Engine 图拥有 Runtime、引擎插件及辅助库、适用的通用宿主、引擎侧生成头和实现。Project 图拥有业务模块、项目插件、项目侧生成代码、清单与部署目录。Modular 的项目消费共享宿主与动态库；Monolithic 的项目编译自己的 Catalog、链接项目可执行产物。移动应用壳和打包工作由项目侧入口协调，目标平台引擎库由对应的 Engine 图生产。交叉编译使用宿主构建的工具。

项目选择一组引擎插件时，入口将所需引擎目标交给生产图；项目自己的插件路径、业务代码、Catalog、资源和清单只进入消费图。A 与 B 选择不同插件不会使引擎构建根依赖某个当前 Project。按需补齐引擎插件依赖，包括仅通过传递链接或普通辅助库引入的依赖。B 的请求不得删改 A 仍引用的导出接口或生成头。只改变插件选择时，共用 Runtime 不应重编。

项目可以通过 `pangu_meta_consume` 向 Engine 请求某个已登记公共头的生成物。需求以所属 Module、登记头路径和 `EMIT` 模式标识；生产者在同一配置下按头合并 `typed_access` 与 `description`。例如 A 先请求类型访问，B 随后请求描述，B 首次构建即得到描述，A 回来仍能使用类型访问。仅新增需求时允许刷新受影响的生成物及其真实依赖；未登记或私有头仍按原规则报错。[反射与 Meta 规范](../../../wiki/core/reflection-meta.md)

沿用现有插件发现规则：发现阶段检查候选插件的清单与身份，启用后才执行其 CMake。只有插件 B 依赖某个可选 SDK 时，未启用 B 的项目应能在缺少该 SDK 的机器上配置和构建。[源码插件接入契约](../../../wiki/decisions/0014-source-plugins-project-build.md)

## 目录与身份

沿用每个平台现有的 Engine 平台根与 Project 平台根，在各自根下直接使用 `<Game|Editor>/<Modular|Monolithic>/<配置>/` 作为配置目录。保留现有宿主文件系统隔离和内部分类，平台进入目录名，库与可执行文件沿用平台惯例命名。以下为 Windows Game Monolithic Release 的例子。

```text
<Engine>/Build/Windows/Game/Monolithic/Release/
    CMakeCache.txt  build.ninja  Lib/  Generated/
<Project>/Build/Windows/Game/Monolithic/Release/
    CMakeCache.txt  build.ninja  Bin/  Lib/  Generated/  Deploy/
```

示例只列常用成员，各目录按实际目标生成。Linux、macOS、iOS 继续使用宿主本地的 Engine 与 Project 平台根，Android 按现有 Windows 宿主布局。继续记录源码真实路径、配置和构建根归属，拒绝同名项目误占其他源码的根。当前 preset 所支持的架构由平台配置校验；相同路径遇到不同架构或不兼容工具链时明确失败。新增架构矩阵超出本次范围。

## 一次项目构建

1. 配置时解析项目真实路径、平台、用途、链接模式和配置，选定 Engine 与 Project 配置根。外部项目校验版本锁。先检查受支持的项目级覆写，避免用项目设置重配共享引擎。
2. 配置或刷新 Engine 图，导出 CMake targets、公共使用要求、生成头和运行时文件的位置，以及平台链接依赖。Project 配置时核对生产者身份和环境，按真实 Runtime 对应的 `Pangu::` 名称导入。即使库和宿主尚待编译，CMake 也能完成配置，并通过 `cmake --build <项目配置目录> --target help` 列出目标。
3. 外部项目每次构建正式目标时，在刷新 Engine 前复核所选 checkout 的版本锁（含 Git HEAD、已跟踪改动及子模块状态），即使本次没有重新 configure。校验通过后，在构建锁内先处理消费图所有 CMake 配置输入的失效，再读取本次目标的引擎依赖与公共头 Meta 需求。按新请求刷新生产者；若导出接口发生变化，先同步消费图，再编译、链接或部署项目。即使只修改被 `include()` 的 `Project.cmake`，新引入的引擎辅助库也必须在这一次 `cmake --build` 中补齐。文件生成和复制均建立显式依赖。静态库的传递依赖、注册引用和链接选项传递到最终链接步骤。在版本锁有效的前提下，只改引擎实现文件后用 `cmake --build` 构建同一项目，也应刷新相应库，无需另行执行引擎构建命令。
4. 首版允许共用同一 Engine 配置根的项目构建请求排队，协调范围覆盖 Project 读取共享产物的链接或部署步骤。不同 Engine 配置根可以并行，例如 Editor 与 Game、Debug 与 Release。脚本与直接调用 CMake 遵循相同的协调规则，同时保护项目自身的写入目录，采用一致锁顺序。构建失败后可修复重试。

## C++ ABI 边界

Engine 定义受控构建环境。生产者和消费者核对源码与构建根、平台与架构、工具链及 SDK/NDK、标准库与 Runtime、用途与链接模式、配置、影响公共头或类型布局的开关及编译定义。以现有桌面共享环境校验与 imported target 的编译要求为起点，补全移动端和 Monolithic 的实际差异。项目应通过受支持的配置入口设置这些值；普通业务私有宏和警告级别按其实际作用处理。对受管理的公共 ABI 设置，项目 target 上的冲突覆写同样需要诊断。

冲突时在编译项目源码前给出设置名、引擎值与项目值，保留已有兼容构建。公共编译要求与引擎库配套传递。继续遵守现有 STL、所有权、模块入口和卸载契约；无需恢复逐翻译单元 AbiProfile 或插件二进制预检。参见 [C++ ABI 基线](../../../wiki/foundation/abi.md)。

## 迁移与实现者可决定的细节

- **设计建议**：保留现有脚本的按项目调用及现有项目清单，内部项目无需为了成为消费者新增顶层文件。模板与正式项目入口应共用配置和构建逻辑，使首次 CMake 配置、标准目标的引擎依赖刷新和项目自定义依赖在各适用模式下都能工作。为需要调整的旧命令提供迁移提示。
- **设计建议**：正式消费图一律导入 Engine 产物。保留现有公开源码包发现和初始化接口的既有调用场景；旧嵌入式调用若需要本地编译 Engine，必须使用调用者独占的二进制树，与正式共享产物隔离。迁移内部适配层与测试夹具不能使正式 Project 再次编译一份引擎。
- 更新根 presets、按项目入口、布局工具、导入导出、Android Gradle、现有 iOS 构建及部署路径、测试预设、清理与开发脚本。保留当前支持的 Target 和平台组合。移动端原先通过 `PANGU_EXTERNAL_PROJECT` 选项目的调用迁入项目入口，保持原本支持的打包流程。
- Android 以已有成功构建记录的模板为基准，保留 Gradle/AGP、AndroidX Swappy Prefab 和 APK 打包流程。应用侧管理 staging、Prefab 解析与 APK 输出。命令行 preset 当前使用 TheForge 随附的 Swappy；对照模板实际使用的 NDK、SDK/API、架构、原生 Debug/Release、编译选项和依赖归档，逐目标确定复用范围。CLI 与 AGP 须先从各自实际配置核对 Engine 根的规范路径相同，再比较同一原生配置下新增的编译、归档动作。只有输入兼容的目标才共享产物，保留显式依赖来源，不要求命令行改用 AAR。共享引擎产物不得持久依赖应用 staging 路径。[Android 模板验收入口](../../../Tests/Renderer/PresentationCheck/AndroidStudio/README.md)
- 迁移占用新路径的旧外部 Monolithic 树时，先备份旧目录并准备空树。脚本在启动 CMake 前检查归属；若拒绝，旧缓存和对象应逐字节保留。直接运行 `cmake -S … -B …` 时，CMake 即使配置失败也可能保存命令行 `-D` 参数；`--fresh` 更会先移除旧缓存。直接入口对可识别的旧树给出诊断，保护旧产品对象，不把旧树当作新图的输入。需要保留原缓存内容时，备份必须早于任何一次直接重配。
- 实施阶段同步 [Build System](../../../wiki/foundation/build-system.md)、关联 ADR、入口说明与正式测试。实现者可决定导出文件名、显式目标请求的内部表示和锁的实现；路径计算与配置事实优先复用 PanguBuildTool，CMake 负责目标与依赖接线。

## 验收

| 场景 | 可观察结果 |
| --- | --- |
| 单独构建 Engine | 默认命令成功，编译动作、链接动作和产物中均无内置游戏；显式项目与 CI 入口仍能构建内置项目。 |
| CMake 首次配置及增量构建 | 从空的 Engine 和 Project 配置目录开始，只配置项目即可列出正式目标，期间无 Runtime 或宿主的完整编译。用内置项目验证修改引擎实现后通过同一目标重建并运行，结果反映修改。独立负例先让外部项目成功配置，再切换 Engine 提交，仅执行 `cmake --build`，必须在刷新引擎前报告版本冲突。 |
| 项目自定义目标 | 用一个生成业务资源的自定义目标接入 Editor 和 Game，验证它在两个图中均可单独构建，正式项目目标也能自动取得更新后的资源。按项目脚本仍使用标准入口。 |
| 首次内部 A，再构建外部 B，再回到 A | 相同配置下，对比真实 Ninja 编译、归档及链接动作，共用引擎目标零重编和零重复归档；B 仅补缺少的引擎依赖并构建自身。A 的清单仍可运行；移走 B 后仍可从根入口构建 Engine 或 A。 |
| Modular / Monolithic | 桌面 Editor 与 Game Modular 以同一宿主分别加载 A、B；Game Monolithic 复用引擎静态库，每个游戏链接自己的 Catalog，部署产物可独立启动。验证引擎和项目插件、传递辅助库、生成头与静态注册。 |
| 清理、重建与并发 | A、B 共用引擎配置时 Clean 或 Rebuild A，B 仍可运行，未变更的引擎库零重编。并发发起两个同配置项目请求，允许排队，两者产物均可用；不同配置间能够并行推进。 |
| 依赖变更与失败 | 改业务源码只重编相应项目；改公共引擎头后按依赖刷新；仅修改项目 CMake 扩展增加未构建引擎库时，一次构建成功；A、B 分别请求同一引擎公共头的两种 Meta 能力，A→B→A 均可实际使用相应生成物；版本或 ABI 冲突时明确失败，恢复原配置后增量构建可继续。未启用插件的专用 SDK 缺失时，无关项目仍可构建。 |
| Android 模板 | 按现有模板执行 `:app:assembleAgdkDebug`，检查 APK 和实际原生链接所用的 Swappy 来源。按相同配置逐目标对照命令行输入及构建动作，仅将输入兼容且实际复用的产物计入验收。 |
| 平台与迁移 | 在正式宿主检查五平台配置与已有支持的构建、链接或打包入口；移动端区分编译、最终链接、打包、真机运行证据。新正式路径中无图身份目录；验证旧缓存碰撞与不同源码根误用的诊断。 |

正式覆盖按 [Tests 维护规范](../../../Tests/README.md) 扩展。实际执行、平台结果与遗留限制见[实施计划](../plans/2026-12-02-engine-project-build-graphs.md)。
