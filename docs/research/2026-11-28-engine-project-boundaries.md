# UE5、O3DE、Godot 的 Engine 与 Project 边界

2026-11-28 · 源码调研。本文为定义 `PanguProject` 提供依据，文末的定义是讨论稿。核对范围为本地描述文件、启动与构建代码、项目模板。三个引擎均采用源码静态核对。

## 哪些变化会产生新 Project

三个引擎都允许一个 Project 持续增加内容。打开哪个项目、用哪套引擎处理它，各有独立的依据。启动哪个场景、构建哪个宿主、导出哪个平台，都可以在已经选定的 Project 内决定。

| 本地源码版本 | 开发工具如何识别 Project | 如何选定 Engine | 同一 Project 内可以改变什么 |
| --- | --- | --- | --- |
| UE 5.8.3 · `396c9f059903` | 打开命名的 `.uproject`，以所在目录为项目根 | 桌面工具读取 `EngineAssociation`，引擎树内的项目也可按目录关系找到引擎 | 增加地图或模块，分别构建 Game 和 Editor Target。[项目描述符](../../../UnrealEngine/Engine/Source/Runtime/Projects/Public/ProjectDescriptor.h#L45) · [桌面关联逻辑](../../../UnrealEngine/Engine/Source/Developer/DesktopPlatform/Private/DesktopPlatformBase.cpp#L423) |
| O3DE 26.05 · `3db6943249d8` | 项目根含 `project.json`，引擎根另有 `engine.json` | 项目声明引擎名称和可选版本条件，本地工具可解析到注册的引擎或指定路径 | 增加 Level、启用 Gem、生成项目的 Launcher。[引擎描述符](../../../o3de/engine.json#L2) · [项目模板](../../../o3de/Templates/MinimalProject/Template/project.json#L2) · [Launcher 生成](../../../o3de/Code/LauncherUnified/launcher_generator.cmake#L170) |
| Godot 4.8.0 rc · `7c97c297793c` | 源工程中含 `project.godot` 的目录成为 `res://` | 用户先运行某个编辑器或运行时，由它打开目录或资源包并解释项目设置 | 增加场景或脚本，选择主场景、单独运行某个场景，或为不同平台导出。[项目装载](../../../godot/core/config/project_settings.cpp#L668) · [启动参数](../../../godot/main/main.cpp#L523) · [资源路径](https://docs.godotengine.org/en/stable/tutorials/scripting/filesystem.html) |

## UE5：项目描述符、地图和构建目标各有入口

`FProjectManager::LoadProjectFile` 读取选定的项目文件。`FProjectDescriptor` 保存描述格式版本、引擎关联、项目模块和插件引用。桌面工具遇到非空的 `EngineAssociation` 时读取该标识，路径形式的值按项目文件位置解析。对于引擎识别为本树内的项目，写入时可留空，读取时沿父目录寻找引擎安装。项目设置另有 `ProjectID` 字段，因此不能把引擎安装标识当作项目自身的 ID。[项目加载](../../../UnrealEngine/Engine/Source/Runtime/Projects/Private/ProjectManager.cpp#L28) · [描述符字段](../../../UnrealEngine/Engine/Source/Runtime/Projects/Public/ProjectDescriptor.h#L76) · [安装关联读写](../../../UnrealEngine/Engine/Source/Developer/DesktopPlatform/Private/DesktopPlatformBase.cpp#L423) · [项目 ID](../../../UnrealEngine/Engine/Source/Runtime/EngineSettings/Classes/GeneralProjectSettings.h#L48)

Engine 提供可复用的运行时、编辑器、构建工具和引擎内容。项目可拥有自己的 `Content/`、`Config/`、`Plugins/` 和 `Source/`。资源系统分别挂载 `/Engine/` 和 `/Game/`，两者在同一进程中仍能表达资源归属。第一人称模板在 `DefaultEngine.ini` 指定编辑器启动地图和游戏默认地图，增加或更换地图只涉及项目内容和启动配置。[官方目录说明](https://dev.epicgames.com/documentation/unreal-engine/unreal-engine-directory-structure) · [资源挂载](../../../UnrealEngine/Engine/Source/Runtime/CoreUObject/Private/Misc/PackageName.cpp#L900) · [模板地图设置](../../../UnrealEngine/Templates/TP_FirstPerson/Config/DefaultEngine.ini#L7)

空白 Blueprint 模板的 `Modules` 为空，仍是有效 Project。空白 C++ 模板的 Game 和 Editor 两个 `.Target.cs` 都使用同一个 `TP_Blank` 模块。由此可以分别回答“有没有游戏 C++ 模块”和“要生成几个可执行目标”，两者都不决定 Project 数量。IDE 工程文件也可以从项目源码重新生成。[Blueprint 模板](../../../UnrealEngine/Templates/TP_BlankBP/TP_BlankBP.uproject#L6) · [Game Target](../../../UnrealEngine/Templates/TP_Blank/Source/TP_Blank.Target.cs#L10) · [Editor Target](../../../UnrealEngine/Templates/TP_Blank/Source/TP_BlankEditor.Target.cs#L10) · [Epic 工程文件说明](https://dev.epicgames.com/documentation/unreal-engine/managing-game-code-in-unreal-engine)

## O3DE：分别描述 Engine、Project 和 Gem

本地 `engine.json` 声明 `engine_name=o3de`、`version=2.6.0` 和分项 API 版本，也列出引擎提供的 Gem 搜索位置和内置项目。`MinimalProject` 的 `project.json` 则区分 `project_name`、`display_name`、`project_id` 与 `engine`。创建项目时可传入项目 ID，也可生成 UUID。登记工具记录项目或引擎的位置，使本机可以找到它们。[引擎清单](../../../o3de/engine.json#L2) · [项目模板](../../../o3de/Templates/MinimalProject/Template/project.json#L2) · [项目 ID 生成](../../../o3de/scripts/o3de/o3de/engine_template.py#L1805) · [登记实现](../../../o3de/scripts/o3de/o3de/register.py#L493)

项目的 `engine` 可带版本条件，`compatible_engines` 表达已知兼容范围。开发者可在 `user/project.json` 指向本机的 `engine_path`。C++ 启动代码分别查找项目根、引擎根，CMake 的 EngineFinder 还处理显式模块路径和已登记引擎。三种信息回答不同问题：项目是谁、团队选择哪种引擎、本机从哪里打开它。不同工具的具体查找顺序各有实现。[官方项目配置](https://www.docs.o3de.org/docs/user-guide/project-config/) · [运行时根目录查找](../../../o3de/Code/Framework/AzCore/AzCore/Settings/SettingsRegistryMergeUtils.cpp#L552) · [CMake EngineFinder](../../../o3de/Templates/MinimalProject/Template/cmake/EngineFinder.cmake#L14) · [Python 引擎选择](../../../o3de/scripts/o3de/o3de/compatibility.py#L28)

`MinimalProject` 把项目的 `Gem/` 列入 `external_subdirectories`，用 `gem_names` 选择项目 Gem、Atom 等依赖。引擎按 Project 名生成 GameLauncher，也可以生成服务器宿主。模板自带一个 Level，并在项目 Registry 中设置启动时加载哪个 Level；仓库的 `AutomatedTesting` 则在同一项目下维护多个测试关卡。它直接说明“一个验证场景”可以只是已有 Project 的一项内容。[Gem 选择](../../../o3de/Templates/MinimalProject/Template/project.json#L16) · [模板启动关卡](../../../o3de/Templates/MinimalProject/Template/Registry/load_level.setreg) · [测试关卡目录](../../../o3de/AutomatedTesting/Levels) · [Launcher 生成](../../../o3de/Code/LauncherUnified/launcher_generator.cmake#L170)

## Godot：从资源根打开项目，场景是可选择的入口

编辑源工程时，Project Manager 发现 `project.godot`，资源路径相对于它的目录解析。`--path` 选择项目，支持路径覆盖的构建还可用 `--scene` 指定本次运行的场景。项目设置的 `application/run/main_scene` 给出默认入口。脚本、场景和其他资源可以在同一个根目录下组织，切换启动场景无需生成另一个工程。[项目发现](../../../godot/editor/project_manager/project_list.cpp#L1091) · [路径与场景参数](../../../godot/main/main.cpp#L523) · [默认场景读取](../../../godot/main/main.cpp#L4381) · [Godot 文件系统说明](https://docs.godotengine.org/en/stable/tutorials/scripting/filesystem.html)

Godot 的 `config_version` 用于解析配置格式，`application/config/features` 可表达引擎分支及构建特性；这些字段参与兼容性判断。运行时由已启动的 Godot 提供。导出时可以用目标平台的导出模板搭配项目数据，运行时也能从内嵌或独立的 PCK 读取设置和资源。平台导出配置保存在项目的 `export_presets.cfg`，同一份内容可以导出多个交付物。[特性来源](../../../godot/core/config/project_settings.cpp#L80) · [格式版本检查](../../../godot/core/config/project_settings.cpp#L997) · [资源包装载](../../../godot/core/config/project_settings.cpp#L668) · [导出配置](../../../godot/editor/export/editor_export.cpp#L275) · [官方导出说明](https://docs.godotengine.org/en/latest/tutorials/export/exporting_projects.html)

## 对 PanguProject 的建议

**建议定义：PanguProject 是用选定的 PanguEngine 开发、构建和运行一个游戏、应用或验收工程的项目单元。它以项目根目录界定业务代码、内容和配置的归属，可包含多个场景和宿主目标。** Engine 拥有可跨项目复用的 Runtime、工具和构建接口。Project 选择引擎、组合所需 Module 和 Plugin，决定自己的宿主启动什么内容。[Pangu 构建规范](../../wiki/foundation/build-system.md#源码-plugin--project-构建政策与最小实现) · [ADR-0014](../../wiki/decisions/0014-source-plugins-project-build.md)

| 要决定的事情 | Pangu 已经具备的依据 | 定义时建议保留的边界 |
| --- | --- | --- |
| 这个 Project 从哪里打开 | 现有独立 Project 由顶层 CMake 接入，`find_package(PanguEngine)` 后调用 `pangu_initialize()`，Engine 进入同一构建图。[源码包入口](../../cmake/FindPanguEngine.cmake#L48) | 若编辑器或命令行需要在配置 CMake 前识别 Project，可引入轻量根描述文件。文件名、格式、是否需要跨移动的稳定 ID 属于后续设计。 |
| 用哪份 Engine 构建 | Project 正式构建锁定 Engine Git 提交，本机路径选中源码树，已有显式本地联调机制。[锁定政策](../../wiki/decisions/0014-source-plugins-project-build.md) · [MyGame 接入](../../Tests/BuildSystem/ProjectIntegration/MyGame/CMakeLists.txt#L38) | 分别表达项目身份、引擎修订、本机路径。若新增描述文件，沿用现有依赖和锁定信息的权威来源，避免两处维护同一个值。 |
| 一个 Project 能运行什么 | `MyGame` 夹具按平台配置桌面 Game、Editor 或移动宿主。Renderer 桌面验收会复制同一份 Project 到每个用例的工作目录。[多宿主实例](../../Tests/BuildSystem/ProjectIntegration/MyGame/CMakeLists.txt#L266) · [验收目录生成](../../Tests/Renderer/Acceptance/BuildProject.cmake#L36) | 清屏、三角形、网格和变换可作为同一图形应用的可选场景，CTest 可以逐场景判定结果。验证独立接入、最小依赖或独立部署时，可为相应用例保留隔离环境。 |

对当前 Renderer，最直接的判断标准是**新增内容是否需要独立的工程归属**。给同一批场景增加相机、材质或模型，可以沿用现有 Project。需要独立选择引擎修订、维护另一套业务依赖和发布生命周期时，再考虑另建 Project。第一步只需把 Project、宿主和场景的关系说清楚，描述文件格式和运行时场景选择机制可以分别决定。

### Pangu 是否需要 UE 的 Native Projects

UE 的 Native 是项目相对于某份引擎工作树的位置关系。UE 5.8.3 读取根目录的 `*.uprojectdirs`，对列出的树内目录向下查找一层，再按项目名登记 `.uproject` 路径。例如要发现 `Projects/MyGame/MyGame.uproject`，可在清单中加入 `Projects/`。本地随附的清单列出 `./`、`Engine/Source/` 和 `Engine/Programs/`。桌面工具可以据此为树内项目留空 `EngineAssociation`，从而让整棵工作树迁移后仍可关联。[默认搜索目录](../../../UnrealEngine/Default.uprojectdirs) · [项目发现](../../../UnrealEngine/Engine/Source/Runtime/Core/Private/Misc/UProjectInfo.cpp#L23) · [安装关联](../../../UnrealEngine/Engine/Source/Developer/DesktopPlatform/Private/DesktopPlatformBase.cpp#L423) · [Epic 对 Native Project 的说明](https://dev.epicgames.com/community/learning/knowledge-base/eP9R/unreal-engine-what-s-a-native-project)

这些发现结果也决定引擎工作区可以构建哪些目标。UE 5.8.3 的 UnrealBuildTool 在 `FindGameProjects` 中有两个入口。生成引擎工作区时，未指定单个项目就枚举 Native Projects，把整个列表交给 `DiscoverTargets`，再将引擎与各游戏的 Target 加入工作区。为指定的外部 `.uproject` 生成工作区时，`OnlyGameProject` 只加入该游戏。实际编译按 Target 及其依赖执行；省略项目路径时，UBT 还可以从 Native Target 名反查所属项目。[项目集合](../../../UnrealEngine/Engine/Source/Programs/UnrealBuildTool/ProjectFiles/ProjectFileGenerator.cs#L944) · [发现并纳入目标](../../../UnrealEngine/Engine/Source/Programs/UnrealBuildTool/ProjectFiles/ProjectFileGenerator.cs#L1209) · [构建时解析目标归属](../../../UnrealEngine/Engine/Source/Programs/UnrealBuildTool/Configuration/Descriptors/TargetDescriptor.cs#L569)

**建议 PanguProject 支持两种构建入口。** 对 Pangu 的 CMake/Ninja 构建而言，“同一棵树”指一次 configure 生成同一张目标图，同一宿主、平台、配置和链接模式下可分别选择其中的 Target。

| 构建入口 | 一棵构建树包含什么 | 所有权与用途 |
| --- | --- | --- |
| Engine 为顶层，接入内部 Project（建议新增） | 一份 Engine 加零到多个 Project，例如 `Projects/GameA` 和 `Projects/GameB` | Engine 初始化一次；A、B 各自声明业务目标、插件消费与部署目录，引用同一组 Engine Target。构建 A 只构建 A 及其依赖。适合在同一工作区开发引擎与多个游戏、样例。 |
| 外部 Project 为顶层（已有） | 一份选定的 Engine 加一个 Project | Project 自己选择并锁定引擎、持有顶层配置，通过 `pangu_initialize()` 接入 Engine。一个 Project 仍可有 Game、Editor 等多个宿主。[独立 Project 契约](../../wiki/decisions/0014-source-plugins-project-build.md#decision) · [源码包接入](../../cmake/FindPanguEngine.cmake#L84) |

当前 Pangu 的构建布局从顶层 `CMAKE_SOURCE_DIR`、`CMAKE_BINARY_DIR` 取得一组 Project 根，并把当前 Project 上下文放在全局属性里。现有多个独立 Project 可以串行重配、复用 EngineBuildRoot，却不能据此在一次 configure 后同时选择 A、B。实现内部模式时，需让业务 Target 取得所属 Project 的源码根、生成目录及部署上下文，同时保证同图目标名可区分。用同一棵树先构建 A、再构建 B、再回到 A，全程无需重新配置，且 A 的产物不被 B 覆盖，即可验证这项能力。至于用显式列表还是搜索目录决定成员，可独立选择。[当前构建布局](../../cmake/PanguBuildLayout.cmake#L24) · [全局布局属性](../../cmake/PanguBuildLayout.cmake#L47) · [既有串行复用契约](../../wiki/foundation/build-system.md#源码-plugin--project-构建政策与最小实现)

目录布局还需与版本控制区分。独立游戏仓库可以锁定一个已存在的 Engine 提交。如果引擎与示例由同一 Git 仓库一起提交，示例随该提交复现；在该提交中记录它自己的 SHA 会形成自引用。Pangu 现有 Renderer 验收会把夹具复制到工作目录，再把正在验收的 Engine HEAD 写入副本的 `Engine.commit`。正式采用同仓布局时，应先明确这种版本语义。[修订校验](../../cmake/PanguEngineRevision.cmake#L111) · [验收副本的提交锁](../../Tests/Renderer/Acceptance/BuildProject.cmake#L51)
