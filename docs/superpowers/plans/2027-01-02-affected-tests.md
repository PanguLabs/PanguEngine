# 第四阶段　按 Git 变更选择桌面受影响测试 V1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 开发者可在 Windows、Linux、macOS 用 `fast -Affected` 检查工作区，用 `precommit -Affected` 检查分支累计净变化，能追溯选中、跳过或回退的原因。

**Architecture:** 两端脚本只负责参数、本地 Git 预检和执行。CMake 在现有测试根一次配置中提供 File API 应答和测试注册清单，PanguBuildTool 用 C++ 计算影响，现有 Area 路径完成构建、发现、执行及报告。

**Tech Stack:** C++23、Clang、CMake 4.0+、Ninja、CTest、CMake File API codemodel-v2、已有 ThirdParty::NlohmannJson、Git、Windows PowerShell 5.1+、Bash 3.2+。测试和性能报告沿用 Python 3 标准库。

**Spec:** [按 Git 变更选择受影响测试 V1](../specs/2027-01-02-affected-tests-design.md)，设计提交 `892b6357`，2027-01-02 已确认。执行前读完两份文档。

## Global Constraints

- 在 `feat/affected-tests` 上实施。一次只使用一个宿主的同一测试根，锁、配置隔离和 `--fresh` 策略沿用 `cmake/ConfigureEngineRoot.cmake`。跨主机使用仓库约定的共享源码和各自 BuildRoot。
- 仅桌面 fast、precommit 可自动选择。保留裸 full、手动 full -Area、原有参数和退出码。无新 Preset、标签、结果缓存、额外运行时、网络访问或第二次配置。最小单位为 Area。
- 三态成功结果 `skip / selected / fallback` 分开表示。错误独立非零退出。禁止用空列表、分析器异常或 Git 失败代表成功跳过。只在范围可证明时缩小；fast 私有实现有限传播须明示。
- 执行时遵守 AGENTS.md、[C++ 规范](../../../wiki/foundation/cpp-guidelines.md)、[CMake 命名](../../../wiki/foundation/cmake-naming.md)、[测试维护](../../../Tests/README.md)。C++ 无异常、保留 RTTI。修改的 CMakeLists 保持 4.0 和 Clang 校验。按实际编译数据库跑 clang-format 与 clang-tidy，第三方隔离。
- 每个任务先写失败测试并确认预期失败，再实现、复测、审查差异、按文件提交。以下文件均相对仓库根；同一目录内用短文件名。只在实施时创建 `.superpowers/sdd/2027-01-02-affected-tests/` 存放临时证据，正式用例留在 Tests。

## Review Focus

1. 暂存后磁盘内容恢复，或暂存删除后原样重建同一路径。按基线到磁盘净变化判断，不能仅对两份路径列表取并集（任务 1）。
2. 切换配置后留下旧应答，失败配置留下新候选文件。正式执行不得混读，预览不得将旧图当成有效图（任务 2、5）。
3. 源文件同时被产品和测试直接编入，或被多个目标共享。必须完整保留归属，也不能经聚合目标误选兄弟（任务 3、4）。
4. 文件从 Public 移至另一模块 Private。删除侧的公开传播不能丢失，旧侧证据不足必须回退（任务 4）。
5. 无关的旧测试程序与新动态库不兼容。必须在 PRE_TEST 前限制发现，子 CTest 不继承外层筛选（任务 6）。

---

## 文件分工与执行约定

| 边界 | 文件与职责 |
| --- | --- |
| Git 与命令行 | 新增 `Scripts/affected-git.ps1`、`Scripts/affected-git.sh` 读取 Git；`Scripts/build.ps1`、`Scripts/build.sh` 负责唯一一次调度 |
| 图与注册 | `cmake/ConfigureEngineRoot.cmake` 管理查询与发布；`cmake/PanguTesting.cmake` 提供注册事实；新增 `cmake/Testing/AffectedGraph.cmake` 和 `cmake/Testing/AffectedRules.json` 分别管理图交接与版本化规则 |
| 工具 | 以下 `Tool` 指 `BuildTools/PanguBuildTool`。新增 `Tool/Private/Affected/` 下的模型、图读取、选择和命令入口。沿用 `Tool/Private/Main.cpp` 的路径参数和 `Tool/CMakeLists.txt` 的现有宿主目标。不得在 Shell 或 CMake 复制反向遍历 |
| 测试 | 新增 `Tests/Scripts/AffectedTests.py` 为统一驱动，`Tests/Scripts/Affected/` 放隔离输入。`Tests/Scripts/BuildScriptsTests.cmake` 扩展参数与退出契约。`Tests/CMakeLists.txt` 在 Engine 图注册验收 |
| 交付 | `Scripts/test-performance.py`、`Tests/Scripts/TestPerformance.py`、`Scripts/README.md`、`Tests/README.md`、`wiki/foundation/testing.md` |

