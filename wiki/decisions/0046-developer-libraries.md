# ADR-0046 开发期共享库归属

**状态**　Accepted，2026-12-26。确认 [Source/Developer](../../Source/Developer/) 及 AssetTools、DerivedDataCache 的职责。库目标与实现尚未接入。

## 背景与取舍

把共享分析逻辑留在命令行程序里，Editor 要么启动进程才能查询，要么维护另一套规则。放进 Runtime 则让游戏承担工具依赖。单列开发库可让消费者直接使用同一组经过验证的行为，代价是各宿主构建图需要明确接线。

## 决策

BuildTools 保留独立宿主入口。Developer 放共享开发库，Editor 拥有交互，Runtime 只依赖游戏运行所需代码。首批共享职责为 [AssetTools](../../Source/Developer/AssetTools/) 的索引与构建规划，以及 [DerivedDataCache](../../Source/Developer/DerivedDataCache/) 的通用缓存事务。沿用 [ADR-0021](0021-engine-project-build-graphs.md) 和 [ADR-0022](0022-retire-engine-source-embedding.md) 的生产与消费图规则。

## 后果与验证

按[构建规范](../foundation/build-system.md#developer-共享开发库)使用普通目标，不占用 Runtime 的 Pangu:: 别名。新增目录不改变现有工具、引擎和项目构建根。接线时验证桌面编辑器和宿主工具分别可构建，移动目标链接和游戏部署不包含开发库。缓存文件格式和调度后端不由本决策冻结。
