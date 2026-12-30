# PanguEngine Agent 开发规范

本文件是 PanguEngine 仓库内各类 AI Agent 的通用开发规范（Single Source of Truth）。修改源码、工具链、文档和构建配置时均应遵守。

## 沟通与文档语言

- **中文优先，专业术语可使用英文。**
- 讨论、分析、设计说明、代码评审和项目文档优先使用简体中文；必要时保留 C++、ABI、Module、Plugin、ECS 等专业术语。
- 代码注释使用简体中文，专业术语可保留英文。注释应简明，说明原因或约束，不复述代码。
- 代码标识符、命名空间、API、命令行参数、文件路径及约定的配置键保持其原有拼写，不要为翻译而更名。

## 提交与协作

- **提交和 PR 的标题统一为 `[英文操作]: 中文描述`**，例如 `fix: 修复渲染退出`。提交信息与 PR 描述只包含标题和简体中文说明。
- **不添加任何 AI 工具或模型署名尾注**，包括 `Co-Authored-By:`、`Generated-with:`、`Signed-off-by:` 等；工具自带的署名默认值和计划模板均不得覆盖本规则。

## 项目及仓库

- PanguEngine 是基于 **C++23** 的自研跨平台游戏引擎。
- [OriginGame](Projects/OriginGame/) 是 PanguEngine 的原始 Project。开发引擎新功能后，可将其集成到 OriginGame，按[构建脚本说明](Scripts/README.md)构建项目，再在目标平台运行 OriginGame，查看新功能的实际效果。
- 目标支持 **Windows、Linux、macOS、Android、iOS**，统一采用 **C++23 + Clang**；各平台的编译器和标准库选择以 [`wiki/foundation/toolchain.md`](wiki/foundation/toolchain.md) 为准，已验证程度以 [`wiki/foundation/platform.md`](wiki/foundation/platform.md) 为准。
- **Windows 是主要开发环境**。Linux 使用 Ubuntu 真机，通过 `ssh moozen-ubuntu` 访问。macOS 通过 `ssh moozen-macos` 访问。两台主机的自动化 SSH 命令均可加 `-o BatchMode=yes`。
- 项目本地源码位于 homelab 的 **`D:\Git\PanguEngine`**。
- GitHub 远程仓库：**`PanguLabs/PanguEngine`**（`https://github.com/PanguLabs/PanguEngine`）。
- 架构设计可参考下列项目；需要核对实现细节时，查阅对应的本地源码。路径均相对于本仓库根目录。应结合 PanguEngine 已确定的需求和约束进行取舍，避免直接照搬。

| 参考项目 | 本地源码路径 |
| --- | --- |
| flecs | `../flecs` |
| TheForge | `../The-Forge` |
| UnrealEngine | `../UnrealEngine` |
| O3DE | `../o3de` |
| Godot | `../godot` |
| FlaxEngine | `../FlaxEngine` |

## 开发原则

- **构建产物名称不得包含平台名**；构建目录按宿主文件系统隔离，产物名称在各平台保持一致，文件前缀与扩展名遵循平台惯例。
- **构建系统逻辑优先使用 C++ 实现**；CMake 负责接线与集成，包括目标声明、依赖连接和构建工具调用。
- **`Pangu::` CMake 别名仅由 `Source/Runtime/` 下的真实 Module 定义**；其他目录通过这些别名消费 Runtime，自身使用普通目标名。测试夹具和 Project 的命名边界见 [`wiki/foundation/build-system.md`](wiki/foundation/build-system.md)。

## Agent 工作方式

- **子 Agent（Subagent）的模型能力不得超过主 Agent。** 派发前先核对主 Agent 实际使用的模型和推理档位，再按以下规则选择子 Agent。

  1. 按模型类别判断能力档位。同一类别的不同版本按同档处理。以 `gpt-x.y-astra` 和 `gpt-x.y-sol` 为例，`x.y` 表示版本号，Astra 的能力档位高于 Sol。
  2. 在符合能力上限且能胜任任务的模型中，优先使用最新可用版本。
  3. 同档时，子 Agent 的推理强度不得超过主 Agent。只有子 Agent 的模型能力档位更低时，才可按任务需要适度提高推理档位。

  下表示例中，`x.y` 代表最新可用版本，`x.z` 代表旧版本（`z < y`）。

  | 主 Agent（模型 / 推理档位） | 子 Agent（模型 / 推理档位） | 判定 |
  | --- | --- | --- |
  | `gpt-x.y-astra / medium` | `gpt-x.y-astra / medium`（最新版） | 符合，同档且优先使用最新可用版本 |
  | `gpt-x.y-astra / medium` | `gpt-x.z-astra / high`（旧版） | 不符合，同属 Astra，旧版本也不得超过 `medium` |
  | `gpt-x.y-astra / medium` | `gpt-x.y-sol / high` | 符合，Sol 能力档位较低，可按需提高推理档位 |
  | `gpt-x.y-sol / high` | `gpt-x.y-astra / low` | 不符合，Astra 超出主 Agent 的模型能力上限 |