以下命令在源码根运行。Windows 示例变量只在执行时设置。`-k` 用 unittest 的名称子串筛选，每次核对实际发现数大于零。测试驱动不得吞掉子进程失败。`Tests/Scripts/AffectedTests.py` 在未设置测试根时使用独立临时目录，始终在隔离目录中初始化 Git，不更改真实仓库的提交、分支或配置。断言块描述测试契约，辅助对象由各任务的测试夹具提供。GraphRead 与 Selection 使用 Python 风格表示预期集合，实现时在 AffectedTests.cpp 用等价的 GoogleTest 断言。

```powershell
cmake --preset windows-tests
$graph = 'Build/Windows/Tests/Engine'
$py = Get-Content "$graph/PanguTestPython.txt" -TotalCount 1
$toolRoot = "$graph/BuildTools/PanguBuildTool"
$env:PANGU_AFFECTED_TEST_TOOL = (Resolve-Path "$toolRoot/PanguBuildTool.exe").Path
$test = 'Tests/Scripts/AffectedTests.py'
```

第 3 至 5 项修改工具时，先用 `cmake --build $toolRoot --target PanguBuildTool --parallel 4` 更新工具，再执行该项验证命令。若头文件变更触及已有工具入口，将相关翻译单元也纳入检查。提交前对任务列出的实际改动路径执行 `git add -- <路径>`、`git diff --cached --check`、`git commit -m "<下列标题>" -- <相同路径>`；不得把其他任务或用户文件带入。

### Task 1　取得一致的 Git 快照并支持无工具预检

**文件**　新增 `Scripts/affected-git.ps1`、`Scripts/affected-git.sh`、`cmake/Testing/AffectedDocs.txt`、`Tests/Scripts/AffectedTests.py`、`Tests/Scripts/Affected/GitCases.json`。此步不开放正式 CLI。

**接口**　`Get-AffectedSnapshot(root, tier, base)` 与 `get_affected_snapshot root tier base` 返回同一版本的 ASCII 行流。首行按 Tab 分隔 `v1, branch, head, strategy, baseOid`，branch 为引用名的 UTF-8 十六进制或 `detached`。其后每行 `状态<TAB>仓库相对路径的字节十六进制`，按路径字节排序去重。状态为 A、M、D、T（类型变化或符号链接）、U（未跟踪）、S（子模块）；最后一行 `end<TAB>记录数`。失败不得输出可消费的半份快照。无须写临时文件即可在 DryRun 使用。

- [x] 在临时仓库用明确身份创建分叉、合并和 detached HEAD。两个原生入口共用同一组 GitCases。定义测试驱动的 `snapshot` 包装，断言解析后的提交与路径，不由待测算法计算期望值。

```python
self.assertEqual(snapshot("fast").paths, {"已暂存 a", "修改", "新文件"})
self.assertEqual(snapshot("precommit").paths, {"分支", "已暂存 a", "修改", "新文件"})
self.assertEqual(snapshot("precommit").base, fork_oid)
self.assertEqual(snapshot("fast", "origin/main").base, tracking_oid)
self.assertEqual(restored.paths, set())
```

- [x] 执行 `& $py -B $test -k GitSnapshot`，确认因缺少入口失败。补齐换行、空格、中文、忽略文件、暂存删除后重建、冲突、脏子模块、缺失引用、多个共同祖先、无 main、无共同历史和选项注入向量。
- [x] 两端在仓库根按参数调用 Git。默认 fast 用 HEAD，precommit 用 `git merge-base --all refs/heads/main HEAD` 且必须唯一；显式 Base 仅接受单一提交引用，拒绝空值、前导选项、范围和非提交。禁用按需联网。检查未合并条目，再读 `git diff --no-ext-diff --no-textconv --no-renames --ignore-submodules=none --raw -z <oid> --` 和 `git ls-files --others --exclude-standard -z`。校验每条命令退出码、模式与 NUL 边界。Windows 用二进制标准输出，Bash 用 NUL 读取与 pipefail，禁止经换行拆原始路径。
- [x] 同路径删除与未跟踪重建需用基线 blob、文件模式及 Git 规范化后的磁盘内容核对，无写对象操作。保留类型变化、子模块指针或脏状态，重命名按 D+A。保留原始路径字节，不能表示的路径不可静默丢失。
- [x] 在 `cmake/Testing/` 增加两端可逐行读取的 `AffectedDocs.txt`，每行一个精确路径或以 / 结尾的目录前缀。白名单仅含根 README.md、wiki/ 与 docs/ 下的普通 .md。仅普通文件可忽略，测试输入、特殊文件和未经确认的文档保留。两端从同一份清单读取，快照仍保留文档以便配置后复核。未知记录和损坏清单须报错。
- [x] 重跑 `& $py -B $test -k GitSnapshot`，要求全部通过，预检不启动 CMake 或已编译程序。提交 `feat: 统一桌面受影响测试的 Git 变更预检`。

