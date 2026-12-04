# ADR-0020：按项目来源选择构建图

> Status：Superseded by [ADR-0021](0021-engine-project-build-graphs.md)。本文记录此前按项目来源选择构建图的决定。对 [ADR-0017](0017-standalone-pangu-meta.md) 第 11 条单当前项目约束的替代仍然适用。

## 背景

Engine 工作区包含多个可独立构建的内部项目。编辑器需要在同一份宿主中打开其中任一项目。独立游戏仓库则通过完整 Git SHA 选择 Engine checkout，项目需要单独交付产品和资源。

## 决策

Engine 顶层的 Native 图发现内部 `Projects/`。兼容的项目共用 Runtime 与宿主，项目模块、生成源码、资源和部署清单按源码所有者分开。单项目目标只依赖该项目所需的目标。Game Monolithic 通过静态 Catalog 将项目绑定到各自的可执行文件。

桌面 Modular 的 Editor 和 Game 各有一张 Native 生产图。内部项目在这张图构建，外部项目在自己的 `<用途>/Modular/<配置>/Native/` 配置消费图，导入兼容的共享库、编译要求和生成头。消费图和项目产物共用该目录。外部项目的版本锁和编译环境在消费前校验，多个项目构建请求按引擎构建根串行协调。Game 部署由项目图收集业务模块、宿主和运行时依赖及 Shader，生成使用包内相对路径的运行清单。

桌面的 `-foreign` presets 已退役。内部与外部项目统一走按项目构建入口。Game Monolithic 的脚本入口复用内部项目所在的引擎 Native 图，或外部项目自己的 CMake 顶层。移动端继续通过 `PANGU_EXTERNAL_PROJECT` 接入外部 Modular 项目，Android Gradle 使用此入口。[桌面构建命令](../../Scripts/README.md#按项目构建桌面-editor-和-game)

## 后果

共享引擎目标和引擎插件由生产图编译，项目业务模块和项目插件由所属项目编译。外部项目 A、B 各自保存构建状态和运行清单，构建 B 后可直接用同一宿主再次启动 A。构建目录记录源码与顶层图归属，避免其他图覆盖已有产物。旧桌面 Foreign 缓存留作历史记录，后续配置时会收到迁移诊断。[构建系统](../foundation/build-system.md) · [项目实施计划](../../docs/superpowers/plans/2026-11-29-pangu-project.md)
