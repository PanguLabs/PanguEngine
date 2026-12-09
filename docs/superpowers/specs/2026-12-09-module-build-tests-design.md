# Module 构建测试改为按需执行

## 目标

将五个构建系统回归入口移出 Engine 的 CTest 注册和 Full 集合。维护者使用 `cmake -P` 分别执行这些专项。Matrix 和 Switch 复用同一份源码身份下预先构建的 Game Engine 库，减少每个脚本重复配置和编译独立 Engine 夹具的成本。

## 方案

采用保留原专项脚本、移除外层 CTest 包装的方案。各脚本仍可在自己的测试图里使用 CTest 执行和检查用例。直接调用每个脚本可沿用现有的日志、断言和平台限制，也能单项重现失败。仅改变 Full 筛选会保留外层注册，统一新增调度器则会给五个已有入口再加一层命令。

| 专项 | `cmake -P` 脚本 | 构建输入 |
| --- | --- | --- |
| `ModuleLinkModeMatrix` | `Tests/BuildSystem/ModuleLinkModes/ModeMatrixTests.cmake` | 预建 Game Modular、Game Monolithic Engine 库及导出元数据 |
| `ModuleLinkModeSwitch` | `Tests/BuildSystem/ModuleLinkModes/ModeSwitchTests.cmake` | 同一对预建 Engine 构建根，消费项目在自己的目录往返切换 |
| `RuntimeDeployment` | `Tests/BuildSystem/RuntimeDeployment/RuntimeDeploymentTests.cmake` | Linux 和 macOS 上的独立 C 夹具及 Engine 的部署脚本 |
| `ModularGameNativeModuleLibrary`（原 `ModuleSharedProject`） | `Tests/Module/ModularGameNativeModuleLibraryTests.cmake` | 独立 Game Modular 测试图及原生模块库夹具 |
| `MonolithicModuleAndEngineHost`（原 `ModuleRegression`） | `Tests/Module/MonolithicModuleAndEngineHostTests.cmake` | 独立 Game Monolithic 测试图中的 Module 和 EngineHost 用例 |

运行文档和 `<平台 BuildRoot>/Tests/<专项名>/` 产物目录使用表中的专项名。

Matrix 和 Switch 复用现有 Project 消费路径。调用方显式传入两套已构建的宿主 `Game/Release` 配置根，可以使用日常 Game 构建目录或专用验收目录。脚本使用生产根对应的 Engine checkout，核对 Modular 与 Monolithic 的配置身份。现有 Project 启动器负责刷新配置和导出元数据、检查并增量更新过期产物。运行期间由当前会话独占这两个构建根，两个脚本共用构建根时串行执行。消费者夹具、部署目录和日志归各专项的 BuildRoot 测试目录。

默认使用严格 Git 版本锁，正式验收使用干净 checkout。开发者需要验证未提交的 Engine 修改时，可显式传入现有的 `-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=ON`。

将通用的脚本工作目录、工具链选择和命令计时从链接模式夹具接线中分离，供迁出的专项复用。测试分类检查按新的调度边界校验 Full 注册。当前维护文档记录五项命令、适用宿主、预备 Engine 构建及日志路径，历史验收记录保留当时的命令和结果。

运行文档按改动范围给出手动补跑指引。修改链接模式选择或同目录模式切换时运行 Matrix 和 Switch。修改运行库部署、搬移和清理时运行 RuntimeDeployment。修改原生模块库加载或 Query 行为时运行 ModularGameNativeModuleLibrary。修改 Module 或 EngineHost 的跨模式行为时运行 MonolithicModuleAndEngineHost。

## 验收

- 重新生成桌面 Engine 测试图，核对五个外层入口均不出现在 CTest 清单中，验证测试分类检查。
- 在适用平台运行五个 `cmake -P` 入口，对照原有断言。使用两套已构建且产物最新的 Engine 根运行 Matrix 和 Switch，从日志核对实际选择的 Engine 根，并确认本轮未重新编译 Engine Runtime。