### Task 2　发布与当次配置绑定的图输入

**文件**　修改 `cmake/ConfigureEngineRoot.cmake`、`cmake/PanguTesting.cmake`，新增 `cmake/Testing/AffectedGraph.cmake`、`Tests/Scripts/Affected/Graph/CMakeLists.txt`。扩展 `Tests/Scripts/AffectedTests.py`。复用现有三列目录。

**接口**　新增 `_pangu_begin_affected_query(root runId)`、`_pangu_publish_affected_graph(root runId)`。测试根下 `Affected/Manifest.json` 为唯一已发布入口，`Affected/Registrations.json` 保存注册记录。两者版本 1。`runId` 是本次正式请求的随机标识，作为启动脚本的 `-DaffectedRunId=...` 参数传在 `-P` 前，不持久化为引擎选项。

- [x] 用最小 CMake 图注册一个 fast GoogleTest、一个 precommit 脚本测试和一个仅准备目标。测试 `GraphPublication` 断言如下。

```python
self.assertEqual(rows["CoreTests"]["tier"], "fast")
self.assertEqual(rows["ScriptCheck"]["buildTargets"], ["Observer"])
self.assertNotIn("PrepareOnly", rows)
self.assertEqual(after.area_catalog_bytes, before.area_catalog_bytes)
self.assertEqual(manifest["runId"], request_id)
```

- [x] 执行 `& $py -B $test -k GraphPublication`，确认找不到本轮清单。
- [x] 在 `pangu_register_gtest`、`pangu_register_test` 记录唯一键（种类和名称）、area、tier、buildTargets、直接脚本输入和声明目录。为脚本补充可选 `INPUTS`，不猜动态路径。单独保存 `pangu_test_build_dependencies` 的领域准备边。使用 JSON 安全编码，配置末尾统一写出，避免分号或空格截断。脚本注册的 COMMAND 不能安全还原时，依靠显式规则或回退。登记宿主程序实际路径，复用 `PANGU_BUILD_TOOL_EXECUTABLE`。
- [x] 在测试根锁内、唯一一次配置前让旧发布失效。受影响模式写 `client-pangu-affected/query.json` 请求 codemodel-v2 和 cmakeFiles-v1，客户端携带 runId。处理显式和隐式 fresh，保留 IDE 查询以及原有 toolchains 请求。成功后检查 index 中本客户端原样请求标识、响应文件、配置身份与登记文件，再以同目录临时文件替换 Manifest。普通测试配置使旧发布失效，不要求普通用户先有分析器。
- [x] Manifest 写入源码根、图根、platform/config/kind/linkMode、工具路径和版本、index 与应答路径、注册清单、规则及配置输入的内容标识。追踪自动收集目录的文件成员。无变化重新配置允许复用内容标识；任一不完整输入不具备精确预览资格。
- [x] 重跑 `GraphPublication`，覆盖首次配置、重复成功、其他客户端、切换 Kind、失败遗留旧 index 和候选、空格路径。执行 `ctest --preset windows-full -R '^TestInfrastructure[.]Registration$' --no-tests=error` 验证原注册契约。提交 `feat: 为受影响测试发布配置图和注册元数据`。


### Task 3　读取构建目标并建立可追溯的反向关系

**文件**　新增 `Tool/Private/Affected/Graph.h`、`Graph.cpp` 以及 `Tests/BuildTools/PanguBuildTool/AffectedTests.cpp`。修改 `Tool/CMakeLists.txt`、`Tests/BuildTools/PanguBuildTool/CMakeLists.txt`、`Tests/CMakeLists.txt`。

**接口**　命名空间 `pg::build::affected`。`ReadGraph(const std::filesystem::path& manifest) -> std::expected<Graph, std::string>`。`Graph` 保存目标 ID、名称、路径到全部 ID 的索引、反向邻接表、按目标及输入索引的注册记录、Area 目标对照。沿用宿主无异常 JSON 读取与路径转换。

- [x] 手工构造最小 codemodel，应含 Core → Foundation（左侧依赖右侧）、Reader → Core、独立 Unrelated、同一个源直接编进 Core 和 DirectTests。在独立 GoogleTest 套件 `GraphRead` 中断言同名不同 ID、共享输入与环。真实应答由任务 5 验证。

