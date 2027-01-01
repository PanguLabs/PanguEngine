#include "../Asset/EditorStageFixture.h"
#include "../Asset/RenderFixture.h"
#include <AssetLoader.h>
#include <AssetRef.h>
#include <AssetUpdate.h>
#include <EditorAssetAccess.h>
#include <FakeFrameBackend.h>
#include <HostOperation.h>
#include <PreviewBuildQueue.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RenderWorldFixture.h>
#include <RendererAccess.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneDrawData.h>
#include <chrono>
#include <gtest/gtest.h>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace
{
struct NotifyCounter final : UpdateParticipant
{
    unsigned Count{};
    [[nodiscard]] Status Prepare(UpdateReason /*reason*/, const PreparedPayload& /*candidate*/) noexcept override
    {
        return {};
    }
    void Commit() noexcept override {}
    void Abort() noexcept override {}
    [[nodiscard]] Status Notify() noexcept override
    {
        ++Count;
        return {};
    }
};

using EditorAssetFlow = EditorStage;

TEST_F(EditorAssetFlow, InputIndexEvidence)
{
    const auto indexed = Publish(1, false, false, false, 0, "input-index");
    EXPECT_TRUE(Stage.Accept(indexed, UpdateReason::kRefresh));
    EXPECT_FALSE(Stage.Accept(Publish(2, false, false, false, 0, "main"), UpdateReason::kRefresh));
}

TEST_F(EditorAssetFlow, SameFrameBoundary)
{
    editor::PreviewDelivery delivery;
    const auto deliver = [&](editor::PreviewResult result, bool current = true)
    { return delivery.Pump(Stage, std::move(result), 1, [current](const auto&) { return current; }); };
    const auto first = Publish(2, false, true);
    const auto started = deliver(first);
    ASSERT_TRUE(started && *started);
    const auto access = renderer::AcquireRenderer(Host);
    ASSERT_TRUE(access);
    auto session = access->TryBorrow();
    ASSERT_TRUE(session);
    auto& graphics = **session;
    ASSERT_TRUE(graphics.Open({}));
    engine::HostOperationReport report;
    renderer::test::View preview;
    renderer::test::View pie;
    for (auto* view : {&preview, &pie})
    {
        ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, report, graphics, *view));
        view->World->Native().entity().set(scene::SceneRenderable{
            .Mesh = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"}},
            .Material =
                {
                    .Value = {},
                    .Product = scene::ResourceProduct{.Asset = Id(5).Asset.Bytes, .Kind = "Material"},
                },
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!view->Bridge->Sync(*view->World, graphics))
        {
            ASSERT_LT(std::chrono::steady_clock::now(), deadline);
            std::this_thread::yield();
        }
    }
    using renderer::detail::RendererSessionTestAccess;
    auto& backend = RendererSessionTestAccess::FakeBackend(graphics);
    auto& manager = Stage.Assets()->Manager();
    const auto observer = std::make_shared<NotifyCounter>();
    ASSERT_TRUE(manager.AddUpdateParticipant(Id(8), observer));
    const auto& notifyCount = observer->Count;
    std::vector<int> revisions;
    std::vector<int> previewCommit;
    std::vector<int> pieCommit;
    renderer::TextureId second;
    const auto frame = [&]
    {
        const renderer::RenderView view;
        const auto draw = renderer::detail::BuildSceneDrawData(RendererSessionTestAccess::Scenes(graphics),
                                                               preview.Scene, view, pie.Scene);
        ASSERT_TRUE(draw);
        ASSERT_EQ(draw->Materials.size(), 2U);
        ASSERT_EQ(draw->Materials.front().Scene, preview.Scene);
        second = draw->Materials.back();
        ASSERT_EQ(second.Scene, pie.Scene);
        previewCommit.push_back(backend.TextureContent(draw->Materials.front()).front());
        pieCommit.push_back(backend.TextureContent(second).front());
        const auto tile = AssetRef<app::TextureAsset>(Id(8)).LoadSynchronous(manager);
        ASSERT_TRUE(tile);
        revisions.push_back(static_cast<int>(tile->Revision().value_or(0)));
    };
    ASSERT_NO_FATAL_FAILURE(frame());
    const auto next = Publish(3, false, true);
    const auto stale = deliver(next, false);
    EXPECT_TRUE(stale && !*stale);
    backend.Controls().FailReplacement = second;
    const auto rejected = deliver(next);
    ASSERT_TRUE(rejected && *rejected);
    EXPECT_FALSE(Stage.Check(Key(kTile), {}).Failures.empty());
    ASSERT_NO_FATAL_FAILURE(frame());
    backend.Controls().FailReplacement.reset();
    const auto accepted = deliver(next);
    ASSERT_TRUE(accepted && *accepted);
    ASSERT_NO_FATAL_FAILURE(frame());
    const auto repack = deliver(Publish(4, false, true, false, 3));
    ASSERT_TRUE(repack && *repack);
    ASSERT_NO_FATAL_FAILURE(frame());
    const auto rollback = deliver(first);
    ASSERT_TRUE(rollback && *rollback);
    ASSERT_NO_FATAL_FAILURE(frame());
    EXPECT_EQ(previewCommit, pieCommit);
    EXPECT_EQ(previewCommit, (std::vector<int>{2, 2, 3, 3, 2}));
    EXPECT_EQ(revisions, (std::vector<int>{1, 1, 2, 2, 3}));
    EXPECT_EQ(notifyCount, 2U);
    ASSERT_TRUE(manager.RemoveUpdateParticipant(Id(8), observer));
    for (auto* view : {&preview, &pie})
    {
        ASSERT_TRUE(view->Bridge->Detach(graphics));
        ASSERT_TRUE(graphics.DestroyScene(view->Scene));
        view->World.Release();
        view->Bridge.Release();
        ASSERT_TRUE(Host.BeginCloseScope(view->Scope, report));
        ASSERT_TRUE(Host.TryFinishCloseScope(view->Scope, report));
    }
    ASSERT_TRUE(graphics.Close());
}
} // namespace
} // namespace pg::asset::test
