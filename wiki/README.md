# PanguEngine 设计文档索引

> 状态：维护中（Index）
> 更新：2027-01-01
> 约定：文档文件名使用英文 kebab-case，正文中文优先，专业术语可使用英文。

[资产系统首版](runtime/assets.md)已完成阶段 0–6，阶段 7、8 暂缓。详见[六个专项规格](../docs/superpowers/specs/2026-12-25-asset-system-design.md#专项导航与交付目标)和[阶段路线图](../docs/superpowers/specs/2026-12-25-asset-system-design.md#专项依赖与验收范围)。

## 如何阅读

- [总体架构](architecture.md)：技术基线、分层与边界。
- [Foundation](foundation/)：语言、构建、工具链、ABI 与平台约束。
- [Core](core/)：宿主、Plugin / Module、反射和内存所有权。
- [Runtime](runtime/)：Runtime 功能领域与选型（不引入 Subsystem 架构）。
- [Decisions](decisions/)：重大决策的原因、替代关系与历史。

**状态是按“文档描述的范围”判定，不代表整个子系统已经实现。**

| 状态 | 定义 |
| --- | --- |
| Frozen | 文档限定的决策已确认；变更应说明兼容性和理由 |
| Partially Frozen | 仅文档明确标注为“已确定”或 Frozen 的决策范围冻结，其余仍待设计 |
| Draft | 尚未形成最终约束 |
| Superseded | 被新决策替代；仅作历史记录 |

各文档务必区分**设计状态**与**实现状态**。历史讨论产生的草案代码不等于已经完成的产品功能；实现情况以源码和测试为准。

平台文档中的探针结果是所列环境下的验证记录，不代表正式引擎验收；SDK 路径、参考工程配置和探针参数不自动成为冻结的产品要求。`.probe/` 是 Git 忽略的本地验证目录，新检出仓库不保证包含这些原型，规范不能依赖其存在才能理解。

## Foundation

| 文档 | 决策范围 | 状态 |
| --- | --- | --- |
| [C++ 规范与最佳实践](foundation/cpp-guidelines.md) | C++23、Compile/Build-Time First、Zero-Overhead、类型/所有权安全、ECS/Event/调度建议与代码风格 | Partially Frozen |
| [错误处理与基础诊断](foundation/error-diagnostics.md) | 值错误、拥有型失败现场、Assert/Check/Fatal、有界异步 Log 与应急路径；实现/验收见正文 | Frozen（设计语义）；具体 API 未冻结 |
| [构建系统](foundation/build-system.md) | CMake 4.0+、一个 Module 一个 STATIC/SHARED 库 Target | Partially Frozen |
| [CMake 命名规范](foundation/cmake-naming.md) | Command、Function、Variable、Cache、Property、Target、Keyword、Generator Expression 八类名称约定 | Partially Frozen |
| [测试分类与运行契约](foundation/testing.md) | 测试边界、归属、运行集合与平台验收 | Partially Frozen |
| [ThirdParty 接入](foundation/third-party.md) | Git submodule、项目构建接入、功能 Module 封装与补丁管理 | Partially Frozen |
| [工具链](foundation/toolchain.md) | 全平台共性契约与编译器选择矩阵 | Partially Frozen |
| [Android 工具链](foundation/android-toolchain.md) | NDK/SDK、官方 Clang、CMake/Gradle 配置与验证 | Partially Frozen |
| [Apple 工具链](foundation/apple-toolchain.md) | MacPorts、macOS/iOS SDK、构建及验证 | Partially Frozen |
| [ABI](foundation/abi.md) | 同受控构建内的兼容性与所有权原则 | Partially Frozen |
| [ABI Profile / Fingerprint v1（历史协议）](foundation/abi-profile-fingerprint.md) | strict-v1 Schema、Canonical、SHA-256 与历史采集结果，生产接线已退役 | Superseded（当前 ABI 交付边界见 ADR-0013） |
| [平台](foundation/platform.md) | 五平台目标与开发环境 | Partially Frozen |
| [派生数据缓存](foundation/derived-data-cache.md) | 宿主派生计算、缓存域与跨进程回收 | Partially Frozen |
| [正式发行](foundation/shipping.md) | 项目身份、Plugin 交付、符号、发行基线 | Partially Frozen |

[Developer 共享开发库](../Source/Developer/) 说明 AssetTools、DerivedDataCache 与宿主工具的分工。

## Core

| 文档 | 决策范围 | 状态 |
| --- | --- | --- |
| [Engine Host](core/engine-host.md) | Application 所有权、单次启动、精确 Scope/Concrete 访问与可重试关闭 | Partially Frozen |
| [Plugin 与 Module](core/plugin-module.md) | Plugin/Module 职责、单 Module 单库、CodePin 与安全卸载 | Partially Frozen |
| [Module 注册与生命周期 v1](core/module-registration-lifetime.md) | STATIC/SHARED 统一注册、可回滚事务、生命周期与 CodePin | Frozen（设计语义）；具体 API 未冻结 |
| [ModuleDescriptor & Registration API v1](core/module-api.md) | 身份/依赖、统一 C++ 入口、ModuleManager、强类型 RTTI、Scope 装配、Pin 与清理契约 | Partially Frozen（现行行为见 ADR-0015；Public API/ABI 未冻结） |
| [内存管理](core/memory-management.md) | Pangu Memory Ownership Contract v1 | Frozen（规范 v1） |
| [反射 / 元数据与 PanguMetaTool](core/reflection-meta.md) | 独立 Build Tool、统一语义/MetaIR、强类型访问与受保护描述、按头登记及按需生成 | Partially Frozen（首版行为经 grilling 确认；具体 API/ABI、框架及生产集成待完成） |
| [Service / Context](core/service.md) | No Subsystem、Host/Context/World 与 Concrete / Contract / Registry Service 三模式 | Frozen（设计语义）；API PoC |
| [任务调度](core/task-system.md) | CPU 任务契约、取消和排空，长期采用 Taskflow 作为执行后端 | Partially Frozen（后端选型已冻结） |

## Runtime

- [IO System](runtime/io-system.md) 负责同步与异步整块读取、优先级和取消。
- [资产编辑器](runtime/asset-editor.md) 负责导入、预览、更新和诊断。

- [资产系统](runtime/assets.md)（Partially Frozen）已接入自动发现、内建 Cook、Catalog v1 和 Stage 发布。同一 EngineHost 内的 World 共享资产管理器及稳定资产记录。

- [平台无关输入与动作映射](runtime/input.md) 记录模拟步借用、会话寿命、映射加载及部署校验。
- [桌面窗口与宿主](runtime/window.md) 记录 Windows 窗口请求、输入路由、权限和恢复顺序。
- [Runtime 功能目录](runtime/README.md)：flecs / The Forge 选型；具体集成实现尚未冻结。

## 架构决策记录（ADR）

- [ADR 索引与规则](decisions/README.md)
- [ADR-0029 项目资产身份与发布目录（Accepted）](decisions/0029-asset-identity-and-catalog.md)
- [ADR-0030 多产品身份与子标识分配（Accepted）](decisions/0030-asset-product-identity.md)
- [ADR-0031 作者资产索引与构建数据库（Accepted，仅索引与缓存封装）](decisions/0031-asset-registry-and-database.md)
- [ADR-0032 资产导入器、构建器与源码 Plugin 接入（Accepted，仅内建处理职责）](decisions/0032-asset-importer-and-builder.md)
- [ADR-0033 运行时资产会话与产品句柄（部分由 ADR-0036 替代）](decisions/0033-runtime-asset-manager.md)
- [ADR-0034 运行时资产目录与产品包（Accepted，仅构建期清单与版本固定）](decisions/0034-asset-catalog-and-package.md)
- [ADR-0035 IoStore 风格的 I/O 分层与混合寻址（Accepted）](decisions/0035-chunk-and-content-addressing.md)
- [ADR-0036 EngineHost 内共享资产，World 独立运行（Accepted）](decisions/0036-host-shared-asset-manager.md)
- [ADR-0037 软资产引用与加载请求句柄（Accepted，接口细节待评审）](decisions/0037-soft-asset-references-and-load-handles.md)
- [ADR-0038 稳定资产记录与内容热重载（Accepted）](decisions/0038-stable-asset-records.md)
- [ADR-0039 统一任务调度与 Taskflow 验证（Superseded，由 ADR-0047 替代）](decisions/0039-task-execution.md)
- [ADR-0040 通用派生缓存与缓存域隔离（Accepted，待实施）](decisions/0040-derived-data-cache.md)
- [ADR-0041 多根资产域与选择性 Cook（Accepted，待实施）](decisions/0041-asset-domains-and-cook.md)
- [ADR-0042 领域加载、持有与闲置回收（Accepted，待实施）](decisions/0042-asset-loading-and-residency.md)
- [ADR-0043 按块合并请求与独立取消（Accepted，待实施）](decisions/0043-chunk-dispatch.md)
- [ADR-0044 资产自动导入与领域更新（Accepted，待实施）](decisions/0044-asset-editing.md)
- [ADR-0045 独立目录、Plugin 交付与 Shipping（Accepted，待实施）](decisions/0045-shipping.md)
- [ADR-0046 开发期共享库归属（Accepted，待接线）](decisions/0046-developer-libraries.md)
- [ADR-0047 长期采用 Taskflow 作为 CPU 任务执行后端（Accepted）](decisions/0047-adopt-taskflow.md)
- [ADR-0001：采用 CMake](decisions/0001-adopt-cmake.md)
- [ADR-0002：采用 EngineHost](decisions/0002-name-engine-host.md)
- [ADR-0003：采用 Service + Context，不使用 Subsystem](decisions/0003-no-subsystem-service-context.md)
- [ADR-0004：按平台配置 Clang、统一 C++23](decisions/0004-platform-clang-toolchains.md)
- [ADR-0005：一个 Module 一个静态库或动态库](decisions/0005-one-module-one-library.md)
- [ADR-0006：三种 Service 模式](decisions/0006-three-service-modes.md)
- [ADR-0007：错误值、失败报告与基础诊断分离](decisions/0007-error-diagnostics.md)
- [ADR-0008：统一 Module 注册与生命周期](decisions/0008-module-registration-lifetime.md)
- [ADR-0009：ABI Profile / Fingerprint v1](decisions/0009-abi-profile-fingerprint.md)
- [ADR-0010：STATIC/SHARED 统一原生 C++23 Module 接口](decisions/0010-unified-cpp-module-entry.md)
- [ADR-0011：冻结 Module API v1 的行为契约](decisions/0011-module-api-behavior-contract.md)
- [ADR-0012：宿主本地构建树](decisions/0012-host-local-build-trees.md)
- [ADR-0013：原生增量构建与 ABI 交付边界](decisions/0013-native-build-abi-boundary.md)
- [ADR-0017：独立 PanguMetaTool 与受控属性诊断豁免](decisions/0017-standalone-pangu-meta.md)

- [ADR-0018：PanguMetaTool 复用已安装 LLVM SDK](decisions/0018-installed-pangumeta-sdk.md)

- [ADR-0019：PanguMetaTool 普通工具构建](decisions/0019-meta-tool-normal-build.md)

## 文档维护规则

1. 一个问题以一个**权威设计文档**为主；其他文档只总结并链接，避免重复维护规范条款。
2. 新决策应记录范围、当前状态、未决问题及与旧方案的关系。
3. Frozen 只冻结明确列出的边界；不得把“方向一致”包装成“字段/API 全部冻结”。
4. 重大替代性决策写入 ADR，原文档同步更新；不要在旧文档上静默覆盖历史。
5. 规范正文中的 MUST / SHOULD / MAY 分别表示必须、应该和可以；只有带具体约束的措辞才构成可执行规范。
6. 此索引不代表实现完成清单；源码、测试和跨平台验证应单独追踪。

现行统一链接模式、常驻根与动态 ModuleManager 以 [ADR-0015](decisions/0015-unified-link-modes-module-manager.md) 和 [Module API](core/module-api.md) 为准；Public C++ ABI 未冻结。实际平台矩阵见[验收记录](../docs/superpowers/plans/2026-11-06-module-manager-link-modes-validation.md)。

EngineHost 最小生命周期与具名 Concrete 查询由 [ADR-0016](decisions/0016-engine-host-lifecycle.md) 和 [EngineHost 规范](core/engine-host.md) 记录；三种 Service 模式不变，Public C++ API/ABI 未冻结。实际平台与模式结果见[本轮验收](../docs/superpowers/plans/2026-11-07-engine-host-lifecycle-validation.md)。
