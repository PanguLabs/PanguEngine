#pragma once

#include <PanguApplication.h>
#include <PanguApplicationExport.h>
#include <RenderScene.h>
#include <Result.h>

namespace pg::app
{
struct DocumentFrameResult
{
    FrameResult Frame;
    bool Reopened{};
};

// 桥接场景帧在可恢复错误期间继续同步 World，并等待下一次显式设备重开。
class PG_APPLICATION_API DocumentSceneFrame final
{
public:
    [[nodiscard]] Result<DocumentFrameResult> Draw(GraphicsContext& graphics, WorldRenderScene& bridge,
                                                   ecs::World& world, renderer::SceneId scene,
                                                   bool requestReopen) noexcept;

private:
    bool Synced{};
    bool ReopenRequestSeen{};
};
} // namespace pg::app
