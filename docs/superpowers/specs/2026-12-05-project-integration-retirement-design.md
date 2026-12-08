# ProjectIntegration 退出 Engine Full

状态为已实施。设计基线为 `b8f6e70`。三台桌面宿主的迁出、测试与评审记录见[实施计划](../plans/2026-12-05-project-integration-retirement.md)。

## 目标与范围

Windows、Linux、macOS 的 Engine Full 撤出全部现有 `ProjectIntegration.*` 注册及其专用准备工作。OriginGame 承接能用真实项目观测的行为，沿用 `cmake -P` 和项目平台构建根下的 `Tests/<专项名>/`。减少重复冷配置、编译和链接，也是本次迁移的验收目标。

当前有 17 项共同注册，Windows 另有 4 项，macOS 另有 3 项。去重后共 24 个注册名。基准清单来自 `Tests/BuildSystem/PluginIntegration/CMakeLists.txt`。已经迁出的 GameEntry（含 EditorActivation）、Deployment 和 AndroidPackage 是可复用入口。同目录的共享夹具和移动交叉编译脚本按调用关系维护，目录本身无需清空。

## 方案选择

- **A，按断言合并，用户已选。** 复用同一构建图及其产物，按行为保留正例、拒绝路径、平台特例和增量观测。由独立构建系统专项承接需要干净 checkout、故障注入或嵌入式项目的通用契约。
- **B，整脚本迁出。** 可以更快清空 Full 注册，原有冷构建和相互重叠的验证也会一起迁走。

## 接收入口

产品生命周期与 Editor 激活归 `GameEntry`，打包、搬移和加载归 `Deployment`。需要共享生产图才能证明的项目切换和增量行为，建议在 OriginGame 增设可单跑的 `BuildReuse` 桌面专项。共享宿主、真实外部模板、可变项目副本与独占 Engine 副本按断言需要准备。脚本能独立从空的测试单元目录启动。已有 AndroidPackage 和 Android/iOS 的 mobile-link 只为它们实际观测到的契约提供证据。

通用契约由 Engine 侧显式运行的构建系统专项接收，按包发现与版本锁、消费与布局、插件与宿主、测试归属、并发所有权等职责组织。沿用仓库 `cmake -P`、工具测试可执行程序及独立夹具的惯例，在 `Tests/BuildSystem/README.md` 给出每个入口、运行条件和固定工作目录。同一次专项内复用兼容构建图，保留本来就要求冷根、独立配置或源码可写的场景。职责分组和 `BuildReuse` 名称是设计建议，具体源文件拆分交给实施者。

## 逐项去向

以下列出每项的主要观测和接收位置。实施时逐条核对原脚本、被 include 的脚本及其执行的 C++/Python 断言；一行涉及多个接收位置时分别记录证据。

| 旧注册（省略 ProjectIntegration.） | 接收位置和必须证明的行为 |
| --- | --- |
| FindPackage | 通用包发现专项。保留必选/可选、无效来源、只发现时不初始化 Engine、嵌入根所有权冲突和拒绝后原图完好。 |
| Manifest | 宿主工具的清单测试或独立清单专项。覆盖自动发现、显式选择、默认值、身份冲突和错误路径；Linux 继续检查非法 UTF-8 路径及无部分输出。 |
| ExternalSwitch | BuildReuse 检查按实际清单枚举项目、共享 Editor 的 Ninja 动作、时间戳与编译数据库；Deployment 承接移包、独立启动和身份篡改拒绝；默认生产根与外部模板严格锁由消费/版本锁专项承接。 |
| NativeTargets | BuildReuse 检查所选项目与宿主目标、产物和模块隔离，保留新增/移除源码及切换显式清单后的图更新；导入目标和静态/动态接口交给消费专项。 |
| ProjectPlugins | 插件专项覆盖按项目和 Game/Editor 选择插件、目标依赖与静态 Catalog 内容；GameEntry 已有的激活检查可承接其中运行态断言。 |
| Layout | 通用布局专项。保留 CLI 归一化、正式与嵌入根归属、旧 cache/Native 子目录、`--fresh` 预检、默认 Kind、冲突后文件完整性。沿用各宿主的正式根规则。 |
| EngineRevision | 通用版本锁专项。保留错误修订、脏树、子模块、显式覆盖、外部兄弟项目严格校验，以及 Git 索引字节/状态的只读检查。 |
| ConsumerConfigure | 通用消费专项。保留冷配置不产出 Runtime 二进制、内外项目共享 Meta 能力、ABI/编译选项转发的正反例、拒绝先于业务对象生成及资源工具例外。 |
| Base | 嵌入消费专项。保留 MyGame 顶层所有权、Probe 实际构建运行、Project 测试默认可见性与关闭测试的行为；服务宿主断言与 HostModuleConsumption 对照合并。 |
| EmbeddedEngine | 与 Base 共用脚本的独立 Engine 阶段。保留显式启用 Engine 单测、实际发现/准备、未分类测试拒绝；正负例用独立配置根。 |
| PluginEnable | 插件专项覆盖显式消费、独立 Engine 选择与回切、未消费目标隔离、失败后的发布回滚、传递依赖、Meta 能力更新及旧能力清退。 |
| HostModuleConsumption | 宿主与插件专项。保留 Game/Editor 在两种链接模式下各自的候选集合与顺序、业务库导入边和未消费插件的构建隔离。 |
| EcsWorld | 独立 ECS 项目消费专项。用两个业务模块实际检查共享 World、类型绑定和所有者析构，再检查 Modular/Monolithic 的 flecs 依赖、宿主导入与 DLL 部署。 |
| SharedDeploy | Deployment 承接运行时缺失候选及重复部署；原生 Query 的生成与唯一导出、目标文件字节一致、PE/ELF/Mach-O 及未消费模块隔离保留在模块部署专项，直到 Deployment 能提供同等观测。 |
| IncrementalBuild | 产品侧的源码、插件、模式回切交给 BuildReuse；工具自身变化触发重建、禁用插件不会执行及被 include 的 PluginScale 大数量清单检查归通用专项。 |
| PluginTestOwnership | 测试归属专项。保留启停组合、注册清单、准备目标依赖与真实执行。Windows/Linux 保留原 All 阶段所涵盖的行为，macOS 保留 Base。 |
| PluginCollaboration | 插件协作专项，直接构建并运行 `MyGamePluginCollaborationTests` 的实际行为测试。可复用兼容的 Monolithic 插件图，独立调用也能准备夹具。 |
| MonolithicReuse（Windows） | BuildReuse 用隔离 Engine 和外部项目验证 OriginGame → X1Game → OriginGame。比较 Ninja 对象与归档动作、双方编译输入、独立 Catalog、顶层目标、链接库和可运行部署。 |
| SharedEditor（Windows） | GameEntry 承接已有激活正例；BuildReuse 承接共享编辑器、私有扩展、真正的 no-op、单文件与公开头失效范围；版本锁、启动器查询、失败重配和 Meta 工具升级的隔离归通用专项。 |
| SharedGame（Windows） | Deployment 承接搬移后实际画面及加载、模块和私有依赖闭包、包内项目隔离；BuildReuse 承接分别修改 C++ 与 Shader 后的编译/着色器隔离。 |
| BuildOwnership（Windows） | 独立所有权专项。保留真实构建进程、部署与重配屏障、不同配置并发、纯清理、失败重试、Junction 拒绝、取消后恢复；Deployment 可承接相同包形态的最终运行观测。 |
| PluginTestOwnership.Project（macOS） | 独立测试归属专项的 Project 阶段。保留原阶段的冷根、目标和发现断言。 |
| PluginTestOwnership.Engine（macOS） | 同上，Engine 阶段保留其独立冷根与原有耗时预算。 |
| PluginTestOwnership.Provider（macOS） | 同上，Provider 阶段保留其独立准备、依赖与运行检查。 |