- 本项目可通过 **Codex** 或 **ChatGPT Web + Desktop Commander** 进入。
- 从 **Codex** 进入时，使用当前 Agent 提供的本地文件和终端工具。
- 从 **ChatGPT Web** 进入时，**不要调用 Codex**；优先使用 ChatGPT Web 中已安装的插件，通过 **Desktop Commander** 访问和操作本地仓库。
- 优先在本地仓库 `D:\Git\PanguEngine` 检查与修改代码。需要核对远程版本时，使用 GitHub 仓库。
- 执行 Linux 命令时通过 `ssh -o BatchMode=yes moozen-ubuntu` 登录 Ubuntu 真机，从 SMB3/CIFS 挂载的 `/home/moozen/WindowsGit/PanguEngine` 运行正式 CMake preset、构建和 CTest。执行 macOS 命令时使用 `ssh -o BatchMode=yes moozen-macos`。**macOS 通过已挂载的 `/Users/moozen/WindowsGit/PanguEngine` 直接访问同一份源码，禁止将源码复制到 macOS 临时目录再构建**。正式构建统一使用根目录 `CMakePresets.json`：Windows/Android 输出到源码仓库的 `Build/Windows`、`Build/Android`（NTFS），Linux 输出到 `$HOME/PanguEngineBuild/Linux`（ext4），macOS/iOS 输出到 Mac 的 `$HOME/PanguEngineBuild/macOS`、`$HOME/PanguEngineBuild/iOS`（APFS）。各平台 BuildRoot 必须隔离，旧 SMB 构建树不得与新构建树混用。macOS/iOS 的编译器与 SDK 细节见 [`wiki/foundation/apple-toolchain.md`](wiki/foundation/apple-toolchain.md)；Android 以只读参考项目 `D:\AllProject\AndroidStudio\CppDemo` 的构建流程为参照，具体配置见 [`wiki/foundation/android-toolchain.md`](wiki/foundation/android-toolchain.md)。不要将 Windows 路径、Shell 或平台库行为直接视为可跨平台复用。
- Ubuntu 真机桌面验收前，按[Ubuntu 桌面操作指南](docs/misc/unlock-ubuntu-screen.md)检查 `seat0`。**已登录的 GNOME Wayland 会话锁屏时，必须先唤醒并解锁，不能直接改用虚拟显示。** 确认 `Active=yes`、`LockedHint=no` 后使用原会话，按需临时保持亮屏。测试结束后恢复原锁屏状态。
- 解锁失败或确认没有可用的本地桌面会话时，记录原因，再按[Ubuntu Wayland 虚拟显示指南](docs/misc/ubuntu-wayland-virtual-display.md)继续隔离回归。仅为验收命令指定虚拟显示的 `WAYLAND_DISPLAY`，原生桌面未验证项仍列为待验。
- Android 真机唤醒、解锁、投屏和安装按[Android 真机操作指南](docs/misc/unlock-android-screen.md)执行。`adb install` 失败时，将本轮 APK 复制到目标设备的 `/sdcard/Download/`，告知文件名并等待用户手动安装。核对已安装包后再继续验收。
- 使用 Blender `bpy` 程序化生成或修改游戏 3D 模型前，先阅读 [Blender bpy 参数化建模指南](docs/assets/blender-bpy.md)。用 `.py` 描述建模规则，用 `.json` 保存可调参数，并将两者与生成的模型一并交付。
- 共享 Agent Skills 的唯一规范目录为 `.agents/skills/`。
- 新工作区可从仓库根目录执行 `python Scripts/setup-agent-links.py`，为 Claude Code 生成本地 Skills 映射：Windows 使用 Junction，Linux/macOS 使用 Symlink。
- `.claude/skills` 是本地生成的目录映射，不应提交到 Git；Codex 可以直接使用 `.agents/skills/`。
- 新建或修改的 `CMakeLists.txt` 使用 `cmake_minimum_required(VERSION 4.0)`，并按目标平台校验编译器；具体规则以 [`wiki/foundation/toolchain.md`](wiki/foundation/toolchain.md) 和 [`wiki/foundation/build-system.md`](wiki/foundation/build-system.md) 为准。新增及修改的 CMake 标识符遵守 [`wiki/foundation/cmake-naming.md`](wiki/foundation/cmake-naming.md)，不为统一命名擅自破坏现有接口。
- 修改完成后尽可能执行针对性的构建、测试或静态检查，并明确说明未验证的部分。

