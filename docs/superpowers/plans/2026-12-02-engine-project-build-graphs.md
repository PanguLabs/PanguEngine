# Engine 产物复用与独立 Project 构建图实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让开发者通过 CMake 命令行独立配置和构建任一项目，复用匹配的引擎产物，并从正式产物路径移除 `Native` 和 `External-<标识>`。

**Architecture:** 每个 Engine 配置根拥有一张生产图，每个项目配置根拥有一张消费图。配置时导出目标及使用要求，构建时先刷新生产者，再由 Ninja 判断项目需要执行的动作。路径与构建请求语义放在宿主工具，CMake 保留真实编译、链接和部署依赖。

**Tech Stack:** C++23、Clang、CMake 4.0+、单配置 Ninja、CTest、PowerShell/Bash、Android Gradle/Prefab。

**Spec:** [Engine 产物复用与独立 Project 构建图](../specs/2026-12-02-engine-project-build-graphs-design.md)。计划基线为 `feat/engine-project-build-graphs` 的 `0ebd694`。实施与验收已完成，执行记录见文末。

## Global Constraints

- 正式布局为平台根下的 `<Game|Editor>/<Modular|Monolithic>/<配置>/`。Windows、Android 用 NTFS，Linux 用 ext4，macOS、iOS 用 APFS；继续校验真实源码所有者、架构、工具链与 SDK。产物名称保持跨平台一致。
- 内置项目使用所在 checkout。外部项目严格校验 `Engine.commit`。公共 ABI 配置冲突在编译项目源码前报告设置名、引擎值、项目值，禁止派生项目专用引擎。
- 根默认只构建 Engine 及启用的引擎侧目标；项目按路径选择，无需登记。Editor 支持 Modular，Game 延续各平台已有模式。脚本继续只接受适用的 `<名称>ForEditor`、`<名称>ForGame`、`<名称>DeployGame`。
- CMake 构建树导出保留公共编译要求、生成头、静态链接闭包与运行文件。仅真实 Runtime Module 使用 `Pangu::`。保留旧源码嵌入接口、独立树的测试所有权和原有源码插件发现契约。
- 每个平台使用根 preset 和规定宿主。新增或修改的 CMakeLists 使用 `cmake_minimum_required(VERSION 4.0)`。修改 C++ 前读 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md)，对改动文件用仓库 clang-format 和实际目标编译数据库做 clang-tidy。

## Review Focus

1. 旧 Monolithic 缓存恰好占据新正式路径，或同名项目来自另一 checkout。脚本预检应保全缓存和产品对象；直接重配须按 CMake 的缓存写入语义验收。由任务 1 验证。
2. A 使用的引擎插件与 B 不同，B 的机器还缺少未启用插件的 SDK。B 应能独立配置，回到 A 时其接口和生成头仍有效。由任务 2 验证。
3. 项目 target 通过传递接口或按配置展开的定义覆盖引擎 ABI；仅比较顶层缓存会漏检。由任务 3 验证。
4. 首次 CMake 配置时库尚不存在，第二次只改引擎实现；以及项目重建与另一项目部署同时发生。两次构建都应使用正确产物。由任务 4、5 验证。
5. Android 的 CLI 与 Gradle 看似同为 ARM64，实际原生配置或 Swappy 输入不同。保留两条有效链路，只对相容目标计复用。由任务 7 验证。

---

## 文件分工与执行顺序

| 位置 | 责任与切入点 |
| --- | --- |
| `BuildTools/PanguBuildTool/Private/BuildLayout.{h,cpp}`、`Main.cpp`、`cmake/PanguBuildLayout.cmake` | 扩展现有 `layout` 和真实路径校验，统一正式配置根。 |
| `CMakeLists.txt`、`cmake/PanguProjects.cmake`、`PanguSharedHost.cmake`、`SharedHostConfig.cmake.in`、`PanguImportSharedHost.cmake`（后三者位于 `cmake/`） | 分离引擎宿主与项目发现，复用已有 CMake build-tree export，提供静态与动态消费接口。 |
| `cmake/FindPanguEngine.cmake`、`Templates/PanguProject/CMakeLists.txt`、`cmake/PanguProject/CMakeLists.txt`、`cmake/BuildDesktopProject.cmake` | 区分正式消费和既有源码嵌入；项目自定义目标与脚本共用同一 CMake 消费入口。 |
| `Source/Runtime/ProjectHost/CMakeLists.txt`、`cmake/PanguProjectRun.cmake`、`cmake/DeployProjectGame.cmake.in` | 运行清单定位、静态宿主链接与可搬移 Game 部署。 |
| `Templates/Android/app/build.gradle.kts`、`Source/ThirdParty/TheForge/Android.cmake`、`cmake/Platform/{Android,iOS}/CMakePresets.json` | 移动消费图、应用壳、受控第三方依赖与宿主侧验收。 |
| `Tests/BuildSystem/ProjectIntegration/`、`Tests/BuildSystem/PluginIntegration/CMakeLists.txt`、`Tests/Scripts/BuildScriptsTests.cmake` | 优先扩展既有用例。在实际注册处登记独立的新场景，沿用短夹具路径、CTest 分类、锁与宿主条件。 |