```python
self.assertCountEqual(graph.owners("Core/Shared.cpp"), ["Core", "DirectTests"])
self.assertIn("Reader", graph.consumers("Core"))
self.assertNotIn("Unrelated", graph.consumers("Core"))
self.assertEqual(graph.script_areas("Check.cmake"), ["toolchain"])
```

- [x] 在 `Tests/BuildTools/PanguBuildTool/CMakeLists.txt` 增加 `PanguAffectedTests`，新增同目录 `AffectedTests.cpp`，用现有 GoogleTest 注册模式接入 `area.build`、precommit。在 `Tests/CMakeLists.txt` 新增 `pangu_add_build_tools_tests` 组 `Affected`，`BUILD_TARGETS PanguAffectedTests PanguBuildTool`、`TEST_REGEX "^PanguAffectedTests[.]"`。用例在独立目录落盘样例，直接断言 Graph 的索引。先只链接 `ThirdParty::GoogleTestMain` 并禁用异常。
- [x] 执行本任务末尾的配置与构建命令，确认因缺少 Graph.h 或读取接口而失败。
- [x] 在 Tool 建立共享的 `PanguAffectedCore` 静态工具库，供宿主与对应测试链接。定义 `Graph` 中的 `OwnersByPath`、`ConsumersById`、`RegistrationsById` 和 `RegistrationsByInput`，以一对多集合保存。按配置和 ID 读取 codemodel 并解析源根相对路径，处理生成文件、外部目标、别名和重复源。构建反向边时把测试注册作为终点，截断测试聚合、发现和准备目标，保留共享夹具的真实消费者。拒绝矛盾注册、歧义配置和断裂 ID。禁止仅凭目录名映射测试。
- [x] 独立构建命令为 `cmake --preset windows-tests`、`cmake --build --preset windows-precommit --target PanguTestsPrecommitAreaBuild`。然后执行 `ctest --preset windows-precommit -R '^BuildTools[.]PanguBuildTool[.]Affected$' --no-tests=error`，确认无跨领域误选且环可终止。提交 `feat: 建立测试归属和构建目标反向依赖图`。

### Task 4　从变更路径计算影响与保守回退

**文件**　新增 `Tool/Private/Affected/Selection.h`、`Selection.cpp`、`cmake/Testing/AffectedRules.json`。修改 Tool 的 CMakeLists、`Tests/BuildTools/PanguBuildTool/AffectedTests.cpp`。实际领域从当前注册图取得。

**接口**　`Select(const Graph& graph, const Request& request, const Rules& rules) -> std::expected<Decision, std::string>`。Request 含任务 1 快照、层级与手选集合。Decision 包含 mode、strategy、baseOid、changedCount、automatic、manual、areas、targets、excluded、reasons 和 limited。每个自动领域至少有一条路径到目标或显式规则到注册的理由。结果稳定排序，重复路径去重。规则文件由 `version`、`modules`、`consumers`、`fallback` 四部分组成。模块条目明确 `root`、`targets`、`areas`、`publicRoots`、`privateRoots`、`exclusiveInputs`；最后一项只允许声明已确认无其他直接消费者的路径，默认空。补充规则用仓库相对的精确文件或目录前缀指向领域及注册标识，不接受任意正则。

- [x] 以手工预期固定 `Selection` 测试。夹具用 core、reader、direct、toolchain 作为独立领域，ReaderTests 链接 Reader，DirectTests 直接编译共享实现且仅依赖 Core 的私有实现文件。独立脚本通过显式规则接收 Core 的影响。

```python
self.assertEqual(select("fast", private).areas, {"core", "direct", "toolchain"})
self.assertEqual(select("precommit", private).areas, {"core", "direct", "reader", "toolchain"})
self.assertIn("reader", select("fast", public).areas)
self.assertEqual(select("fast", private, manual=["reader"]).areas, all_four)
self.assertEqual(select("fast", unknown, manual=["core"]).mode, "fallback")
self.assertEqual(select("fast", moved).areas, select("fast", deleted_and_added).areas)
```

