# Developer 共享开发库

本目录放置供宿主工具和桌面 Editor 复用的开发期代码。目录职责已确认，目前只有接入说明，尚无库目标，未改变现有构建图。[ADR-0046](../../wiki/decisions/0046-developer-libraries.md) · [构建规范](../../wiki/foundation/build-system.md#developer-共享开发库)

| 如果需要 | 放在哪里 |
| --- | --- |
| 扫描资产、建立引用索引、分析构建输入、选择产品、生成交付集合 | [AssetTools](AssetTools/) |
| 为资产、Shader 和编辑器计算提供通用缓存 | [DerivedDataCache](DerivedDataCache/) |
| 解析命令、启动子进程或调用平台打包工具 | [BuildTools](../../BuildTools/) 中对应的宿主程序 |
| 未保存编辑、撤销、面板和预览交互 | [Editor](../Editor/) |
| 在已部署游戏中打开目录、加载和持有产品 | [Runtime](../Runtime/) 的资产领域 |

依赖方向为开发工具或 Editor → AssetTools → DerivedDataCache。独立的 Shader 构建工具可直接使用 DerivedDataCache。缓存不需要读取资产清单。运行时必须能在移去整个 Developer 目录和开发缓存的交付环境中运行。

跨编译时每份源码由实际消费者的宿主构建图编译。目标端只接收经过校验的产品和目录。宿主与目标确需共用的值、格式或纯解码逻辑由所属领域维护，禁止让游戏反向链接开发库。
