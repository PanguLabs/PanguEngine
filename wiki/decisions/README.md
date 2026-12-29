# Architecture Decision Records (ADR)

> 状态：规范性索引
> 更新：2026-12-29

本目录记录影响架构长期演化的重要决策，包括备选方案、选择原因、后果及被替代关系。**ADR 不是子系统的第二份详细规范**；日常实施以相应 Foundation/Core/Runtime 文档为准。

## 记录

| 编号 | 标题 | 决策状态 | 主要规范 |
| --- | --- | --- | --- |
| [0001](0001-adopt-cmake.md) | 采用 CMake | Accepted | [Build System](../foundation/build-system.md) |
| [0002](0002-name-engine-host.md) | 采用 EngineHost 名称 | Accepted | [EngineHost](../core/engine-host.md) |
| [0003](0003-no-subsystem-service-context.md) | 不使用 Subsystem，采用 Service + Context | Accepted | [Service Architecture](../core/service.md) |
| [0004](0004-platform-clang-toolchains.md) | 按平台选择 Clang（Android NDK 自带）+ 统一 C++23 | Accepted | [Toolchain](../foundation/toolchain.md) |
| [0005](0005-one-module-one-library.md) | 一个 Module 对应一个静态库或动态库 | Accepted（嵌入范围由 ADR-0015 替代） | [Plugin / Module](../core/plugin-module.md)、[Build System](../foundation/build-system.md) |
| [0006](0006-three-service-modes.md) | Concrete / Contract / Registry Service 三模式 | Accepted | [Service](../core/service.md) |
| [0007](0007-error-diagnostics.md) | 错误值、失败报告与基础诊断分离 | Accepted | [错误处理与基础诊断](../foundation/error-diagnostics.md) |
| [0008](0008-module-registration-lifetime.md) | 统一 Module 注册与生命周期语义（SHARED 入口部分由 ADR-0010 修订） | Accepted | [Module Registration & Lifetime v1](../core/module-registration-lifetime.md) |
| [0009](0009-abi-profile-fingerprint.md) | 冻结 ABI Profile / Fingerprint v1 | Superseded（生产范围由 ADR-0013 替代） | [历史 ABI Profile / Fingerprint](../foundation/abi-profile-fingerprint.md) |
| [0010](0010-unified-cpp-module-entry.md) | 统一 STATIC/SHARED 原生 C++23 Module 发现与注册 | Accepted（独立 Pangu 插件 Preflight 范围由 ADR-0014 替代） | [Module API v1](../core/module-api.md) |
| [0011](0011-module-api-behavior-contract.md) | 冻结 Module API v1 的行为契约 | Accepted（同库规则由 ADR-0015 替代；常驻失败新增例外） | [Module API v1](../core/module-api.md) |
| [0012](0012-host-local-build-trees.md) | 共享源码、按宿主本地文件系统隔离构建树 | Accepted | [Build System](../foundation/build-system.md) |
| [0013](0013-native-build-abi-boundary.md) | 原生增量构建与独立二进制 ABI 交付边界 | Accepted（独立 Pangu Plugin/SDK 交付范围由 ADR-0014 替代） | [Build System](../foundation/build-system.md)、[ABI](../foundation/abi.md) |
| [0014](0014-source-plugins-project-build.md) | 源码 Plugin 与独立 Project 构建边界 | Accepted（设计；实施验收进行中） | [Plugin / Module](../core/plugin-module.md)、[Build System](../foundation/build-system.md) |
| [0015](0015-unified-link-modes-module-manager.md) | 统一链接模式与 ModuleManager | Accepted（Public API/ABI 未冻结） | [Module API](../core/module-api.md)、[Build System](../foundation/build-system.md) |
| [0016](0016-engine-host-lifecycle.md) | 单次 EngineHost 生命周期与只读具名服务访问 | Accepted（Public API/ABI 未冻结） | [EngineHost](../core/engine-host.md)、[Service](../core/service.md) |
| [0017](0017-standalone-pangu-meta.md) | 独立 PanguMetaTool、具体 Attribute/CamelCase、生成代码归属与受控属性诊断豁免 | Accepted（宿主 SDK 政策由 ADR-0018 替代，单当前项目约束由 ADR-0020 替代） | [Reflection / Meta](../core/reflection-meta.md)、[Toolchain](../foundation/toolchain.md)、[Build System](../foundation/build-system.md) |
| [0018](0018-installed-pangumeta-sdk.md) | PanguMetaTool 复用已安装 LLVM SDK，局部标准库与 RTTI 例外 | Accepted（准备流程由 ADR-0019 替代） | [Reflection / Meta](../core/reflection-meta.md)、[Toolchain](../foundation/toolchain.md) |
| [0019](0019-meta-tool-normal-build.md) | PanguMetaTool 普通工具构建与自动 LLVM 发现 | Accepted | [Toolchain](../foundation/toolchain.md)、[Reflection / Meta](../core/reflection-meta.md) |
| [0020](0020-project-graphs.md) | 按项目来源选择构建图 | Superseded by ADR-0021（原决策替代 ADR-0017 的单当前项目约束） | [Build System](../foundation/build-system.md)、[Reflection / Meta](../core/reflection-meta.md) |
| [0021](0021-engine-project-build-graphs.md) | 引擎生产图与独立项目消费图 | Accepted（替代 ADR-0020 的图组织与入口） | [Build System](../foundation/build-system.md)、[Reflection / Meta](../core/reflection-meta.md) |
| [0022](0022-retire-engine-source-embedding.md) | 退役完整 Engine 源码嵌入 | Accepted（替代 ADR-0014 和 ADR-0021 的嵌入条款） | [Build System](../foundation/build-system.md) |
| [0023](0023-visibility-buffer-2.md) | 正式场景渲染管线采用 Visibility Buffer 2.0 | Accepted | [渲染接入规范](../runtime/rendering.md) |
| [0024](0024-retained-render-scene.md) | Renderer 跨帧维护场景实例并按视图渲染 | Accepted | [渲染接入规范](../runtime/rendering.md) |
| [0025](0025-ecs-scene-graph.md) | 用原生 flecs 表达 SceneGraph，按 Scene 实例卸载 | Accepted（首版已实施） | [World 与 SceneGraph](../runtime/ecs.md) |
| [0026](0026-prefab-instance-overrides.md) | Prefab 源更新保留显式实例覆盖，删除冲突须在发布前解决 | Accepted（首版已实施） | [SceneGraph 规格中的 Prefab 章节](../../docs/superpowers/specs/2026-12-12-ecs-scene-graph-design.md#prefab-实例化源更新与覆盖) |
| [0027](0027-module-declaration-use.md) | 事务数据声明与 Module 卸载接纳保护 | Accepted（首版已实施） | [Module API](../core/module-api.md) |
| [0028](0028-desktop-window-routing.md) | 桌面消息泵与输入所有权 | Accepted（Windows 首版已实施） | [桌面窗口](../runtime/window.md) |
| [0029](0029-asset-identity-and-catalog.md) | 项目资产身份与发布目录 | Accepted（仅 2B，待实施） | [资产系统](../runtime/assets.md) |
| [0030](0030-asset-product-identity.md) | 多产品身份与子标识分配 | Accepted（待实施） | [资产系统](../runtime/assets.md#产品身份已确定) |
| [0031](0031-asset-registry-and-database.md) | 作者资产索引与构建数据库 | Accepted，仅索引与缓存封装 | [资产系统](../runtime/assets.md#作者索引与构建数据库) |
| [0032](0032-asset-importer-and-builder.md) | 资产导入器、构建器与源码 Plugin 接入 | Accepted，仅内建处理职责 | [资产系统](../runtime/assets.md#导入器与构建器) |
| [0033](0033-runtime-asset-manager.md) | 运行时资产会话与产品句柄 | 部分由 [0036](0036-host-shared-asset-manager.md) 替代 | [资产系统](../runtime/assets.md#运行时资产管理) |
| [0034](0034-asset-catalog-and-package.md) | 运行时资产目录与产品包 | Accepted，仅构建期清单与版本固定 | [资产系统](../runtime/assets.md#发布目录与产品包) |
| [0035](0035-chunk-and-content-addressing.md) | IoStore 风格的 I/O 分层与混合寻址 | Accepted（待实施） | [资产系统](../runtime/assets.md#构建缓存与内容存储) |
| [0036](0036-host-shared-asset-manager.md) | EngineHost 内共享资产，World 独立运行 | Accepted（待实施） | [资产系统](../runtime/assets.md#运行时资产管理) |
| [0037](0037-soft-asset-references-and-load-handles.md) | 软资产引用与加载请求句柄 | Accepted（职责和名称，待实施） | [资产系统](../runtime/assets.md#身份所有权和借用) |
| [0038](0038-stable-asset-records.md) | 稳定资产记录与内容热重载 | Accepted（待实施） | [资产系统](../runtime/assets.md#稳定记录与内容更新) |
| [0039](0039-task-execution.md) | 统一任务调度与 Taskflow 验证 | Superseded（由 [0047](0047-adopt-taskflow.md) 替代） | [规范](../core/task-system.md) |
| [0040](0040-derived-data-cache.md) | 通用派生缓存与缓存域隔离 | Accepted（待实施） | [规范](../foundation/derived-data-cache.md) |
| [0041](0041-asset-domains-and-cook.md) | 多根资产域与选择性 Cook | Accepted（待实施） | [规范](../runtime/assets.md) |
| [0042](0042-asset-loading-and-residency.md) | 领域加载、持有与闲置回收 | Accepted（待实施） | [规范](../runtime/assets.md) |
| [0043](0043-chunk-dispatch.md) | 按块合并请求与独立取消 | Accepted（待实施） | [规范](../runtime/io-system.md) |
| [0044](0044-asset-editing.md) | 资产自动导入与领域更新 | Accepted（待实施） | [规范](../runtime/asset-editor.md) |
| [0045](0045-shipping.md) | 独立目录、Plugin 交付与 Shipping | Accepted（待实施） | [规范](../foundation/shipping.md) |
| [0046](0046-developer-libraries.md) | 开发期共享库归属 | Accepted（待接线） | [构建系统](../foundation/build-system.md#developer-共享开发库) |
| [0047](0047-adopt-taskflow.md) | 长期采用 Taskflow 作为 CPU 任务执行后端 | Accepted | [任务调度](../core/task-system.md) |

## 推荐格式

新 ADR 应包含：

1. **Status**：Proposed / Accepted / Superseded（以及被哪个 ADR 替代）。
2. **Context**：当时解决的问题与约束。
3. **Decision**：仅写已确认的具体选择，不擅自扩展为未讨论的 API。
4. **Consequences**：收益、代价、需更新的文档、迁移和验证任务。
5. **Open Questions**：尚未确定的部分。

ADR 采用 `NNNN-english-kebab-case.md` 命名。文档文件名英文；正文中文优先。

## 规则

- ADR Accepted 表示**决策已确认**，不等于相应组件已实现。
- 如后续决策代替旧决策，增加新的 ADR，旧 ADR 状态改为 Superseded，并互相链接。
- 不应悄悄把旧方案和新方案拼接在一起；以最新 Accepted 决策为优先。