任务按 1 → 8 执行。先用隔离夹具接通生产图和消费图。任务 7 在正式移动验收前切换 Android、iOS 的 preset 和脚本选树；任务 8 再切换桌面默认入口，检查五平台结果。

下文 `ctest --preset windows -R …` 均在仓库根运行，先 `cmake --preset windows` 并准备对应测试所依赖的目标。正则是完整 CTest 名；每次加 `--output-on-failure --no-tests=error`。红灯须命中列出的行为断言，缺工具、未注册测试或夹具配置错误应先修正。命令中的断言使用现有 `ProjectTestHelpers.cmake`，变量由真实子进程输出或实际文件取得。

### 任务 1 · 确立配置根和迁移边界

**文件与接口。** 修改 `BuildTools/PanguBuildTool/Private/BuildLayout.{h,cpp}`、`Main.cpp`、`cmake/PanguBuildLayout.cmake`、`Tests/BuildSystem/ProjectIntegration/ProjectLayoutTests.cmake`。新增纯路径计算接口 `PanguBuildTool config-root --platform-root <绝对路径> --kind <用途> --mode <链接模式> --config <配置>`，成功输出单行规范路径，失败返回非零；与既有 `layout` 共用输入校验。新增 CMake 接口 `pangu_claim_config_root(ROOT … ROLE Engine|Project SOURCE …)`，成功认领或验证，冲突即报错。

- [x] 扩展 `ProjectIntegration.Layout`。保留路径后缀、含空格路径、重复认领和同名异源负例。针对旧 Monolithic 顶层做两份夹具：脚本预检拒绝后比较旧 cache 与产品对象哨兵的 SHA-256；裸 CMake 使用新 `-D` 参数重配，断言迁移诊断、失败退出及旧产品对象摘要不变，允许 cache 记录新参数。旧 `Native/` 只作为子目录存在时仍能创建新父配置树。
- [x] 运行 `ctest --preset windows -R '^ProjectIntegration\.Layout$'`，确认首先因缺少新路径接口或未拒绝旧缓存失败。
- [x] 实现配置根、源码所有者和布局版本标识；脚本对普通 configure 和 `--fresh` 都在启动 CMake 前检查。裸 CMake 对可识别的旧树在配置业务 target 前拒绝。用第三份一次性旧树验证 `--fresh` 会先移除旧 cache，并检查旧产品对象哨兵；迁移说明给出首次直接重配前备份、从空树配置的步骤。保留旧 `layout` 调用签名和独占嵌入树。
- [x] 重跑上述用例及 `ProjectIntegration.FindPackage`，分别核对脚本和裸 CMake 的保证，确认源码嵌入仍可工作。
- [x] 提交 `feat: 统一构建配置根与归属校验`。

### 任务 2 · 提供可独立配置的 Engine 生产图

**文件与接口。** 修改根 `CMakeLists.txt`、`cmake/PanguProjects.cmake`、`cmake/PanguSharedHost.cmake`、`cmake/SharedHostConfig.cmake.in`、`cmake/PanguPlugins.cmake`。拆出 `pangu_add_engine_host()`，从 `pangu_export_shared_host()` 抽出 `pangu_export_engine_targets()`。输入是当前 kind/mode/config、所需引擎插件 ID、模块及按公共头声明的 Meta 需求，输出基本契约 `Generated/Engine/Config.cmake`，以及按引擎插件身份保存的目标导出。测试用 `NativeTargetsTests.cmake`、`PluginEnableTests.cmake`、`SharedHostFixture.cmake`（均在 ProjectIntegration）。

- [x] 给 `ProjectIntegration.NativeTargets` 增加纯生产图场景，内置清单放置可验证“被读取”的无效内容，单独 configure/build Engine 应成功。断言 `_pangu_reject_test_text("${commands}" "OriginGame_")`，且导出能被空消费者读取。为 `ProjectIntegration.PluginEnable` 添加未启用插件 CMake 要求缺失 SDK 的场景；依次请求 A、B、A 并验证 A 的导出目标和生成头仍可用。
- 开发期基线要求。运行 `ctest --preset windows -R '^ProjectIntegration\.(NativeTargets|PluginEnable)$'`，确认旧根配置读取清单或切换请求覆盖接口。
- [x] 将通用宿主、Runtime、第三方及宿主工具从业务清单枚举中拆出。Modular 导出通用宿主；Monolithic 基础导出仅含可共享目标。让 CMake 在 configure/generate 时生成 build-tree imports，晚于此阶段才构建实际库。普通根构建使用空项目选择。
- [x] 复用已有插件发现与目标/文件映射。每次请求只执行所需插件的 CMake；按依赖拓扑导入基础与插件导出集，每个真实 target 归一个导出集。保存有效接口时不覆写无关插件的文件。仅在当前请求中使用已验证的导出，保留 `modules=[]` 的传递辅助库，失效请求不得发布成功记录。Engine 侧不保存外部项目列表或路径。
- [x] 在 `cmake/PanguMeta.cmake` 和导出契约中区分已登记的公共头与已生成的能力。生产者接收 `metaRequests` 数组，每项为 `{owner, header, emit}`：`owner` 是可导出的真实 Module 身份，`header` 是其登记的模块相对路径，`emit` 取 `typed_access`、`description` 或 `both`。`check` 仍是合法的所有者登记模式。在配置根内保存按引擎所有者和头区分的已发布能力，不保存消费项目身份。重新配置时按当前登记复核能力，移除已删除或改为私有的头；有效请求按同一配置逐头取并集。只为发生变化的所有者更新生成规则及导出，未知或私有头的失败请求不得改写已发布状态。
- [x] 重跑两项测试，含“未选中的模块无法编译”夹具仍通过。
- [x] 提交 `feat: 独立导出引擎目标与按需插件`。