## 删除与复用的判据

每个变更记录“旧脚本/场景、输入及前置状态、可观察结果、接收脚本/目标及断言、验证平台和结果”。直接删除需要给出相同失败模式的接替断言，或指向契约已经废弃的依据。没有证据时保留原断言并指定接收专项。当前没有预判可整体删除的用例。

例如，SharedEditor 中 OriginEditor、X1Inspector 激活的正例有 `Projects/OriginGame/Tests/Desktop/CheckEditorActivation.cmake` 作为候选接替；外部 checkout、构建后换项目仍复用原对象等前置条件需要另行保留。Deployment 已有隐藏源构建图后的包启动检查，SharedGame 额外构造的私有 DLL 依赖链仍要单独证明。ECS 的析构与插件协作的 C++ 断言必须实际运行。编译成功、CTest 名称相似或输出文件存在，均不足以单独证明这些场景。保留在 Engine Full 的原有独立测试仅按已有断言计为覆盖；禁止把退出的专项以改名、子进程、准备目标或聚合脚本重新接回 Full。

## 批次与验收

1. 以基线注册、各宿主的 `ctest --preset <平台>-full --show-only=json-v1` 和脚本调用关系建立对照清单。记录适用模式、失败诊断、共享工具/资源锁及已知的冷构建重复点。
2. 先迁入能复用 GameEntry、Deployment 和 BuildReuse 的场景，再按职责收拢通用检查。每批先运行接收入口，逐条核对上述证据，再在同一批撤掉已覆盖的旧注册、超时特例与登记断言。部分迁移的旧项继续覆盖其剩余断言。
3. 同步更新 `TestInfrastructure.TestClassification` 的必需名称和 macOS 分阶段清单，保留对其他测试的分类约束。检查嵌入 Engine 调用该分类脚本的场景。保留 `PluginIntegration.*` 自己的注册与正常调度；迁移共享 helper 前核对 Renderer、Meta、OriginGame 及 `Scripts/build.* mobile-link` 的调用者。
4. 三个桌面平台重配后检查 Full 列表中 `^ProjectIntegration[.]` 匹配数为零，并对照基线核实其他注册的差异。检查 Full 准备目标及剩余测试命令没有间接启动退出的场景。复跑分类与受影响的调用入口。每个接收场景在原适用平台及链接模式通过；桌面画面、macOS 原有设备分支、并发、失败恢复依原判据验收。
5. 在验收摘要中记录每个旧项的最后去向、接收命令和平台结果，以及移除或复用的冷配置/构建次数。可从专项的 `command-times.tsv` 和 Ninja 日志核对。未取得可比耗时时只报告实测工作量。更新 `Tests/README.md`、构建系统和项目专项说明及受影响的长期规范。

本设计不要求新增产品 API、改变生产打包布局或引入 OriginGame 专用 CTest 配置图。历史规格和迁移记录保留当时的注册名称。
