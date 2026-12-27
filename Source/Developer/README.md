# Developer 共享开发库

本目录放置供宿主工具和桌面 Editor 复用的开发期代码。`PanguAssetTools` 分别在 PanguBuildTool 和桌面 Editor 构建图中作为普通静态库编译并由宿主私有链接。`PanguDerivedDataCache` 由宿主工具私有链接。[ADR-0046](../../wiki/decisions/0046-developer-libraries.md) · [构建规范](../../wiki/foundation/build-system.md#developer-共享开发库)

| 如果需要 | 放在哪里 |
| --- | --- |
| 扫描资产、建立引用索引、分析构建输入、选择产品、生成交付集合 | [AssetTools](AssetTools/) |
| 为资产、Shader 和编辑器计算提供通用缓存 | [DerivedDataCache](DerivedDataCache/) |
| 解析命令、启动子进程或调用平台打包工具 | [BuildTools](../../BuildTools/) 中对应的宿主程序 |
| 未保存编辑、撤销、面板和预览交互 | [Editor](../Editor/) |
| 在已部署游戏中打开目录、加载和持有产品 | [Runtime](../Runtime/) 的资产领域 |

AssetTools 封装可重建的资产分析索引。PanguBuildTool 的显式内建 Cook 用 DerivedDataCache 复用领域编码，交接独立的分域产品候选和工具侧输入清单。DerivedDataCache 同样可供独立 Shader 构建工具接入。实际 Catalog 和发布事务由阶段 3 实现，Game 通过已部署产品运行。[阶段 2 验收](../../docs/superpowers/plans/2026-12-27-asset-stage-two.md)

跨编译时每份源码由实际消费者的宿主构建图编译。目标端只接收经过校验的产品和目录。宿主与目标确需共用的值、格式或纯解码逻辑由所属领域维护，禁止让游戏反向链接开发库。