### 任务 3 · 校验消费环境并支持空树配置

**文件与接口。** 修改 `cmake/PanguImportSharedHost.cmake`、`cmake/PanguSharedHost.cmake`、`cmake/SharedHostConfig.cmake.in`、`cmake/FindPanguEngine.cmake`、`Templates/PanguProject/CMakeLists.txt`。新增 `cmake/PanguProjectConsumer.cmake` 中的 `pangu_configure_project_consumer(MANIFEST … ENGINE_ROOT … ENGINE_BUILD …)`，以及 `cmake/ProjectConsumer/CMakeLists.txt` 供只有清单的项目使用。测试扩展 `SharedHostFixture.cmake`、`EngineRevisionTests.cmake`，新增 `ConsumerConfigureTests.cmake` 并注册 `ProjectIntegration.ConsumerConfigure`。 Meta 接线同时涉及 `cmake/PanguMeta.cmake`、`Tests/BuildSystem/PanguMeta/Fixtures/Consumer/CMakeLists.txt`；复用其“先消费、后登记”的断言。

- [x] 分别从空构建目录按规格的两个 `cmake -S … -B …` 入口配置带顶层的外部项目和只有清单的内置项目。检查再次配置无需重传 Engine 路径，`cmake --build <project-build> --target help` 可列出所选项目的 `ForEditor`；断言该操作后 Engine 没有 Runtime 库或宿主可执行文件。内部项目删除版本锁仍通过；外部缺失、短 SHA 或错 SHA 均失败。独立负例设置 `PANGU_ENABLE_ASSERTS` 冲突和通过接口目标在 Release 覆写受管 ABI 定义，断言诊断包含键及双方值，且项目源码零编译。
- 开发期基线要求。运行 `ctest --preset windows -R '^ProjectIntegration\.(ConsumerConfigure|EngineRevision|FindPackage)$'`，确认冷配置或具名诊断断言失败。
- [x] 实现消费者配置：识别真实目录归属、校验外部版本锁、配置任务 2 生产者、导入目标并建立项目图。配置期只准备宿主工具、目标声明及当时必需的生成输入。将 CMake 模板改为正式消费入口；有正式顶层的项目在未显式传清单时使用其源码根的 `Project.toml`；公共顶层接收 `-DPANGU_PROJECT_MANIFEST=<绝对路径>`。两者在 `-B` 对应的 cache 中保存显式选定的 `PANGU_ENGINE_SOURCE_DIR`，随后 `cmake --build` 复用该选择。现有显式源码嵌入 `find_package(PanguEngine)` / `pangu_initialize()` 仍只写独占树，禁止指向正式 Engine 根。
- [x] 首次冷配置先取得生产者的头登记目录。消费者在项目自定义声明收集完毕后汇总 `pangu_meta_consume`（含传递需求），先检查所有者、头的可见性与 `SCOPE`，再把需要补充的 `metaRequests` 送回生产者配置。为合法但尚未生成的模式建立依赖；在消费端最终生成图之前核对更新后的使用要求。单次外部 configure 即可结束此过程，配置期不编译 Runtime。保留旧接口对未知头、私有头的拒绝。
- [x] 扩展现有 `pangu_shared_host_environment(output)`，同时保留可比较的逐项记录。核对工具链、目标 ABI/SDK、运行库、模式和公共开关；项目声明完成后按配置检查受管宏和 ABI 选项，包括传递要求、生成器表达式及 target 私有覆写。涉及有效编译参数的判定在 generate 后、首条业务编译前查看已生成的目标编译命令；保留普通业务私有定义。哈希只用来快速识别一致，错误使用原字段。
- [x] 重跑上述测试。在 `ProjectIntegration.ConsumerConfigure` 加入跨图回归：引擎以 `EMIT check` 登记 `Public/Actor.h`，A 经传递接口请求 `typed_access`，B 请求 `description`；两者均应从冷树成功 configure。任务 4 接通执行入口后，再实际按 A→B→A 编译、链接和调用生成接口，检查最后一次没有丢失 A 的能力。保留 `PanguMetaRegistration` 的负例。
- [x] 提交 `feat: 支持独立项目冷配置与 ABI 差异诊断`。