- [x] 先在 `AffectedTests.cpp` 添加测试，执行下方工具组构建，确认选择接口缺失或集合不符。补充共享测试库、脚本专用输入、测试源码、源文件直接编入多个测试、同一输入同时命中规则和图、仅命中更高层级及多路径中只有一个未知的测试。
- [x] 用版本 1 规则记录稳定模块根、实际目标、所属领域、公开与私有根、显式追加消费者、强制回退路径、旧路径归属证据。首批覆盖现有 Runtime 模块，单独列出 Editor 与测试脚本关联。核对 `Source/Runtime/Log/Private/LogFormat.cpp`、`Tests/SceneGraph` 三领域、`Tests/Support` 和 `Tests/Scripts`。对无法完整列举的 Shader、Asset 资源、Plugin、BuildTools、动态加载与独立工程输入显式回退，说明原因。规则自身、全局 CMake、预设、工具链、通用入口、目标或边变更均回退。规则不可消除图的命中。
- [x] 实现逐路径合并。fast 私有实现命中所属领域、直接编入源的测试、显式消费者；公共接口、共享头、公开性不明、precommit 产品改动遍历反向闭包。共享夹具覆盖全部使用者。独立测试源命中所属注册。先收集原始命中，再过滤 Tier、合并手选，保留排除原因。无解释的零命中回退；只有高层级且并集为空时报错。回退仍检查手选，走原整层入口。
- [x] 在选择单测中使用首次检出的图和手工 D/A 记录，任务 5 再用两个真实提交交叉验证。已证明稳定的自动收集目标新增实现可缩小；应入图却缺失的实现回退。旧侧用未变化的完整归属规则或基线声明，无法证明覆盖所有旧消费者时回退。断言同模块改名、跨模块、Public 转 Private、新增未列入源清单的公开头以及删除共享源的选择。禁止另配基线图。
- [x] 执行 `cmake --build --preset windows-precommit --target PanguTestsPrecommitAreaBuild` 和 `ctest --preset windows-precommit -R '^BuildTools[.]PanguBuildTool[.]Affected$' --no-tests=error`，覆盖 GraphRead 与 Selection。确认按实际测试注册排除兄弟，所有预期集合逐项相等。提交 `feat: 按层级传播变更并对未知影响保守回退`。

### Task 5　统一执行决定和只读预览

**文件**　新增 `Tool/Private/Affected/Command.h`、`Command.cpp`，修改 `Tool/Private/Main.cpp`、`Tool/CMakeLists.txt`、`Tool/Private/Affected/Graph.cpp`、`cmake/Testing/AffectedGraph.cmake`、`Tests/Scripts/AffectedTests.py`。

**接口**　`PanguBuildTool affected-tests --manifest <path> --tier <tier> --platform <platform> --config <config> --kind <kind> --mode <mode> [--area <csv>]`，正式运行追加 `--run-id <id> --report <path>`，预览改用 `--preview`。stdin 是任务 1 的 ASCII 快照。stdout 只有一行 `v1|selected|<areaCSV>|<targetCSV>` 或 `v1|fallback||`。人读理由输出 stderr，正式执行将完整 Decision 写入本次唯一的 JSON。无变化跳过由前置脚本负责。成功返回 0，参数错误 2，分析错误 1。

- [x] 编写 `DecisionProtocol`。正常执行和有效预览选择相同，过期预览显示原因。以下断言外，增加损坏 JSON、错误版本、非法路径、重复字段、非法目标名、请求截断和错误退出码用例。

```python
self.assertEqual(preview.stdout, live.stdout)
self.assertEqual(preview.files_after, preview.files_before)
self.assertEqual(stale.stdout.strip(), "v1|fallback||")
self.assertNotEqual(wrong_run.returncode, 0)
self.assertFalse(failed.report_exists)
```

- [x] 运行 `& $py -B $test -k DecisionProtocol`，确认协议尚未交付。
- [x] 在 `Main.cpp` 的未知命令分支前调用 `pg::build::affected::RunAffectedTests(std::span<const std::filesystem::path> args) -> int`，参数从子命令之后开始。严格解析 stdin 与参数，只消费同源、同图、同配置且匹配请求的发布。正式执行缺少必需的分析器或读到不一致元数据时报错；分析输入合法但无法证明影响范围时回退。对每个领域输出至少一条选择理由，fast 有限传播时明确提示。正式 JSON 先写临时文件再替换。控制行和 JSON 从同一决定序列化，路径及理由不得拼到可执行命令中。
- [x] 预览校验配置输入、规则、模块声明、目录成员、生成标识、宿主工具与源码版本。只要无法证明有效即回退，禁止写入查询、刷新工具或借用其他平台图。缺工具、缺图和显式 Fresh 由脚本直接预览整层；无图时手选仅标为未验证。可用工具执行失败仍报错。
- [x] 在隔离仓库写入一个稳定目标新增源文件和一次移动的两个提交，比较 Git 输出与任务 4 手工期望。更新工具，复跑 `& $py -B $test -k DecisionProtocol`，验证对旧回复、新旧混合、有效预览后修改输入再正式执行、常规增量配置的结果。提交 `feat: 输出可解释的测试选择并验证预览图时效`。


