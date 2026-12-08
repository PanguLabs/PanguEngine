# 引擎源码嵌入退役与测试夹具迁移

已实施并通过跨平台验收。设计基线为 `a2ed9cb`。实际命令、结果及旧断言去向见[实施计划](../plans/2026-12-06-engine-embed-retirement-and-fixture-migration.md)。

## 构建契约

内置项目、外部项目和模拟完整项目的测试夹具统一通过项目清单消费独立 Engine 生产图。一次项目构建负责刷新生产图、构建所需引擎目标，再构建项目目标。首次构建能够补齐缺失产物。再次构建复用兼容产物。正式入口沿用 `cmake/ProjectConsumer`、外部项目模板和现有构建启动器。

退役 `find_package(PanguEngine)` 的 Find 模块和公开的 `pangu_initialize()`。内置项目、仓库外项目和项目级夹具通过 `add_subdirectory()` 加入整个 Engine 时，Engine 根入口须在配置阶段报错，并指向正式项目入口。Engine 自身组织源码目标、第三方依赖发现和单模块隔离测试各自使用原生 CMake 能力。

正式项目构建命令按项目、平台、宿主、链接模式和配置推导消费根。若该位置已由旧嵌入图占用，启动器须在调用 CMake 配置前停止，并报告冲突目录。用户将旧目录整体移到备份位置，再重跑原项目构建命令，由启动器在腾出的路径创建新消费根。

正式清单继续要求声明 `[modules].game`。纯工具和 Provider 验收在项目扩展中声明独立目标，单独构建该目标时只准备它实际消费的依赖。

## 方案选择

仅删除 Find 接口可以减少公开 API，但直接嵌入整个 Engine 的项目仍会建立独立生产目标。用户选择一并迁移这些项目夹具。单纯把 MyGame 搬到 OriginGame 目录仍会重复构建。OriginGame 将承接项目级行为，并让输入兼容的用例共享生产图。

## 构建复用和测试归属

1. 先处理 Windows BuildReuse 与 Deployment 的 Game/Modular/Release。核对 Engine 源码身份、工具链、ABI、插件请求及可写输入。可共用的生产阶段只准备一次，各项目和运行场景保有各自的消费根、包副本和日志。需要修改 Engine 源码、验证冷根、并发或失败恢复的阶段使用独占测试根。各专项仍可单独启动。
2. 拆开 `ProjectTestHelpers.cmake` 的命令工具和隐式复制 MyGame 的操作。OriginGame 的测试专用模块和宿主承接 Game/Editor 激活、插件协作、ECS 跨模块共享与析构、原生部署和移动最终链接。测试目标由显式验收入口准备。核对 Log 测试直接包含的 `LogOutcome.h`，把共用部分放在双方可消费的位置。
3. 保留项目和插件的测试开关、owner、CTest 发现、准备依赖和实际运行检查。项目通过正式消费图验证项目自有测试，Engine 通过自身测试图验证引擎用例。旧父项目在同一张图中启用 Engine Full 及对子目录源码所有权的恢复属于退役契约。
4. 按断言归属迁移测试。OriginGame 通过公开的导入目标验证项目可观察的行为。需要读取 Engine 私有目标或检查内部构建规则的断言归 Engine 生产图。扩展公开接口须有外部项目自身的消费需求。

## 调用方交接

合并验收时由一次调用准备共同的 Windows Game 夹具。Deployment 需要的私有 DLL 链在固定夹具修订前建立，启动、增量和部署阶段顺序消费同一生产根，搬移包与隐藏源码图安排在依赖该图的构建完成之后。单跑某个专项时独立准备它的前置条件。实施者负责选择合并入口的具体名称。

| 现有入口 | 处理 |
| --- | --- |
| ProjectContracts/FindPackage、EmbeddedProject | 退役源码发现、嵌入初始化和独占嵌入根的专属检查。逐条交接项目所有权、服务宿主、版本锁、测试启停等有效断言后清理旧入口。 |
| MyGame、PhysicsConsumer、TestOwnership | 迁移真实业务模块与 Provider 协作用例。保留独立消费者、不同启停组合、未消费目标隔离和实际 CTest 子用例。 |
| OriginGame 的 GameEntry、CheckNativeProjectTargets、CheckMonolithicReuse，以及 CheckProjectPluginSelection、Layout | 将生成的项目接入正式消费入口。保留目标隔离、增删源码、显式清单切换、目录冲突、增量行为及外部项目顶层自有目标。 |
| LogConfig、ModuleLinkModes、RegressionFixture、Module/Fixtures/SharedProject、PanguMeta/Fixtures/Project、Renderer/Project | 按实际所测行为选择生产图测试或独立项目消费图。保留编译设置、模式契约、公共接口、最终链接和运行结果，按原适用平台验收。 |
| Android/iOS mobile-link | 引用迁移后的移动宿主和 ECS 业务模块，保留原 CLI、实际架构、原生导入导出与最终链接检查。 |