### 任务 4 · 打通 CMake 项目目标与按项目脚本的增量构建

**文件与接口。** 修改 `cmake/BuildDesktopProject.cmake`、`cmake/PanguProjectConsumer.cmake`、`cmake/PanguBuildTool.cmake`、`BuildTools/PanguBuildTool/CMakeLists.txt`、`Templates/PanguProject/CMakeLists.txt`，新增宿主程序入口 `BuildTools/PanguBuildTool/Private/ProjectBuildLauncher.cpp`。复用 `cmake/PanguProject/CMakeLists.txt` 已有 `cmake/PanguProject/Project.cmake` 扩展点。测试扩展 `SharedEditorTests.cmake`、`SharedGameTests.cmake`、`SharedProjectFixture.cmake`。

- [x] 给两种 Modular 用途添加 `CompileDialogue` 夹具，写一个业务资源并作为正式目标依赖，既可单独构建又可随标准目标刷新。首次配置后直接执行 `cmake --build <project-build> --target X1GameForEditor`。用隔离的内置项目修改可观察的引擎实现，重建后验证宿主结果；外部项目成功构建后将 Engine checkout 从 A 切到 B，保持 `Engine.commit` 指向 A，不重配直接构建，须报期望/实际 SHA 且共享 Engine 无新增编译动作。恢复 A 后再验证脚本与原生 CMake 交替构建，以及公共头/生成头变更的重编。
- [x] 给 `ProjectIntegration.SharedEditor` 增加一次构建回归：先构建 A，让一个已启用插件的辅助库保持未构建；只改被 `include()` 的 `Project.cmake`，为 A 新增对该库的真实链接，维持清单和插件选择不变。只执行一次 `cmake --build`，检查引擎补建库、项目链接并可运行。再次调用必须为增量空操作。
- 开发期基线要求。运行 `ctest --preset windows -R '^ProjectIntegration\.(SharedEditor|SharedGame)$'`。红灯应落在缺失产物、陈旧宿主结果或自定义依赖上。
- [x] **计划采用的接线**：在正式消费图第一次初始化 Ninja 生成器前指定宿主侧 `PanguProjectBuildLauncher` 作为 `CMAKE_MAKE_PROGRAM`。该进程先用项目配置根中的稳定身份信息定位两张图并取锁，对外部项目校验 Git 锁，再按下一步再生成消费图、读取请求并更新 Engine，最后原样转发目标、参数、作业数和退出状态到真实 Ninja。真实 Ninja 的绝对路径独立记录；版本查询、`--target help`、工具探测、try_compile、纯查询及 dry-run 不触发产品构建。宿主工具独立用真实 Ninja 构建。在配置文件指定的正式入口初始化，禁止事后替换已有 cache 的生成工具或手改 build.ninja。
- [x] 在同一锁范围内用真实 Ninja 执行 `ninja -C <project-build> build.ninja`，让生成器处理 `CMakeLists.txt`、`include()`、toolchain、已登记的清单和 `CONFIGURE_DEPENDS` 等输入，仅更新图。成功后才读取本轮生成的 `Generated/EngineRequest.json`，字段为 `engineBuild`、`projectBuild`、`manifest`、`ninja`、`targets` 和任务 2 的 `metaRequests`；此时再查询目标的真实输入及传递辅助库。按请求配置、刷新生产者，若导出发生变化，重新检查消费图并读取更新的请求，直到导出与请求一致才执行项目目标。相同内容不重写；检测到请求循环或再生成失败时诊断并终止，不回退到旧请求。引擎库始终由生产图写入。
- [x] 重跑上述测试并校验 `Project.run.json` 定位、Game 部署的私有 DLL/Shader 和可搬移目录。使用构建详细输出核对普通 `cmake --build` 和按项目脚本均触发所需的 Engine 刷新。 执行任务 3 的 Meta A→B→A 验收，并运行 `ctest --preset windows -R '^PanguMeta(Registration|Incremental)$'`。区分升级 Meta 能力导致的必要重编与未变更 Runtime 的重复重编。
- [x] 提交 `feat: 统一 CMake 与脚本的项目增量构建`。

### 任务 5 · 清理范围、并发与失败恢复

**文件与接口。** 修改任务 4 的启动程序、`cmake/BuildDesktopProject.cmake` 和消费者配置；新增 `Tests/BuildSystem/ProjectIntegration/ProjectBuildOwnershipTests.cmake` 与 CTest `ProjectIntegration.BuildOwnership`。复用由配置根定位的锁，Engine 侧显式入口和 Project 侧入口遵循同种协调协议。

