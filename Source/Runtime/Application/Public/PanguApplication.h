#pragma once

#if __has_include(<PanguApplicationExport.h>)
#include <PanguApplicationExport.h>
#else
#define PG_APPLICATION_API
#endif
#include <RenderScene.h>   // IWYU pragma: export
#include <RendererTypes.h> // IWYU pragma: export
#include <Result.h>        // IWYU pragma: export

#include <array>
#include <cstdint>
#include <string_view>

namespace pg::engine
{
class EngineHost;
}

namespace pg::ecs
{
class World;
}

namespace pg::app
{
class WorldRenderScene;
using renderer::FrameResult;
using renderer::LinearColor;
using renderer::TriangleVertex;
// 仅由选择 INDEXED_MESH 的消费目标定义，供设备打开及重开时借用。
extern const renderer::IndexedQuad kIndexedQuad;

enum class LoopControl : std::uint8_t
{
    kContinue,
    kStop,
};

namespace detail
{
class GraphicsApplication;
}

// 只在帧回调期间借用，操作由窗口线程串行执行。
class PG_APPLICATION_API GraphicsContext final
{
public:
    GraphicsContext(const GraphicsContext&) = delete;
    GraphicsContext& operator=(const GraphicsContext&) = delete;
    GraphicsContext(GraphicsContext&&) = delete;
    GraphicsContext& operator=(GraphicsContext&&) = delete;
    ~GraphicsContext() = default;

    [[nodiscard]] Result<renderer::SceneId> CreateScene() noexcept;
    [[nodiscard]] Status SyncWorldScene(WorldRenderScene& bridge, ecs::World& world) noexcept;
    [[nodiscard]] Status DestroyScene(renderer::SceneId scene) noexcept;
    [[nodiscard]] Result<renderer::MeshId> LoadMesh(renderer::SceneId scene, std::string_view key) noexcept;
    [[nodiscard]] Result<renderer::TextureId> LoadTexture(renderer::SceneId scene, std::string_view key) noexcept;
    [[nodiscard]] Result<renderer::MaterialId> CreateMaterial(renderer::SceneId scene,
                                                              renderer::TextureId texture) noexcept;
    [[nodiscard]] Result<renderer::InstanceId> AddInstance(renderer::SceneId scene,
                                                           const renderer::InstanceDesc& desc) noexcept;
    [[nodiscard]] Status UpdateInstance(renderer::SceneId scene, renderer::InstanceId instance,
                                        const renderer::InstanceDesc& desc) noexcept;
    [[nodiscard]] Status RemoveInstance(renderer::SceneId scene, renderer::InstanceId instance) noexcept;
    [[nodiscard]] Status Release(renderer::SceneId scene, renderer::MeshId mesh) noexcept;
    [[nodiscard]] Status Release(renderer::SceneId scene, renderer::TextureId texture) noexcept;
    [[nodiscard]] Status Release(renderer::SceneId scene, renderer::MaterialId material) noexcept;
    [[nodiscard]] Result<FrameResult> PresentScene(renderer::SceneId scene, const renderer::RenderView& view,
                                                   LinearColor clearColor) noexcept;

    // kPresentRequested 表示 Forge 的呈现调用已返回。
    [[nodiscard]] Result<FrameResult> Present(LinearColor color) noexcept;
    [[nodiscard]] Result<FrameResult> PresentIndexedMesh(LinearColor clearColor) noexcept;
    [[nodiscard]] Result<FrameResult> PresentIndexedMesh(LinearColor clearColor,
                                                         const renderer::MeshTransform& transform) noexcept;
    // 顶点使用 X 向右、Y 向上的裁剪空间及线性 RGBA，调用返回后可立即修改。
    [[nodiscard]] Result<FrameResult> PresentTriangle(LinearColor clearColor,
                                                      const std::array<TriangleVertex, 3>& vertices) noexcept;
    // 清理现有会话后显式重开。成功后下一次 Present 重新挂接当前 Surface。
    // 保留场景逻辑引用。场景恢复失败后可在后续回调中维护场景并显式重试。
    [[nodiscard]] Status ReopenGraphics() noexcept;
    // 场景的逻辑资源仍可维护，成功重开前不提交窗口绘制。
    [[nodiscard]] bool IsGraphicsRecoveryPaused() const noexcept;

private:
    friend class detail::GraphicsApplication;
    explicit GraphicsContext(detail::GraphicsApplication& app) noexcept;
    detail::GraphicsApplication& App;
};

[[nodiscard]] Result<LoopControl> OnFrame(GraphicsContext& graphics) noexcept;

// Host 已启动。返回前释放工具持有的借用与在途工作，由入口完成 Host 关闭。
[[nodiscard]] Status RunTool(engine::EngineHost& host) noexcept;
} // namespace pg::app