## 目录维护与生命周期

- `wiki/`：长期架构规范的权威来源，纳入 Git；设计变更同步相关规范与 ADR，并区分设计状态与实现状态。
- `docs/superpowers/specs/`：正式设计规格纳入 Git，完成后保留；被替代的规格标明 Superseded。
- `docs/superpowers/plans/`：正式实施计划纳入 Git；完成后保留任务状态、验收摘要、关键提交与遗留问题，不存放大量执行日志或临时 Diff。
- `Tests/`：长期维护的正式测试纳入 Git，Plan 完成后不自动清理；仅在功能移除、契约废弃、测试重复或已被等效测试替代且不降低有效覆盖时删除或合并。新增、维护、删除测试或记录测试验收时，遵守 [Tests 维护规范](Tests/README.md)。
- `.superpowers/sdd/<plan>/`：Plan 执行期间的临时上下文、探针、脚本、日志和评审产物统一放在对应工作区，不纳入 Git，不放入 `.probe/`。Plan 完成并通过 Review 与验收后，必须先归档必要结论并确认无运行任务依赖，再删除对应目录，作为 Plan 的收尾步骤；未完成、暂停或验收失败的 Plan 保留。
- `.probe/`：非 Plan 执行产生的临时 Probe/PoC，不纳入 Git，按需清理；有长期价值的测试迁入 `Tests/`，设计结论同步 `wiki/`。正式验收不得依赖未版本化的 Probe。
- 各平台 BuildRoot：构建产物与缓存不纳入 Git，按需清理；不得擅自删除其他任务或平台正在使用的构建状态，不混用不同宿主的构建树。

## C++ 编程规范

- 编写、修改、重构或评审 C++ 代码前，阅读并遵守 [`wiki/foundation/cpp-guidelines.md`](wiki/foundation/cpp-guidelines.md) 中的开发原则与最佳实践；具体领域的契约以对应子系统规范为准。
- 代码格式以根目录 [`.clang-format`](.clang-format) 为准；命名与静态检查以根目录 [`.clang-tidy`](.clang-tidy) 为准，使用仓库配置执行检查。
- 以上规范适用于引擎源码、工具、测试、临时验证探针及 `wiki/` 中的 C++ 示例；修改示例中的标识符时，同步相关正文与跨文档引用。第三方代码按独立的依赖与检查边界处理。
- 修改后运行针对性的 `clang-format`、`clang-tidy` 及构建/测试。`clang-tidy` 优先使用实际目标的编译数据库；文档代码片段可在上述规则指定的临时文件目录中补齐最小依赖上下文验证，并说明验证限制。
- 确有必要的诊断豁免应限定到具体检查和最小代码范围，并就近说明原因。

## 设计文档

- 架构规范统一位于 `wiki/`；从 [`wiki/README.md`](wiki/README.md) 进入，按 Foundation / Core / Runtime 分类。Runtime 按功能领域组织，不使用统一 Subsystem 架构，见 [Service 规范](wiki/core/service.md)。
- 具体子系统文档是该子系统设计的权威来源；`wiki/decisions/` 保存重大决策的理由与替代关系。
- 严格区分 Frozen、Partially Frozen 与 Draft，不能将历史讨论草案当作已实现或全部冻结的接口。

<!-- CODEGRAPH_START -->
## CodeGraph

In repositories indexed by CodeGraph (a `.codegraph/` directory exists at the repo root), reach for it BEFORE grep/find or reading files when you need to understand or locate code:

- **MCP tool** (when available): `codegraph_explore` answers most code questions in one call — the relevant symbols' verbatim source plus the call paths between them, including dynamic-dispatch hops grep can't follow. Name a file or symbol in the query to read its current line-numbered source. If it's listed but deferred, load it by name via tool search.
- **Shell** (always works): `codegraph explore "<symbol names or question>"` prints the same output.

If there is no `.codegraph/` directory, skip CodeGraph entirely — indexing is the user's decision.
<!-- CODEGRAPH_END -->