- [x] 用两个独立进程构建 A、B，使用有超时的测试屏障确认同配置部署读取期间写方等待，不同配置允许同时进入。实际执行 `--target clean` 和 `--clean-first --target <A>ForGame`，对比 Engine 与 B 的动作记录、产物摘要以及 B 的启动结果。再让 Project 首次补建和独立的根 `cmake --build` 同时启动，要求二者在测试超时前结束。故意失败一次并重试，断言可重新取得锁且未消费半成品。
- 开发期基线要求。运行 `ctest --preset windows -R '^ProjectIntegration\.BuildOwnership$'`，确认至少并发或 Clean 断言能捕获旧行为。
- [x] 统一锁顺序为 Engine 配置根 → Project 配置根。持锁到真实 Ninja 退出，涵盖链接和部署；配置、清理和显式 Engine 刷新同样保护其写入根。在正式 Engine preset 的生成工具入口也接入同一把锁，避免同时执行根 preset 绕过消费侧协调。已持有 Engine 锁的 Project 协调进程调用记录的真实 Engine Ninja 完成刷新，不能经 `cmake --build <engine-root>` 再进入取同一把锁的 launcher；所需配置与再生成也必须有明确的锁所有者。纯 Project Clean 只处理项目产物；项目运行清单、部署副本与声明的项目生成物纳入项目清理，Engine 导入文件永远不列入项目 clean 清单。配置查询以及持锁进程自身触发的 CMake 自动再生成须避免递归加锁；失败退出和取消均交还锁。
- [x] 重跑上述测试，并用 `ProjectIntegration.SharedGame` 验证 B 可独立搬移运行。
- [x] 提交 `fix: 隔离项目清理并协调共享引擎写入`。

### 任务 6 · 桌面 Game Monolithic 复用与项目部署

**文件与接口。** 修改 `cmake/PanguMeta.cmake`、`cmake/PanguProject/CMakeLists.txt`、`cmake/PanguProjects.cmake`、`cmake/PanguApplication.cmake`、`cmake/PanguSharedHost.cmake`、`cmake/PanguProjectRun.cmake`、`cmake/DeployProjectGame.cmake.in`。消费任务 2 的引擎静态 target、Meta binding 和生成头，输出项目专属静态 Catalog、项目名可执行文件与 `Deploy/`。扩展 `ExternalSwitchTests.cmake`、`ProjectDeploymentTests.cmake`。 将新 A/B/A 用例独立注册为 `ProjectIntegration.MonolithicReuse`，新增 `Tests/BuildSystem/ProjectIntegration/MonolithicReuseTests.cmake`，沿用隔离 Git 夹具。

- [x] 在一次隔离测试中以同配置依次构建内部 A、外部 B、再回 A。B 额外请求一个引擎插件及传递辅助库。比较生产图 `.ninja_log` 新增输出与两个消费图的命令：相交的引擎对象、静态归档新增动作数等于 0，B 的额外目标被补建。执行两个游戏验证注册身份与各自 Catalog，移走 B 后再运行 A。仅凭文件时间相同不算通过。
- 开发期基线要求。开发期运行 `ctest --preset windows -R '^ProjectIntegration\.MonolithicReuse$'`，Engine 与两项目均使用夹具创建的干净 Git checkout 且保持严格校验；红灯应来自重复归档。保留 `ExternalSwitch` 当前针对正式 checkout 的成功断言。
- [x] 在 Monolithic 消费侧传递完整链接闭包、导入的 Meta 使用目标、静态注册引用、平台链接选项，保留 Windows 模块归档与 EXE 导入库的隔离。在项目图调用已有 linked host 和目录部署函数；按所选项目生成 Catalog 与资源，禁止收进另一项目模块。更新 Modular 开发宿主的 `PG_PROJECT_LAYOUT` 和部署清单查找，使切换后的根与任务 1 一致。
- [x] 在隔离夹具重跑 `ProjectIntegration.MonolithicReuse`。通过后先提交实现和测试：`feat: 复用单体引擎归档并独立链接项目`。
- [x] 固定该干净 SHA、保持 `PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF`，再执行 `ctest --preset windows -R '^ProjectIntegration\.(ExternalSwitch|Deployment|EditorActivation|GameEntry)$'`。确认真实 checkout 通过严格锁并能搬移启动；正式用例修复后在新的干净 SHA 上重验。

### 任务 7 · Android 与 iOS 消费图、应用壳与最终链接

**文件与接口。** 修改 `Templates/Android/app/build.gradle.kts`、`Source/ThirdParty/TheForge/Android.cmake`、`cmake/PanguProject/CMakeLists.txt`、`Source/Runtime/ProjectHost/CMakeLists.txt`、`Tests/BuildSystem/ProjectIntegration/AndroidPackageTests.cmake` 和 `CrossCompileTests.cmake`。保留 Gradle 的 `panguProject`、`panguLinkMode`、`panguSwappyAar`、`PanguPackagedGame` 与无项目时的 `PanguNativeActivityCheck`；两种移动平台均使用本机宿主工具。 此任务同时修改 `cmake/Platform/{Android,iOS}/CMakePresets.json`、`Scripts/build.ps1`、`Scripts/build.sh` 的移动分支和 `Tests/Scripts/BuildScriptsTests.cmake`。

