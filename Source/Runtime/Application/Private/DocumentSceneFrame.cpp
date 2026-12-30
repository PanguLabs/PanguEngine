#include <DocumentSceneFrame.h>

#include <AssetError.h>
#include <EcsError.h>
#include <Error.h>
#include <PanguApplication.h>
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>
#include <cstdio>
#include <expected>
#include <print>

namespace pg::app
{
namespace
{
[[nodiscard]] bool RetrySync(Error error, bool synced) noexcept
{
    if (error.Domain() == asset::kAssetErrorDomain)
    {
        // 尚未齐备时等待下一帧。首次必需资源失败须交还启动方，已有画面时只暂停视图。
        // 同步会重新读取 World，缓存的读取故障仅由宿主显式恢复。
        return error == asset::MakeAssetError(asset::AssetError::kBusy) ||
               (synced && error != asset::MakeAssetError(asset::AssetError::kClosed) &&
                error != asset::MakeAssetError(asset::AssetError::kInvalidHandle));
    }
    if (error.Domain() != renderer::kRendererErrorDomain)
    {
        return synced && error.Domain() == ecs::kEcsErrorDomain;
    }
    switch (renderer::GetRendererCause(error))
    {
    case renderer::RendererError::kBusy:
    case renderer::RendererError::kAssetUploadFailed:
        return true;
    case renderer::RendererError::kInvalidReference:
    case renderer::RendererError::kInvalidAsset:
    case renderer::RendererError::kAssetNotFound:
        return synced;
    default:
        return false;
    }
}
} // namespace

Result<DocumentFrameResult> DocumentSceneFrame::Draw(GraphicsContext& graphics, WorldRenderScene& bridge,
                                                     ecs::World& world, renderer::SceneId scene,
                                                     bool requestReopen) noexcept
{
    // 首次同步先登记资源。恢复暂停后，由下一次请求重新建设备。
    const bool reopen = Synced && requestReopen && !ReopenRequestSeen;
    ReopenRequestSeen = Synced && requestReopen;
    bool reopened = false;
    if (reopen)
    {
        const auto opened = graphics.ReopenGraphics();
        if (!opened)
        {
            if (!graphics.IsGraphicsRecoveryPaused())
            {
                return std::unexpected(opened.error());
            }
            std::println(stderr, "Document scene recovery paused: domain={:x} code={}", opened.error().Domain().Value(),
                         opened.error().Code());
        }
        reopened = opened.has_value();
    }
    const auto synced = graphics.SyncWorldScene(bridge, world);
    if (!synced && !RetrySync(synced.error(), Synced))
    {
        return std::unexpected(synced.error());
    }
    Synced = Synced || synced.has_value();
    if (!synced || graphics.IsGraphicsRecoveryPaused())
    {
        return DocumentFrameResult{.Frame = FrameResult::kSkipped, .Reopened = reopened};
    }
    constexpr renderer::RenderView kView{
        .WorldToClip = {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
    };
    return graphics.PresentScene(scene, kView, {.A = 1.0F})
        .transform([&](FrameResult frame) { return DocumentFrameResult{.Frame = frame, .Reopened = reopened}; });
}
} // namespace pg::app