整个 `Tests/BuildSystem/ProjectIntegration/` 目录纳入退役范围。OriginGame 专用的宿主、业务模块和插件夹具归入 `Projects/OriginGame/Tests/`。Renderer、PanguMeta、ProjectContracts 和 OriginGame 共用的夹具及命令、Ninja 日志解析工具归入公共测试位置。Android/iOS 的架构、原生符号和最终链接检查归入移动工具链测试目录，由现有 `mobile-link` 命令调用。

调用方完成交接后，删除旧目录、Find 模块以及仅服务旧源码嵌入的接线。逐项核对动态生成的 CMake、脚本、目标名、头文件引用与现行文档。同步更新构建规范、脚本迁移说明，记录对 ADR-0014 接入说明和 ADR-0021 源码嵌入条款的替代关系。历史验收材料保留其对应修订的事实。

## 验收

- 桌面宿主消费覆盖 Game Modular、Game Monolithic 和 Editor Modular。旧 MyGame 夹具的 Monolithic Editor 用例直接退役，其静态 Editor Catalog 专属断言随之删除。Editor 的服务隔离继续在 Modular 宿主上验证。
- 外部项目将 `Engine.commit` 固定到隔离 Engine checkout 的提交 A，关闭本地锁覆盖，从空的正式根用一条项目命令构建并运行。将有可观察效果的引擎实现修改提交为 B。先保留项目的旧锁 A，重跑原命令，应报告修订不匹配，既有产物和 Engine 构建日志保持完整。再把项目锁更新为 B，在同一构建根重跑原命令，核对受影响的引擎目标已更新且运行结果反映 B 的行为。相同输入再构建一次，已有对象和库的重复构建动作应为 0。
- 用仓库外项目直接嵌入整个 Engine，核对配置失败且诊断给出正式入口。分别准备带 `.pangu-embedded-owner` 标记和只有旧 cache、对象文件的嵌入根。用正式启动器执行普通构建和 fresh 构建，均须提前拒绝，旧缓存、对象及用户文件的散列与调用前一致。直接执行 `cmake --fresh` 时，CMake 可先移除缓存，此路径检查拒绝诊断及既有产物和用户文件的完整性。按上文移走旧目录后，重跑原项目命令应生成可运行产物。
- 在声明 Game 模块的项目扩展中定义工具或 Provider 目标。从空消费根通过正式模板或 `cmake/ProjectConsumer` 完成配置，然后执行 `cmake --build <消费根> --target <工具或Provider目标>`。核对该目标实际运行、其声明的依赖已构建，未消费的 Game 模块未发生编译或链接。Headless 工具须能在无 Renderer 运行库的环境中启动。
- Windows 的 BuildReuse 与 Deployment 联合运行时，兼容的 Game/Modular/Release 阶段只准备一张冷生产图。从两个实际消费根的 `CMakeCache.txt` 各自读取 `PANGU_ENGINE_BUILD_ROOT`，解析为物理路径并确认指向同一目录。在首个场景完成后，从该根的 `.ninja_log` 取得已生成的 Engine 对象、库和宿主输出的非空动作基线。按输出路径比较第二阶段前后的最后一次实际动作，覆盖 `.obj`、`.lib`、`.dll` 和 `.exe` 中该图实际生成的类型。相同输入下已有输出的重复编译、归档、链接动作均须为 0。根不同或基线为空即判失败。新请求的模块以及源码或 Shader 变化引起的动作单独核对。
- 在 Windows、Ubuntu、macOS 按原用例的链接模式核对迁入的正例、拒绝路径和副作用。Android、iOS 运行受影响的双模式 mobile-link。用 CTest 的非空过滤验证测试归属和准备目标。
- 后续涉及项目构建、宿主或部署行为的变更，其验收记录须同时包含 Engine Full 和受影响的 OriginGame 专项结果。
- 交接表中每个调用方有接收测试与实跑结果，或有明确废弃的旧契约。工作源码和生成的项目均应经正式消费入口使用完整 Engine。所有存活调用方完成交接后再删除原夹具。
- 单独验收目录退役：仓库中已删除 `Tests/BuildSystem/ProjectIntegration/`，构建脚本、测试、生成的项目及现行操作说明对旧路径的引用数为零。