- [x] 替换 AndroidPackage 中“根 PanguGame 包含三个游戏”的旧断言。新断言覆盖根图零业务模块、按路径选择内外部项目、不同项目 APK 的业务库/资源隔离和两种链接模式。匹配原生配置后比较 CLI/AGP 的 NDK、API、ABI、STL、编译命令和 Swappy 实际归档摘要；不同输入的链接结果不得报告为复用。
- 开发期基线要求。运行 `ctest --preset windows -R '^ProjectIntegration\.AndroidPackage$'`，确认旧项目专属 Engine 缓存或根图的业务依赖触发红灯。
- [x] 为 iOS 的 `CrossCompileTests.cmake` 增加同配置下两个独立项目的最终链接输入检查。
- [x] 在运行正式移动矩阵前切换移动 preset 和脚本。由任务 1 计算 `<平台根>/Game/<链接模式>/<原生配置>`；configure 向平台 preset 显式传 `-B <根>`，build 一律 `cmake --build <同一根>`，`mobile-link` 的后续链接检查使用对应 Release 根。以 `LocalBuildScripts` 的 dry-run 验证 Android/iOS × Modular/Monolithic × 原生 Debug/Release 的路径，避免用固定的 Monolithic/Release preset 覆盖其他配置。
- [x] 将 Gradle 选中项目的 CMake 顶层接入消费流程，保持 AGP staging、Prefab 解析、Shader 和 APK 属于应用侧，Engine 根移除 applicationId、项目名和 variant 人为分片。把实际原生 config 映射到 Engine 根。兼容的引擎目标共享；对 Swappy 优先把可推迟的静态链接选择保留在最终链接边。若头文件或链接输入已经影响某个引擎二进制，在同一生产图中只区分受影响的依赖目标及其下游产物，不能覆盖另一来源的已导出库。引擎侧所需的外部输入使用与内容对应的稳定宿主路径，禁止持久引用应用 staging。iOS 复用同一消费契约，由项目侧链接应用壳和 Catalog。
- [x] 正式验收前先提交移动端实现及夹具（`feat: 让移动项目复用引擎构建产物`），固定干净的 SHA，保持严格版本锁开启。
- [x] Android 在 Windows 仓库根目录用以下命令验证，检查实际 APK、Prefab 来源和原生库。macOS 真机在共享源码目录分别执行 `bash Scripts/build.sh mobile-link --platform ios --link-mode Modular` 与对应的 `Monolithic` 命令。继续用现有 Gradle 模板验证无项目的 NativeActivity 夹具；AGP 直接执行原生目标时也须经过依赖刷新及锁，并以实际 Gradle 调用验证。分别记录最终链接、打包和真机运行证据。经用户确认，本轮 macOS 和 iOS 以可用宿主上的编译通过为结项条件。

  ```powershell
  $projectPath = (Resolve-Path 'Projects/OriginGame').Path
  foreach ($linkMode in 'Modular', 'Monolithic') {
      .\Scripts\build.ps1 mobile-link -Platform android -LinkMode $linkMode
      if ($LASTEXITCODE -ne 0) { throw "mobile-link $linkMode" }
      .\Scripts\build.ps1 build -Platform android -Config Debug -LinkMode $linkMode
      if ($LASTEXITCODE -ne 0) { throw "CLI Debug $linkMode" }
      .\Templates\Android\gradlew.bat -p Templates/Android :app:assembleAgdkDebug "-PpanguProject=$projectPath" "-PpanguLinkMode=$linkMode"
      if ($LASTEXITCODE -ne 0) { throw "assembleAgdkDebug $linkMode" }
  }
  ```
- [x] `AndroidPackageTests.cmake` 分别从 CLI 的实际 `CMakeCache.txt` 及 AGP 消费图记录的 `PANGU_ENGINE_BUILD_ROOT` 解析生产根的真实路径，要求两者相同且等于 `Build/Android/Game/<模式>/Debug` 的规范路径；同时核对两侧实际原生配置和 ABI。记录同一根 `.ninja_log` 在 Gradle 前后的增量，仅把输入相容且无新增编译、归档的共同目标计入复用。Release `mobile-link` 的结果单列。在本任务已提交的干净 SHA 上重跑 `ctest --preset windows -R '^ProjectIntegration\.AndroidPackage$' --output-on-failure --no-tests=error`，使选树和 APK 断言都进入正式验收。

### 任务 8 · 切换正式入口、迁移文档与五平台验收

**文件与接口。** 修改三份桌面 `cmake/Platform/{Windows,Linux,macOS}/CMakePresets.json`、根 `CMakeLists.txt`、`Scripts/build.ps1`、`Scripts/build.sh`、`Tests/Scripts/BuildScriptsTests.cmake`、`Scripts/README.md`、`Tests/README.md`、`Tests/BuildSystem/README.md`、`wiki/foundation/build-system.md` 和相关 ADR。收敛旧 `cmake/SharedEditorProject/CMakeLists.txt`、`cmake/SharedGameProject/CMakeLists.txt`，保留必要的迁移诊断。

