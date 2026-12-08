# ADR-0021：引擎生产图与独立项目消费图

> Status：Accepted。本文替代 [ADR-0020](0020-project-graphs.md) 的图组织、正式目录和入口。源码插件发现、Module 所有权及 Meta 生成规则继续适用。

完整 Engine 独占源码嵌入条款已由 [ADR-0022](0022-retire-engine-source-embedding.md) 替代。生产图与消费图的目录和依赖边界继续适用。

## 背景

内置和外部项目都需要按路径独立配置、构建与交付。同一 Engine checkout 和兼容配置可共享 Runtime、宿主和插件，项目各自维护自己的资源和构建状态。五个平台继续使用各宿主本地的构建目录。

## 决策

- Engine 与每个 Project 各拥有一个 `<用途>/<链接模式>/<配置>/` 配置根。Engine 图生产 Runtime、宿主工具、适用的通用宿主及所选引擎插件。Project 图生产业务模块、项目 Catalog、资源与部署包。
- CMake 配置期导出真实目标和使用要求。Project 从选定 checkout 导入兼容产物，外部项目严格核对 `Engine.commit`。配置冲突在项目源码编译前报告设置和双方值。
- 正式项目构建先刷新当前图及其引擎依赖，再由真实 Ninja 执行选中目标。同根的配置、链接和部署通过 Engine → Project 的顺序协调。项目 Clean 的范围是当前项目配置根。
- Android CLI 和 AGP 匹配实际原生配置后共享生产根。Swappy 的实际头文件和归档输入决定复用范围。应用 staging 与 APK 属于项目。iOS 项目在自己的图中完成应用壳及阶段产物。

## 后果

CI 按清单逐个构建内置项目，普通 Engine 根保持独立。项目可切换或移走，引擎产物继续由其生产图管理。源码嵌入保持独占构建树。旧的正式路径和命令按迁移说明处理，实际宿主与产品验证见实施计划。

[构建系统](../foundation/build-system.md) · [迁移说明](../../Scripts/README.md#按项目构建桌面-editor-和-game) · [实施计划与验收](../../docs/superpowers/plans/2026-12-02-engine-project-build-graphs.md)
