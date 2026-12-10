# 渲染接入原则

图形与渲染功能以仓库固定的 The Forge v1.63 的公开接口和实现为准。PanguEngine 自定要求超出该版本的公开能力时，直接取消。接入验收依据公开接口可观察的结果和适用的平台契约。[Renderer 接入规格](../../docs/superpowers/specs/2026-11-20-renderer-forge-igraphics-design.md)

接入前先查阅固定版本的 The Forge Samples，核对相关功能的接口用法、资源生命周期和平台处理。接入沿用 The Forge 已有机制，PanguEngine 只添加必要的适配。[The Forge Samples](../../Source/ThirdParty/TheForge/Repo/Examples_3)

## 项目场景和着色器

桌面 Game 宿主通过 `--project <Project.toml>` 选择 Modular 项目，通过 `--scene clear|triangle|indexed-mesh|mesh-transform` 选择 OriginGame 场景。省略场景名时，OriginGame 使用逐帧移动的索引四边形。场景共享同一业务模块和游戏入口。

Project 的 `Shaders/FSL/` 提供所选片元、顶点源码或列表，缺省输入取自 Engine 的 `Shaders/FSL/`。项目的 `mesh-transform.list` 选择矩阵变换着色器。构建将有效输入编译到该项目的 `CompiledShaders/<Forge平台>/`，开发态 Modular 清单 `Project.run.json` 的 `shaderRoot` 指向该集合，`shaders` 列出平台相对路径。单体桌面 Game 从本程序旁的集合读取。Apple 宿主缺少目标 SDK 的 Metal 编译器时，可独立构建原生目标；显式构建项目的着色器目标会报告缺失工具。iOS 包内布局留待移动模板确定。

Application 打开渲染设备时传入所选集合，设备重开时继续传入同一路径。缺少绘制要求的字节码时，诊断给出项目名、平台与相对文件路径。同一项目缩减编译集合时，部署按路径与内容哈希清退未改写的旧产物。用户修改的文件保留，项目绘制只读取所选集合登记的成员。共享宿主旁的 `gpu.cfg`、`gpu.data` 继续按原有位置加载。独立渲染夹具沿用程序旁的着色器布局。[Project 设计规格](../../docs/superpowers/specs/2026-11-28-pangu-project-design.md)

## 首个三角形

公开的 `GraphicsContext::PresentTriangle` 在同一帧清除颜色附件、使用 Project 提供的三个顶点绘制并请求呈现。顶点使用 X 向右、Y 向上的裁剪空间和线性 RGBA。借用持续到调用返回。位置或颜色包含 NaN 或无穷大时在取图前返回可恢复错误。`Present(LinearColor)` 继续提供清屏入口。图形接口尚未冻结。[设计规格](../../docs/superpowers/specs/2026-11-25-renderer-first-triangle-design.md)

使用三角形的 Project 通过 `pangu_add_application(... TRIANGLE_SHADERS ...)` 显式启用 Forge FSL 资源。桌面独立部署从可执行文件旁的 `CompiledShaders/<平台>/` 加载。Android 的 OriginGame APK 将 `CompiledShaders/ANDROID_VULKAN/` 按 Gradle 变体和链接模式打包，Forge 通过 `PathStatement.txt` 挂载资源。原生链接与字节码生成可独立验收。[测试工具链说明](../../Tests/Toolchain/README.md)

Windows D3D12 和 Linux Wayland Vulkan 使用独立 Project 验证同一交换链代次内的顶点位置及插值变化、窗口调整后的继续绘制和正常退出。Android Vulkan 验证两个链接模式的 APK、窗口撤销及重建、恢复绘制、SurfaceFlinger 实际呈现和 Activity 销毁。macOS Metal 与 iOS Metal 已完成真实绘制链路的原生编译及最终链接。Apple 宿主当前缺少 `metal` 编译器，macOS 还缺少 Metal 设备及取色权限，实际 Metal 字节码和设备呈现待验。[首轮平台验收](../../docs/superpowers/plans/2026-11-25-renderer-first-triangle.md#首轮平台验收)

## 静态索引四边形

图形 Project 可通过 `pangu_add_application(... INDEXED_MESH TRIANGLE_SHADERS ...)` 接入静态索引四边形，在 Project 中定义 `pg::app::kIndexedQuad` 提供四个顶点和六个 16 位索引。Renderer 在设备打开时上传这对缓冲。`GraphicsContext::PresentIndexedMesh` 逐帧绑定缓冲并呈现；普通 resize 保留几何，完整重开设备时从同一份 Project 数据重新上传。[索引绘制规格](../../docs/superpowers/specs/2026-11-25-renderer-indexed-mesh-design.md)

## 索引网格逐帧变换

应用目标用 `INDEXED_MESH MESH_TRANSFORM_SHADERS` 启用几何和变换着色器，在每帧调用 `PresentIndexedMesh(clearColor, transform)`。传入的 `pg::renderer::MeshTransform::Elements` 以列为序保存 16 个有限浮点数，作用于列向量 `(x,y,0,1)ᵀ`，输出包含齐次 w。Renderer 在上一条 GPU 命令完成后更新矩阵缓冲，继续使用设备上的静态顶点及索引。单参数入口仍使用原有 Graph 着色器。运行时 API 尚未冻结。[设计规格](../../docs/superpowers/specs/2026-11-26-renderer-mesh-transform-design.md) · [平台验收进度](../../docs/superpowers/plans/2026-11-26-renderer-mesh-transform.md)