- [x] 给 `LocalBuildScripts` 的 dry-run、真实宿主启动、版本锁和过时缓存场景统一断言正式路径。检查两种脚本从其他工作目录接受目录和清单，及内置项目通过同一正式入口构建。运行 `ctest --preset windows -R '^(LocalBuildScripts|ProjectIntegration\.Layout)$'`，确认默认旧路径被检测。
- [x] 切换桌面正式 presets、开发宿主寻找清单的布局、脚本和模板；覆盖移动端旧 `PANGU_EXTERNAL_PROJECT` 入口的替代命令。核对三个现有 BuildRoot 清理脚本的预览与作用域。仅迁移正式路径引用，保留迁移用例、历史文档和 `NativeActivity` 等平台 API 标识。更新活跃 wiki 及 ADR 的替代范围，明确普通根构建的范围；CI 用清单逐一调用标准项目目标。确保既有测试或基准不再依赖根图中隐含的业务 target。
- [x] 提交切换后的实现、文档与测试（`feat: 切换正式构建入口`），固定干净的实现 SHA；正式矩阵期间保持源码、文档与 HEAD 稳定。
- [x] Windows 执行 `cmake --workflow --preset windows-full`。Ubuntu 在 `ssh -o BatchMode=yes moozen-ubuntu` 的 `/home/moozen/WindowsGit/PanguEngine` 执行 `cmake --workflow --preset linux-full`；Mac 在 `ssh -o BatchMode=yes moozen-macos` 的 `/Users/moozen/WindowsGit/PanguEngine` 执行 `cmake --workflow --preset macos-full`。在各桌面另外验证 Game Modular / Monolithic 的按项目构建与部署，启动与呈现按可用能力验收。Android/iOS 使用任务 7 的同 tree 证据；若切换默认入口改变实测链路，定向验证新入口。
- [x] 检查新树 `CMakeCache.txt`、`build.ninja`、运行清单、导出和部署内容；确认无旧图身份路径、跨宿主缓存或另一项目的绝对路径。按 [Tests 维护规范](../../../Tests/README.md) 在本计划回填宿主、配置、测试数量、失败或跳过、提交与遗留问题；归档必要结论后清理该计划的临时目录。基线未变且整合后的 tree 与已全量验证 tree 相同，按仓库规则复用结果。
- [x] 提交 `docs: 记录构建图迁移的跨平台验收结果`。

## 实施与验收记录

| 任务 | 关键提交 | 验收摘要 |
| --- | --- | --- |
| 1 · 配置根与迁移 | `c05354a…136939e` | Windows Layout、FindPackage 通过。脚本预检保留旧缓存和产品对象，裸 CMake 的迁移诊断保留旧对象。覆盖大小写别名和重解析目录。 |
| 2 · Engine 生产图 | `26ea0e5…8983ce3` | 严格 NativeTargets、PluginEnable 通过。空项目选择可独立建图，插件的传递辅助库和局部 SDK 使用要求保留，失败生成保留上次成功接口。 |
| 3 · 冷消费与 ABI | `309d0b9…464df0f` | ConsumerConfigure、EngineRevision、FindPackage 和 PanguMetaRegistration 通过。独立工程和纯清单入口可冷配置，检验实际 ABI、版本锁和嵌入树归属。 |
| 4 · 项目增量 | `9c403aa…e49e778` | SharedEditor、SharedGame 和 Meta 定向检查通过。直接 CMake 与脚本复用入口，验证新增真实链接边、版本锁、Ninja 参数和 A→B→A 的 Meta 能力。 |
| 5 · 清理与协调 | `a8f657f…cc486fd` | BuildOwnership 与 SharedGame 通过。验证 Engine→Project 锁顺序、只读查询、清理边界及失败后重试。Ubuntu 和 macOS 也完成 Editor 增量链接。 |
| 6 · Monolithic 与部署 | `0a87942…36552b2` | Windows 严格五项回归通过。A→B→A 共用的 90 个 Engine 对象和 10 个归档均无重复动作。桌面两种模式完成独立最终链接和搬移部署检查。 |
| 7 · 移动消费图 | `86e3005…ca05f2e` | AndroidPackage、LocalBuildScripts 和无项目 NativeActivity APK 通过。Android 与 iOS 均覆盖两项目和两种链接模式。iOS 检查 ARM64 Mach-O 及相对 RPATH。 |
| 8 · 正式入口与验收 | `86ffd9e`、`17b6b22`、定向补验、`9a02f6f` 与 `56f7d6e` | 正式脚本和 preset 对齐配置根，迁移测试、清理范围、实际产物和跨平台结果见下文。 |

### 平台验收

桌面全量配置为 Editor / Modular / Release，另按正式项目入口验证 Game 的两种链接模式。Windows 使用仓库的 NTFS BuildRoot，Ubuntu 和 macOS 在共享源码目录构建，产物分别留在 ext4 和 APFS。Ubuntu 与 macOS 的 Git 行尾策略只在测试进程中设置。外部项目使用严格版本锁。

经用户确认，macOS 与 iOS 缺少可用的物理验收设备，本轮以可用宿主上的编译通过为 Apple 结项条件。iOS 另外执行最终链接检查。签名、安装、设备运行和 Metal 呈现按单独的证据范围记录。

