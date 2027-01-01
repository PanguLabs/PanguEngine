# 正式发行

> Partially Frozen · 2026-12-29 · Game Stage 已实现。正式发行归档、签名、符号与差分仍按设计规格推进。

[ADR-0045](../decisions/0045-shipping.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-shipping-design.md)

## 发行与构建

Project.toml 存项目永久非零 128 位 ProjectId、名称和 SemVer ProjectVersion。创建或从模板创建项目时分配新 ID。改名、移动、克隆和切换分支保留 ID。项目 ID 不决定工作区或编译 ABI。正式发行显式分配 ShippingId，跨平台同一次发行共用它；相同版本号允许多次独立发行。目标产物由 ShippingId、目标配置和 CatalogHash 共同确定。普通构建无需 ShippingId。

Build 和 Cook 分别生成代码与内容，Stage 交付本次物理清单，Package 面向平台形成安装产物，Shipping 校验并归档，Patch 基于归档制作增量。CMake 编译配置 Release、产品策略 Shipping 和链接模式独立。仅构建 Release 不产生发行记录。CMake 接线，由 PanguBuildTool 编排资产及交付业务。[AssetTools](../../Source/Developer/AssetTools/) 生成资产交付集合，部署器补齐必需运行时与 Shader 成员。Shipping 按最终准入清单交付，原始文件必须显式选入。Gradle 和 Apple 工具继续承担原生打包。

## Game 资产暂存

内容项目默认使用项目根的 `AssetStage.json`。桌面 Game 和 iOS 可用 `PANGU_ASSET_STAGE_REQUEST` 显式指定策略，Android Gradle 使用 `-PpanguAssetStageRequest=<request>`。桌面消费者按本次成功回执找到实际 `deploymentRoot`，Game 启动从该根的 `Current.json` 绑定 `Versions/<batch>/CompiledAssets`。发布器复核完整版本后原子切换入口。持有旧版本视图的读者继续读取已绑定的目录。

Android APK 与 iOS App 的资源根使用 `Current.json` 和 `CompiledAssets`。PanguBuildTool 按本轮成功回执物化并校验非原生成员。平台打包器负责原生部分，Shader、GPUCfg 与 PathStatement 使用各平台的既有部署路径。`deployment.json`、`inputs.json`、Asset Database 和 DDC 保留在工具侧。[阶段 3 验收与交接](../../docs/superpowers/plans/2026-12-27-asset-stage-three.md#验收记录与交接)

### 按需默认资源

Stage 请求的可选 `renderDefaults` 用 `consumers` 选择 `baseColor`、`normal`、`errorMaterial`、`geometry`，用 `overrides` 指定项目产品，用 `optionalTextures` 声明允许显示替代的软纹理。选择[引擎内置资源](../../Assets/Defaults/)须显式挂载 `/Engine` 并校验 Owner。选中的默认项与原有显式根合并后参与 Cook，仍须交付其 Hard 闭包。Shader 与设备常量单独处理。

入口仅在启用时写入 `startup.renderDefaults`。各角色的值和可选项均使用完整的 `{asset, subId}`。Catalog v1 保持不变。未启用时沿用原入口格式。旧读取器按严格字段规则拒绝新增字段。工具回读和部署读取均检查产品类型、归属、必需产品和替代冲突。热更新不能改变启动默认集。

## 目录和归属

Engine、Project 和各运行时内容 Plugin 分别生成 Catalog。挂载时由 Asset Manager 形成统一内存索引。任何 ProductId 只有一个有效来源。Owner 决定产品身份和资产域，Provider 描述谁交付本份数据。权限按原 Owner 与交付策略取交集。DLC 仅可代为补充基础游戏缺失的非插件 Engine 产品。基础游戏按选定依赖裁剪 Engine 目录。同一 Engine 的构建结果允许复用，安装后无需开发环境。

Plugin 是可选内容交付单位。部署清单记录已知产品与 Plugin 归属，AssetRef 不携带安装包或容器身份。代码激活与内容挂载独立。挂载前校验目标、目录、跨域引用和兼容性，成功才发布新索引。按[挂载状态机](../../docs/superpowers/specs/2026-12-26-shipping-design.md#内容挂载状态机)排空。卸载 Busy 时保留当前状态，既有持有可安全退出。若有可替代来源，先通过 Asset Manager 的依赖组更新事务完成接管，再释放原来源。禁止挂载顺序覆盖产品。

## 发行证据

完整 Shipping Manifest 归档项目身份与版本、ShippingId、源码来源、工具版本、Plugin 版本、平台、架构、LinkMode、各 Catalog 摘要及二进制与符号匹配信息。完整清单保留在发行工具侧。符号单独归档，不能混入玩家安装包。缺少目标、符号或校验失败时禁止完成正式发行。确认后不可原地修改。