### Task 6　接入桌面脚本并验证从配置到发现的隔离

**文件**　修改 `Scripts/build.ps1`、`Scripts/build.sh`、任务 1 的两个 Git 辅助脚本、`Tests/Scripts/BuildScriptsTests.cmake`、`Tests/Scripts/AffectedTests.py` 和 Graph 夹具。沿用 `cmake/Testing/TestSelection.cmake` 与 `ConfigureDiscoveredTests.cmake.in` 的发现隔离。

**接口**　PowerShell `-Affected [-Base <ref>]`，Bash `--affected [--base <ref>]`。`-Area/--area` 追加手选，原 `-DryRun/--dry-run` 可组合。内部一次正式请求用唯一 runId 和 `<graph>/Affected/<runId>.json` 向报告阶段交接，退出时只清理本次临时决定。

- [x] 编写 `ScriptSelection`。用同一临时仓库和替身记录参数数组及阶段次序，Windows 替身避免 cmd 解析正则中的管道符。保留无新参数的现有回归。给无关目标注入一条会失败的构建命令，再单独准备一个发现时失败的陈旧程序。

```python
self.assertEqual(no_changes.calls, [])
self.assertEqual(docs_only.exit_code, 0)
self.assertEqual(real.calls, ["configure", "analyze", "build", "ctest"])
self.assertEqual(real.selected_cases, manual.selected_cases)
self.assertEqual(fallback.selected_cases, entire_tier.selected_cases)
self.assertEqual(invalid_base.configure_count, 0)
self.assertEqual(ctest_failure.exit_code, 37)
```

- [x] 执行 `& $py -B $test -k ScriptSelection`，确认旧 CLI 拒绝合法新参数。增加非法组合、重复 Base、未识别选项、手动空领域、无变更但有手选、未知变更加手选、无工具 DryRun、纯文档和代码混合、配置失败、分析进程失败与输出污染用例。
- [x] 在原生参数校验后、任何配置和工具引导前执行预检。仅无有效变化且无手选才返回 skip。正式执行用任务 2 的 runId 完成一次配置，再复读快照，校验分支、HEAD、基线和变更记录。任一改变立即中止；预览不做正式配置。验证手选不会被跳过或回退掩盖。
- [x] 从测试根固定宿主路径调用任务 5 的程序，禁止从仓库输入执行任意工具路径。仅接受有效控制行、状态、请求标识和与三列目录一致的目标。selected 复用原有按 Area 路径，fallback 清除局部限制，仍用同层 build/test preset。测试子进程结束后恢复环境，保持原始失败码。手选且无自动命中也须保留本次来源。仅 Affected 模式加载新增辅助脚本，其他模式不读取 Git。
- [x] 用真实小图验证无关构建命令和发现程序均未运行，嵌套 CTest 不继承选择。正式注册在任务 7 完成。复跑 `ScriptSelection` 和 `ctest --preset windows-precommit -R '^LocalBuildScripts$' --no-tests=error`。提交 `feat: 接入桌面受影响测试的构建与执行`。

### Task 7　报告、正式回归和三平台验收

**文件**　`Scripts/test-performance.py`、`Tests/Scripts/TestPerformance.py`、`Scripts/build.ps1`、`Scripts/build.sh`、`Tests/CMakeLists.txt`、`Tests/Scripts/AffectedTests.py`、`Scripts/README.md`、`Tests/README.md`、`wiki/foundation/testing.md`。

**接口**　`test-performance.py [--selection <决定文件>]`。保留原有 `scope`、`wall_seconds`、`delta_seconds`、JUnit 和路径；有选择输入时新增 `selection` 对象。分析命令耗时不计入原三阶段总计，文档明确说明。沿用原有可比条件，切勿用跳过或失败冒充成功。

- [x] 先扩展性能报告测试和正式注册。在 `Tests/CMakeLists.txt` 以 `pangu_register_test` 注册 `AffectedSelection`，`area.toolchain`、integration、precommit、requires.subprocess，使用已发现的 Python 与本图宿主路径。给驱动设置 `PANGU_AFFECTED_TEST_TOOL` 和 `PANGU_AFFECTED_TEST_ROOT`，后者为用例独立目录。只在临时 Git 和独立夹具根内运行集成测试，不在父测试根递归配置。
- [x] 使用以下条件验证报告。运行 `& $py -B Tests/Scripts/TestPerformance.py Scripts/test-performance.py $graph`，确认新断言先失败。

```python
self.assertEqual(result["selection"]["mode"], "selected")
self.assertEqual(result["selection"]["baseOid"], base)
self.assertEqual(result["scope"]["areas"], ["core", "reader"])
self.assertTrue(result["selection"]["reasons"])
self.assertEqual(skipped.report_bytes, previous.report_bytes)
```

