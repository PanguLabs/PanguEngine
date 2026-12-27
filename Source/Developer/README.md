# Developer 共享开发库

本目录放置供宿主工具和桌面 Editor 复用的开发期代码。阶段 1 的 `PanguAssetTools` 是普通静态库，分别在 PanguBuildTool 和桌面 Editor 构建图编译并由宿主私有链接。[ADR-0046](../../wiki/decisions/0046-developer-libraries.md) · [构建规范](../../wiki/foundation/build-system.md#developer-共享开发库)

| 如果需要 | 放在哪里 |
| --- | --- |
| 扫描资产、建立引用索引、分析构建输入、选择产品、生成交付集合 | [AssetTools](AssetTools/) |
| 为资产、Shader 和编辑器计算提供通用缓存 | [DerivedDataCache](DerivedDataCache/) |
| 解析命令、启动子进程或调用平台打包工具 | [BuildTools](../../BuildTools/) 中对应的宿主程序 |
| 未保存编辑、撤销、面板和预览交互 | [Editor](../Editor/) |
| 在已部署游戏中打开目录、加载和持有产品 | [Runtime](../Runtime/) 的资产领域 |

阶段 1 的 AssetTools 封装可丢弃的资产分析索引。通用 DerivedDataCache 和内容发布留待后续接入，独立 Shader 构建工具届时也可直接使用 DerivedDataCache。运行时必须能在移去整个 Developer 目录和开发缓存的交付环境中运行。

跨编译时每份源码由实际消费者的宿主构建图编译。目标端只接收经过校验的产品和目录。宿主与目标确需共用的值、格式或纯解码逻辑由所属领域维护，禁止让游戏反向链接开发库。