| 平台 | 配置和验收结果 |
| --- | --- |
| Windows | `windows-full` 在 `17b6b22` 通过 353 项，`PluginEnable` 在 `21f3c9a` 通过。累计 354 项通过。两种 Release Game 搬移后各呈现 120 帧，零跳帧、零失败。 |
| Ubuntu | `linux-full` 在 `17b6b22` 通过 344 项，`IncrementalBuild` 在 `d4577c4` 以 962.74 秒通过。累计 345 项通过。两种 Release Game 搬移后各呈现 120 帧。`8ecbbbe` 的两种 Debug 模式也在真机通过，各完成 120 次呈现请求。 |
| macOS | `17b6b22` 的全量完成 324/349 项。318 项通过，4 项失败或超时，2 项因 Metal 能力跳过。`b29b045` 补验通过 28 项，`EmbeddedEngine` 调整时限后在 `ab2f374` 以 1344.12 秒通过。累计 347 项通过、2 项跳过。两种 Release Game 搬移后加载并退出，包内依赖通过 `ProjectIntegration.Deployment` 验证。同一收尾修复提交 `9a02f6f` 按 macOS 正式 preset 重新编译并链接 `PanguEditor`。 |
| Android | `17b6b22` 的 AndroidPackage 集成测试通过。API 36 真机安装 `8ecbbbe` 的两种 AGDK Debug APK，安装包 SHA-256 一致，两代窗口的重建、SurfaceFlinger 呈现和像素采样均通过。 |
| iOS | `9a02f6f` 上的两种正式 `ios-arm64` Release `mobile-link` 均通过，实测 ECS、Runtime 和业务宿主最终链接，并核对架构与 Module Query。本轮不具备签名安装和设备运行条件。 |

iOS 的构建和最终链接使用 iPhoneOS 18.2 SDK。macOS 上因 Metal 能力跳过的用例为 `Renderer.DesktopFrame` 和 `ProjectIntegration.GameEntry`。

### 迁移检查与末轮评审

入口切换提交为 `86ffd9e`，主要跨平台回归修复为 `17b6b22`。三台桌面宿主的正式 Editor 图检查了 `CMakeCache.txt`、`build.ninja` 和编译数据库。图使用独立记录的真实 Ninja，编译与部署路径归属正确。清理脚本预览覆盖各自的 BuildRoot。旧正式根碰撞需要按迁移说明备份并从空根配置，显式源码嵌入继续使用独占根。

Android CLI 与 AGP 使用相同 Debug Engine 根时，Modular 共用 84 个对象和 3 个归档，Monolithic 共用 78 个对象和 9 个归档。共同对象和归档均无重复动作。Swappy 来源变化通过实际归档摘要和 APK ELF Build ID 核对，坏输入的拒绝和恢复经过 Gradle 实测。

独立末轮评审覆盖 `965bfb4..ab2f374`。提交 `9a02f6f` 修复两处可复现问题，分别为独立 Engine 插件选择被上次 Project 请求覆盖，以及 ABI 审核遗漏 Clang `-Wp,` 转发的受管宏。两项问题先通过隔离探针复现，再在修复版本通过。Windows 的 `AndroidPackage`、`SharedEditor`、`PluginEnable` 和 `ConsumerConfigure` 在 `9a02f6f` 通过。`PanguMetaProjectSwitch` 首轮发现共享 Meta 工具冷启动会推进依赖清单。`56f7d6e` 让夹具先准备宿主工具并确认 A 已进入无操作状态。正式 CTest（194.31 秒）和全新宿主缓存复验均通过。

保留两个已知边界。Catalog 翻译单元已验证参与编译，生成类型的直接访问由业务模块和插件夹具验证。TheForge 原有 Vulkan 交换链取图时序问题仍存在，`8ecbbbe` 按用户选择从编译配置关闭其 Vulkan 校验路径。Ubuntu 与 Android 的对应运行日志均报告 0 个实例层。

### 验收证据位置

- Windows 正式全量、定向测试及 Game 搬移日志位于 `Build/Windows/Editor/Modular/Release/Tests/Acceptance/EngineProjectBuildGraphs`。
- Ubuntu 全量和增量补验日志位于宿主的 `~/PanguEngineBuild/Linux/Tests`。正式 `Renderer.DesktopFrame` 也在原生 Wayland 上通过，报告 121 次呈现请求。
- macOS 的两轮定向 JUnit 与日志位于宿主的 `~/PanguEngineBuild/macOS/Tests/task8-macos-b29b045-retest.KVlU7opl` 和 `~/PanguEngineBuild/macOS/Tests/task8-macos-ab2f374-embedded.3qSHckbO`。最后的编译日志为 `~/PanguEngineBuild/macOS/Tests/task8-macos-9a02f6f-build.log`。
- Android 真机日志和截图位于 `Build/Android/Tests/DeviceSmoke/8ecbbbe-a27cbfc9/Observation`。
- iOS 两种模式的最终构建日志位于宿主的 `~/PanguEngineBuild/iOS/Tests/task8-ios-9a02f6f-mobile-link.FoMNoDT0`。