- [x] 在 `summarize(args)` 校验报告来源和执行范围。新入口传入唯一决定文件，整层回退保留空的手动筛选语义，选择原因独立记录。无参数命令输出维持原格式。验证不同比较范围、报告缺失或损坏、退出 37 和实际跳过。
- [x] 正式分工：`AffectedSelection` 运行 Python 测试驱动的 Git、图发布、协议与 CLI 集成用例，真实工具来自本轮宿主。`BuildTools.PanguBuildTool.Affected` 在独立工具图跑内部模型与选择用例。`LocalBuildScripts` 保留现有脚本替身与性能报告用例。按上述职责避免重复调度，正式用例不依赖本地探针或开发者环境变量。
- [x] 在三个宿主分别执行下节验收并记录实际测试数量、命令、构建目标、结果、耗时与未覆盖风险。更新三份说明，记录默认基线和 Base 差异、无变化、fallback、DryRun、手选并集、受限传播以及规则维护。提交 `feat: 记录受影响测试选择依据并完成桌面回归`。

## 验收命令和收尾

在仓库规定的宿主源码根执行。Windows 用 `powershell.exe -NoProfile -ExecutionPolicy Bypass -File Scripts/build.ps1` 代替受执行策略限制的直接调用。Linux 入口为 `ssh -o BatchMode=yes moozen-ubuntu` 下的 `/home/moozen/WindowsGit/PanguEngine`，macOS 为 `ssh -o BatchMode=yes moozen-macos` 下的 `/Users/moozen/WindowsGit/PanguEngine`。共享源码上的变更验证逐平台串行。

```powershell
.\Scripts\build.ps1 precommit -Area toolchain,build
.\Scripts\build.ps1 fast
.\Scripts\build.ps1 fast -Affected -DryRun
.\Scripts\build.ps1 fast -Affected
.\Scripts\build.ps1 fast -Affected -Area log
.\Scripts\build.ps1 precommit -Affected -Base b00689a2
```

```bash
bash Scripts/build.sh precommit --area toolchain,build
bash Scripts/build.sh fast
bash Scripts/build.sh fast --affected --dry-run
bash Scripts/build.sh fast --affected
bash Scripts/build.sh fast --affected --area log
bash Scripts/build.sh precommit --affected --base b00689a2
```

- [x] 已提交且工作树干净时，fast 自动选择应跳过，附加 log 时执行 log。显式基线包含本分支通用脚本及配置变化，必须回退完整 precommit。与同树 `ctest --preset <平台>-precommit -N` 名单核对，不能只比较数量。
- [x] 单领域与多领域实测在干净工作树上，先核实文件归属。用受控的未提交注释改动 `Source/Runtime/Log/Private/LogFormat.cpp`，执行 fast 自动、同一范围手动，再以自动加 `scene-graph` 和相应手动并集对照。保存实际构建目标及报告用例名。仅在文件仍为本轮所写内容时恢复原字节。若有用户变更，改用同一挂载仓库的隔离测试夹具并记录差异。严禁批量恢复工作树。
- [x] `git diff --check` 与 `git status --short --branch` 核对。保留计划勾选状态、关键提交、验证结论、失败项及遗留问题；评审和验收通过且无任务依赖后清理本计划的临时目录。遵守已测 Git tree 的结果复用约定。

## 执行记录

2027-01-02 在 `feat/affected-tests` 完成七项实施和逐项评审。对应提交如下。

| 任务 | 实施与修复 |
| --- | --- |
| Git 快照 | `211be7f6`、`2c76f422` |
| 配置发布 | `30c17aad`、`6a4a895e`、`50936fa4` |
| 反向图 | `444610f5`、`6894756f` |
| 选择规则 | `1dc93a04`、`4b5fd993` |
| 分析与预览 | `3b3526a2`、`b3daa7ab`、`4f9bc013` |
| CLI 和发现隔离 | `8324a933`、`407549bc` |
| 性能报告、回归和独占发布 | `f26ec8c0`、`81a0ea8f`、`77a81e12` |

### 桌面验收

按上节命令串行执行。指定 precommit 构建 `PanguTestsPrecommitAreaToolchain` 和 `PanguTestsPrecommitAreaBuild`。显式基线 `b00689a2` 触发整层预设，JUnit 用例名与同树 `ctest --preset <平台>-precommit -N` 逐项一致。干净树上预览和自动执行均跳过，JSON 与 JUnit 未变，手选 log 均通过 56 项。

