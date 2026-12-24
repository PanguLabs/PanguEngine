# ECS 与 flecs 集成

> 状态：Partially Frozen（首版 World 生命周期、原生借用和链接契约已确认并交付，Public C++ API/ABI 未冻结）。
> 更新：2026-12-13

## 已确认的方向

- ECS 采用 flecs，由独立 Runtime Module 管理引擎集成和 World 生命周期。
- 参考与首版接入基线为用户指定的 `v4.2.0`，固定提交见首版规格。
- 业务保留 flecs 原生类型、组件操作和强类型查询，接受依赖升级后的统一重编；不要求完整封装独立后端 API。
- 新代码直接包含 `<flecs.h>`，使用 `flecs::entity`、`flecs::query<T>` 等原生 API。使用兼容别名 `pg::flecs` 时才包含 `<PanguFlecs.h>`。Pangu 集成接口位于 `pg::ecs`。
- World 存活期间保护登记代码的提供方；先安全销毁 World，再允许卸载相关代码。保留 World 的 Gameplay 热卸载不属于首版。

实现遵循 [ThirdParty 边界](../foundation/third-party.md)、[Service](../core/service.md)、[Scope/Module 生命周期](../core/module-api.md)和[内存所有权](../core/memory-management.md)。

## 首版行为与实施边界

应用链接 `Pangu::ECS` 并通过 `HostStartupConfig::AdditionalResidentQueries` 接纳 `pg::ecs::QueryEcsModule`。每个 World Scope 由工厂拥有一个 `pg::ecs::World`，装配宿主统一的 World 声明。组件由定义方先登记，跨模块消费方在访问的每个 World 显式绑定并保留既有 Hooks。绑定依赖同一 World 内的组件身份，组件 ID 不跨 World 使用。

应用使用 `pg::ecs::AcquireWorld` 精确查询所属宿主的 World Scope，成功 `TryBorrow` 后才能经 `Native()` 访问 `flecs::world&`。原生 World 始终归 Scope 所有。Query、Iterator、原生 World 副本及组件引用须在相应 Borrow 内使用并按原生生命周期规则释放。缓存 Query 的持有方在等待关闭前先销毁 Query，再释放 Borrow。实体值可保存，使用时须重新借用同一有效 World。

应用主线程串行登记、访问并显式调用 `Progress`。步长以秒计，必须有限且大于零，且转换为原生步长后仍为正值。成功返回 `false` 表示本次收到了 quit。运行系统、遍历和回调期间禁止重入 Scope/Host 关闭。所有配置保留上游常规断言。

整体关闭先停止新业务接纳，再排空本宿主全部 World，包括装配失败但尚未退休的 World。父 Context/Host 在此阶段仍维持原实例，Module 保持其原生持有，直到组件析构、回调和原生 World 销毁返回。业务代码驻留由宿主统一维护。只要仍有 World Borrow 或清理错误，宿主保留关闭阶段并允许重试。[ECS World 首版规格](../../docs/superpowers/specs/2026-11-17-ecs-world-design.md)

