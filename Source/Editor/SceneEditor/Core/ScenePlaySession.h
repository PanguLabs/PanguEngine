#pragma once

#include <ModuleIdentity.h>
#include <Result.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <cstdint>
#include <memory>

namespace pg::ecs
{
class World;
}

namespace pg::engine
{
class EngineHost;
struct HostOperationReport;
} // namespace pg::engine

namespace pg::editor
{
class SceneWorkspace;
class EditorAssetIndex;

// 编辑器主线程使用。宿主与工作区的寿命覆盖会话。
// ClosePreview 可重试。析构时仍未关闭的作用域由宿主 Shutdown 排空。
class ScenePlaySession final
{
public:
    ScenePlaySession();
    ~ScenePlaySession();
    ScenePlaySession(const ScenePlaySession&) = delete;
    ScenePlaySession& operator=(const ScenePlaySession&) = delete;
    ScenePlaySession(ScenePlaySession&&) = delete;
    ScenePlaySession& operator=(ScenePlaySession&&) = delete;

    [[nodiscard]] pg::Status OpenPreview(engine::EngineHost& host, SceneWorkspace& workspace, scene::AssetId root,
                                         scene::SceneReport& report, module::ModuleId project = {});
    [[nodiscard]] pg::Status RefreshPreview(scene::SceneReport& report);
    [[nodiscard]] pg::Status ClosePreview(engine::HostOperationReport& report);
    [[nodiscard]] pg::Status RequestPlay();
    [[nodiscard]] pg::Status RequestPlay(scene::SceneRecipe recipe, std::uint64_t revision);
    [[nodiscard]] const EditorAssetIndex* AuthorIndex() const noexcept;
    [[nodiscard]] SceneWorkspace* Workspace() const noexcept;
    [[nodiscard]] scene::AssetId Root() const noexcept;
    [[nodiscard]] pg::Status PumpPlay(scene::SceneReport& report);
    [[nodiscard]] pg::Status StopPlay(engine::HostOperationReport& report);
    [[nodiscard]] bool HasPlay() const noexcept;

    [[nodiscard]] const scene::SceneReport& PreviewReport() const noexcept;
    [[nodiscard]] std::uint64_t PreviewRevision() const noexcept;
    [[nodiscard]] module::ScopeAccess<ecs::World> PreviewWorld() const noexcept;
    [[nodiscard]] module::ScopeAccess<ecs::World> PlayWorld() const noexcept;
    [[nodiscard]] pg::Result<scene::EntityRef> FindPreview(const scene::ResolvedTarget& target) const noexcept;
    [[nodiscard]] pg::Result<scene::EntityRef> FindPlay(const scene::ResolvedTarget& target) const noexcept;

private:
    friend class SceneWorkspace;
    void WorkspaceChanged();

    struct State;
    std::unique_ptr<State> Data;
};
} // namespace pg::editor
