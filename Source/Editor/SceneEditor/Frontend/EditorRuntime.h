#pragma once

#include <Error.h>
#include <OverlayDraw.h>
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>
#include <ScopeIdentity.h>
#include <optional>

namespace pg::app::detail
{
class DesktopSurface;
}

namespace pg::renderer
{
class RendererSession;
}

namespace pg::editor
{
class EditorAssetIndex;
class EditorPanels;
struct EditorProject;
void RefreshEditorAssets(const EditorProject& project, EditorAssetIndex& assets, EditorPanels& panels);

// 绘制数据借用自当前编辑器帧，只能在下一次推进前提交一次。
struct EditorFrame
{
    module::ScopeHandle World;
    std::optional<renderer::SceneId> Drawable;
    renderer::RenderView View;
    renderer::OverlayDraw Draw;
};

class EditorRuntime final
{
public:
    struct State;
    explicit EditorRuntime(State& state)
        : Data(state)
    {
    }
    EditorRuntime(const EditorRuntime&) = delete;
    EditorRuntime& operator=(const EditorRuntime&) = delete;
    EditorRuntime(EditorRuntime&&) = delete;
    EditorRuntime& operator=(EditorRuntime&&) = delete;
    ~EditorRuntime() = default;

    // 空帧表示已确认关闭。呈现失败由运行时安排恢复。
    [[nodiscard]] Result<std::optional<EditorFrame>> NextFrame();
    [[nodiscard]] std::optional<renderer::FrameResult> Present(const EditorFrame& prepared);
    [[nodiscard]] renderer::RendererSession& Session();
    [[nodiscard]] app::detail::DesktopSurface& Surface();
    void RequestRestart();

private:
    void RetryGraphics(const Error& error);
    void ApplyActions(renderer::FrameResult frame);
    State& Data;
};

// 宿主负责驱动帧循环，窗口、文档和渲染器借用由 RunSceneEditor 统一管理。
[[nodiscard]] pg::Status RunEditorLoop(EditorRuntime& runtime);
} // namespace pg::editor