| 宿主 | 指定 precommit | 普通 fast | 整层回退首轮 | 复验 |
| --- | --- | --- | --- | --- |
| Windows | 24/24 | 665/665 | 981/983 | `77a81e12` 串行 983/983，838.62 秒 |
| Ubuntu | 24/24 | 656/656 | `81a0ea8f` 967/967，CTest 208.719 秒 | `77a81e12` 复验 toolchain 5/5、log 56/56 |
| macOS | 修复前 23/24，修复后失败项通过 | 重建后 648 通过、1 跳过 | 909 通过、12 失败、1 跳过 | `77a81e12` 四并发 921 通过、1 跳过，539.90 秒 |

对 LogFormat.cpp 加注释后，单领域均执行 `PanguTestsFastAreaLog`，双领域再加 `PanguTestsFastAreaSceneGraph`，自动与手动目标和名单相同，原文件已按字节恢复。下表为配置、构建、CTest 三阶段合计秒数，顺序为自动 / 手动，不含 Git 及分析。自动选择有额外开销。

| 宿主 | log 56 项 | log 和 scene-graph 108 项 |
| --- | --- | --- |
| Windows | 27.550 / 12.466 | 43.615 / 14.949 |
| Ubuntu | 57.159 / 10.822 | 56.496 / 11.385 |
| macOS | 45.331 / 21.683 | 39.325 / 23.628 |

### 首轮失败及限制

- Windows 原并发及 `--parallel 4` 均有 LogInitializationFailures、LogRuntimeNoAllocation 子进程超时，退出 8。定向 2/2，同树 `ctest --preset windows-precommit --parallel 1` 全部通过，无自动重试。AffectedSelection 并发实测 329.645 秒，仅此项超时调至 600 秒，保留 300 秒阶段预算提醒。冷配置和发布实测最高 239.912 秒，需跟踪数千项输入的散列成本。
- Mac 共享检出的 Taskflow、TheForge 使用进程级 `includeIf.gitdir` 对这两个子模块启用 `core.autocrlf=true`，未修改持久配置。共享盘 Git 预览和跳过分别耗时 368.061、49.742 秒。首次 AffectedSelection 因独占创建失败，改用 wbx 后通过。普通 fast 首次发现旧 PanguAssetHostTests 引用已移除符号，整层构建重链后恢复。
- Mac 首轮 Asset 与 EditorStage 失败与旧夹具目录有关，观察到 APFS 保留旧文件名大小写。核对所有者后备份至 `~/PanguEngineBuild/macOS/Tests/Task7PreviousCaseArtifacts`，正式重建后 12/12。第二轮整层仅 FailedStartRetainsCauseWhileLogDrains 失败，定向通过，最终 `ctest --preset macos-precommit --parallel 4` 无重试成功。MetalOverlayGpu.PartialAtlasReadback 因无 Metal 设备跳过。
- 各次失败保留非零退出。未执行 full 或移动端。规则未能证明删除侧归属、跨图消费者或全局构建变化时仍回退整层。C++ 改动执行 clang-format 和对应工具编译数据库的 clang-tidy。

### 终审修复与定向复验

- `a53b9151` 补齐平台宏扫描与独立宿主编译的跨图关联。只有已有测试归属的路径可获得补充命中。终端展示按领域和层级去重的排除摘要。失效图预览提示手选尚未验证。决定协议按原始分支字节校验，跳过回归验证 JSON 和 JUnit 均保留。
- Windows 正式 CMake 预设重新发布后，真实图 CLI 的九条断言全部通过。Log 的 fast 保留单领域，precommit 新增 toolchain。ECS 和 Input 的共享实现、对应头文件和 Foundation 公开头文件均命中 build。两条未知路径继续整层回退。定向 GoogleTest 15/15，Python 通过 3 项、跳过 1 项 POSIX FIFO 用例。clang-format、clang-tidy 和提交差异检查通过。
- Windows 预设的 AffectedSelection、PlatformMacroUsage 与独立宿主 Affected CTest 3/3。Ubuntu 在本地构建根重编两个宿主相关目标，GoogleTest 15/15、定向 Python 4/4，包含 POSIX FIFO。
- macOS 复用 APFS 本机构建根，两个宿主相关目标重编通过，GoogleTest 15/15、定向 Python 4/4，包含 POSIX FIFO。三平台本轮均执行定向复验。完整层级、移动端与实窗未重跑，图输入散列性能保留为已知问题。
- 复审核对发现性能报告回归的旧决定样例缺 branchHex，首个带选择信息的报告被协议拒绝。同步样例后，Windows、Ubuntu、macOS 的 TestPerformance.py 定向复跑均通过，Windows precommit 的 LocalBuildScripts 1/1。