Windows、WSL Linux、macOS 验收两种链接模式下的实际运行，其中 Modular 核对真实共享 flecs 和业务模块卸载顺序。Android/iOS ARM64 双模式通过真实宿主链接及目标产物检查。设备运行、打包、签名和设备上的动态库卸载待验证。[ECS 测试入口](../../Tests/ECS/README.md) · [最终验收](../../docs/superpowers/plans/2026-11-18-ecs-world.md#ecs-交付验收)

## 场景实例与安全点

每个 World 持有一个 `pg::scene::SceneGraph`。主线程在 World 的有效借用期内通过 `World::Scenes()` 提交场景请求。`World::Progress()` 在本次原生系统遍历结束后处理队列。暂停模拟的宿主可在原生遍历和回调结束后显式调用 `Flush()`。安全点按接纳顺序处理本轮开始时已在队列里的请求，逐条提交并通知。订阅者提出的新请求留到下一安全点。[场景接口](../../Source/Runtime/ECS/Public/SceneGraph.h)

`LoadScene` 以一个 `InstanceRecipe` 为提交单位。可失败的组件准备在原生图外完成，提交前复核资源和引用目标。成功发布整实例后，普通 flecs 查询即可读取其根、节点与组件。静态跨实例引用由调用方传入本次组合的放置到已发布实例的映射，动态绑定则按内容声明的键指定实例和节点。同资产的多个实例有各自的根和身份。[组件适配器](../../Source/Runtime/ECS/Public/SceneComponentBinding.h) · [加载验收](../../Tests/SceneGraph/LoadTests.cpp)

`EntityRef` 同时保存 World 身份、完整 flecs ID 和 World 为该实体签发的非零序号。原生槽和代次重复使用后，旧引用仍然失效。使用对象前通过所属 World 的 `SceneGraph::Resolve()` 解析。`BeginCloseScope` 关闭该 World 的请求接纳，尚待执行的票据从此可读到取消结果，已完成票据保留原结果。读取票据无需重新借用 World。[请求验收](../../Tests/SceneGraph/RequestTests.cpp) · [SceneGraph 实施与验收记录](../../docs/superpowers/plans/2026-12-13-ecs-scene-graph.md)

## 场景归属与空间参照

`ChildOf` 决定场景归属。`Transfer` 将存活子树转交给另一个实例，保留原有 `EntityRef`，并移除旧实例的放置查找键。`Retain` 为指定持有方生成独立的驻留令牌。单实例卸载被阻止时，结果包含仍在持有它的各方。释放令牌后，调用方可重新请求卸载。

空间节点用完整仿射矩阵表示局部姿态。`Attach` 可指定其他实体作为空间参照，跟随者继续属于自己的场景。默认挂接、解挂和换父保留当时的世界姿态，无法表示时，主动请求失败并保留旧状态。若挂点因卸载或销毁而消失，跟随者保持世界姿态。原父级暂时无法表达该姿态时，跟随者以 World 为参照，可继续移动。之后恢复继承时使用恢复当时的位置。编辑和渲染可用 `WorldTransform` 查询最终矩阵。[层级与变换验收](../../Tests/SceneGraph/HierarchyTests.cpp)

## 场景内容与 Cook

Project 在 `Project.toml` 的 `[assets]` 中通过 `scenes` 和 `prefabs` 声明资产。每项包含持久 `id` 和相对于 `Assets/` 的 `path`。可选的 `sceneSchema` 指向项目自定义组件的字段描述文件。Cook 和 Editor 以相同规则规范化三个清单字段，接受 `./` 和反斜杠，解析后的物理路径仍须位于项目的 `Assets/` 内。构建一个场景时，宿主 `PanguBuildTool scene-cook` 按该根实际读取的依赖构建 Recipe。编辑器通过 `Pangu::ECS` 调用同一份文档解码与 Prefab 合成代码，宿主在独立目标 `PanguSceneCookCore` 中编译这组源码。[Docking 清单示例](../../Tests/SceneGraph/Fixtures/Docking/Project.toml)

发布后的映射保留场景逻辑键。例如，`Scenes/dock.scene.json` 对应部署包中的 `Scenes/dock.scene.recipe`。运行时对映射声明的 Recipe 调用 `DecodeRecipe`，声明成员缺失或损坏时启动失败。其他 `--scene` 值原样交给 Game 入口。源 Prefab 的失效覆盖可保留在编辑文档里，受其影响的场景在修复前无法生成新的 Cook 产物。[Cook 和增量部署验收](../../Tests/BuildTools/PanguBuildTool/SceneCookTests.cmake)

部署既有包时，原始 `Assets/`、`Config/` 成员按目标卷的实际目录项判断拼写冲突。大小写敏感卷可以同时保留两种不同的原始目录名。在同一物理目录项上迁移拼写时，发布器检查原归属记录与内容，保留可恢复的旧成员直至编译资源发布成功。冲突的用户文件会阻止本次迁移。编译资源仍使用清单的跨平台逻辑键规则。[包资源迁移验收](../../Tests/BuildTools/PanguBuildTool/PackageResourceTests.cmake)

桌面 Modular Editor 接受 `--project <Project.toml> --play-scene <场景逻辑键>`。编辑事务提交或撤销后，预览按放置和节点身份更新。发起试玩时，从当时已提交的内存文档合成独立 World。正常 Game 使用 `--scene <场景逻辑键>` 选择部署成员，两条路径共用 `LoadSceneRecipe`。已发布实例的映射由本次加载持有，其他加载同一资产所得的实例各自独立。[试玩验收](../../Tests/SceneGraph/PlayTests.cpp) · [部署包验收](../../Tests/SceneGraph/ProjectScene.cmake)

Windows Modular Editor 也可用 `--project <Project.toml> --edit-scene [<场景逻辑键>]` 打开交互窗口。资源浏览器可发现项目 `Assets/` 内未登记的场景。作者文档的打开、刷新和保存使用源文件与已有编译资源映射。缺少编译资源时，窗口给出诊断，作者仍可编辑场景并保存。补齐资源由项目显式构建完成。[实窗验收](../../Tests/SceneGraph/README.md)

桌面编辑宿主共用 [Core](../../Source/Editor/SceneEditor/Core/) 静态库 `PanguSceneEditorCore`，由它管理作者文档、编辑事务、预览和试玩 World。Windows、Ubuntu Wayland 和 macOS 共用 [Frontend](../../Source/Editor/SceneEditor/Frontend/) 静态库 `PanguSceneEditorFrontend`。Frontend 依赖 Core，负责窗口、输入、停靠面板和渲染同步。无窗口测试可单独链接 Core。

### 项目场景准备

Game Module 在登记阶段可调用 `pg::scene::DeclareSceneWorldPreparation`。Editor CLI 使用 `Project.run` 中已激活的 Game Module 身份。使用公开编辑会话时，把该 ModuleId 传给 `ScenePlaySession::OpenPreview`。项目可以省略声明，只包含内置组件的调用者也可以省略 ModuleId。[场景准备接口](../../Source/Runtime/ECS/Public/SceneWorldPreparation.h)

Preview、Play 和独立 Game 的 World 各自在 Scope 开放借用后调用一次 `Prepare`，用于登记该 World 的原生组件和场景适配器，也可提前发布项目的动态目标。`Bind` 读取当前组合，按实例放置路径提供指向本 World 已发布对象的外部绑定。每个绑定组必须对应当前 Recipe 的一个放置，每个放置最多一组。首次预览、预览刷新、试玩加载和 Game 文档加载各对当前 Recipe 求值。通过 World 持有临时状态，预览编辑和试玩进度各自隔离。必需目标缺席时，加载报告仍标记未解析的字段。

Game 先调用业务 `Start`，沿用 `UsesWorld` 的按需创建判定，选中已部署 Recipe 时一定创建 World。`BindWorld` 继续交付业务对已建立 World 的访问，如渲染桥接。随后才执行项目 `Prepare`，并在文档加载前执行 `Bind`。只通过 `UsesWorld` 创建的非文档 World 同样执行 `Prepare`。

两个场景回调都在项目资源与 World 的借用期内同步调用。宿主在所有 World 退休并完成原生析构前保持项目 Module 驻留，覆盖准备阶段登记的适配器及原生 Hook。可独立卸载的 provider 继续使用 `ModuleCodePin` 管理代码驻留。会话关闭尚待资源排空时可重试 `ClosePreview`，会话析构后仍由存活的 EngineHost 持有未退休的 Scope。Editor CLI 在默认关闭预算内间隔重试 Busy，超时报告 Busy 并交由 EngineHost 的 Shutdown 继续排空。[EngineHost 关闭契约](../core/engine-host.md) · [项目适配器夹具](../../Tests/SceneGraph/Fixtures/Docking/DockingProject.h)
