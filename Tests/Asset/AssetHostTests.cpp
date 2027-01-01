#include "Deployment/AssetSourceAdapter.h"
#include "Deployment/Entry.h"
#include "ProjectHost.h"
#include "ProjectSelection.h"
#include "StageStartup.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <InputModule.h>
#include <MappingAsset.h>
#include <ModuleError.h>
#include <RenderAssets.h>
#include <RendererModule.h>
#include <ScopeAccess.h>
#include <WorldAccess.h>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace pg::project::test
{
namespace
{
std::uint64_t LeaseCount(const asset::DrainReport& report)
{
    return std::accumulate(report.Blockers.begin(), report.Blockers.end(), std::uint64_t{},
                           [](auto count, const auto& blocker) { return count + blocker.Count; });
}

void CheckForgeProducts(std::string_view target, std::string_view encoding)
{
    const DeploymentRequest request{
        .Identity = {.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = std::string(target)},
        .Entry = "Current.json",
    };
    std::string diagnostic;
    auto view = OpenStageView("Published", request, deployment::Layout::kBundle, diagnostic);
    ASSERT_TRUE(view) << diagnostic;
    auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    const auto* texture = source->FindKey("/Game/Textures/brick.png");
    const auto* material = source->FindKey("/Game/Materials/brick.material");
    const auto* mesh = source->FindKey("/Game/Meshes/wall.gltf");
    ASSERT_TRUE(texture && material && mesh);
    EXPECT_EQ(texture->Encoding, encoding);
    engine::EngineHost host;
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    engine::HostOperationReport report;
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto left = host.CreateWorld(*context, report);
    const auto right = host.CreateWorld(*context, report);
    ASSERT_TRUE(left && right);
    ASSERT_NE(*left, *right);
    constexpr auto kLimit = 16ULL * 1024U * 1024U;
    auto assets = app::OpenHostAssets(host, *source, {.Resident = kLimit, .Soft = {}});
    ASSERT_TRUE(assets);
    auto& manager = (*assets)->Manager();
    const asset::AssetRef<app::TextureAsset> color(texture->Id);
    const auto opened = manager.Inspect();
    EXPECT_EQ(opened.Domain, host.HostScope().Domain);
    EXPECT_EQ(opened.ResidentBytes, 0U);
    EXPECT_EQ(opened.PhysicalReads, 0U);
    unsigned calls{};
    unsigned lateCalls{};
    std::weak_ptr<int> pendingCallback;
    {
        const auto one = manager.OpenClient();
        const auto two = manager.OpenClient();
        ASSERT_TRUE(one && two);
        const auto first = color.LoadAsync(manager, {.Client = *one, .Completion = [&calls] noexcept { ++calls; }});
        const auto second = color.LoadAsync(manager, {.Client = *two, .Completion = [&calls] noexcept { ++calls; }});
        ASSERT_TRUE(first && second);
        const auto firstReport = first->InspectItem(0);
        const auto secondReport = second->InspectItem(0);
        ASSERT_TRUE(firstReport && secondReport);
        const auto hostDomains = std::set{firstReport->Domain, secondReport->Domain, host.HostScope().Domain}.size();
        EXPECT_EQ(hostDomains, 1U);
        EXPECT_NE(firstReport->Batch, 0U);
        EXPECT_EQ(firstReport->Batch, opened.InitialBatch);
        EXPECT_EQ(firstReport->Batch, secondReport->Batch);
        auto preview = color.LoadSynchronous(manager);
        ASSERT_TRUE(preview);
        ASSERT_TRUE(manager.Pump(8));
        EXPECT_EQ(calls, 2U);
        EXPECT_EQ(manager.Inspect().Requests, 2U);
        const auto visible = preview->Borrow();
        ASSERT_TRUE(visible);
        {
            const auto value = first->Get<app::TextureAsset>();
            ASSERT_TRUE(value);
            const auto borrow = value->Borrow();
            ASSERT_TRUE(borrow);
            EXPECT_EQ(borrow->Get(), visible->Get());
        }
        ASSERT_TRUE(manager.CloseClient(*one));
        ASSERT_TRUE(host.BeginCloseScope(*left, report));
        ASSERT_TRUE(host.TryFinishCloseScope(*left, report));
        EXPECT_FALSE(first->IsActive());
        EXPECT_TRUE(second->IsActive());
        EXPECT_EQ(manager.Inspect().Requests, 1U);
        auto transferred = second->Get<app::TextureAsset>();
        ASSERT_TRUE(transferred);
        const auto held = transferred->Borrow();
        ASSERT_TRUE(held);
        EXPECT_EQ(held->Get(), visible->Get());
        ASSERT_TRUE(manager.CloseClient(*two));
        ASSERT_TRUE(host.BeginCloseScope(*right, report));
        ASSERT_TRUE(host.TryFinishCloseScope(*right, report));
        // 截至此处只加载一张共享纹理，独立的输入索引不经过产品管理器。
        const auto shared = manager.Inspect();
        ASSERT_EQ(shared.Holders.size(), 1U);
        EXPECT_EQ(shared.Holders.front().Id, texture->Id);
        EXPECT_EQ(shared.External, 2U);
        EXPECT_EQ(shared.Borrows, 2U);
        EXPECT_EQ(shared.Requests, 0U);
        const auto sharedPhysicalReads = shared.PhysicalReads;
        const auto sharedHashChecks = shared.HashChecks;
        const auto sharedCpuReservations = shared.CpuReservations;
        EXPECT_EQ(sharedPhysicalReads, 1U);
        EXPECT_EQ(sharedHashChecks, 1U);
        EXPECT_EQ(sharedCpuReservations, 1U);
        EXPECT_EQ(shared.Decodes, 1U);
        EXPECT_EQ((*held)->Width, 16U);
        EXPECT_EQ((*held)->Height, 16U);
        EXPECT_EQ((*held)->Pixels().size(), 16U * 16U * 4U);
        auto surface = asset::AssetRef<app::MaterialAsset>(material->Id).LoadSynchronous(manager);
        ASSERT_TRUE(surface);
        const auto bound = surface->Borrow();
        ASSERT_TRUE(bound);
        EXPECT_EQ((*bound)->BaseColor.GetProductId(), texture->Id);
        EXPECT_EQ((*bound)->BoundTexture, held->Get());
        auto geometry = asset::AssetRef<app::MeshAsset>(mesh->Id).LoadSynchronous(manager);
        ASSERT_TRUE(geometry);
        const auto wall = geometry->Borrow();
        ASSERT_TRUE(wall);
        EXPECT_EQ((*wall)->DrawCount, 3U);
        EXPECT_EQ((*wall)->IndexCount, 12U);
        EXPECT_EQ((*wall)->VertexCount, 18U);
        EXPECT_EQ((*wall)->Positions().size(), 18U * 12U);
        EXPECT_EQ((*wall)->Texcoords().size(), 18U * 4U);
        const auto all = manager.Inspect();
        EXPECT_EQ(all.PhysicalReads, 3U);
        EXPECT_EQ(all.HashChecks, 3U);
        EXPECT_EQ(all.CpuReservations, 3U);
        EXPECT_EQ(all.Decodes, 3U);
        EXPECT_EQ(all.Dependencies, 1U);
        EXPECT_GT(all.ResidentBytes, 0U);
        EXPECT_LE(all.PeakBytes, kLimit);
        testing::Test::RecordProperty("peakBytes", std::to_string(all.PeakBytes));
        const auto client = manager.OpenClient();
        ASSERT_TRUE(client);
        auto marker = std::make_shared<int>();
        pendingCallback = marker;
        const auto late = color.LoadAsync(
            manager,
            {.Client = *client, .Completion = [capture = std::move(marker), &lateCalls] noexcept { ++lateCalls; }});
        ASSERT_TRUE(late);
        ASSERT_FALSE(pendingCallback.expired());
        asset::DrainReport busy;
        const auto closed = manager.TryClose(busy);
        ASSERT_FALSE(closed);
        EXPECT_EQ(closed.error(), asset::MakeAssetError(asset::AssetError::kBusy));
        EXPECT_GT(LeaseCount(busy), 0U);
    }
    asset::DrainReport drained;
    ASSERT_TRUE(manager.TryClose(drained));
    const auto closed = manager.Inspect();
    const auto leasesAfterClose = LeaseCount(drained);
    const auto callbacksAfterClose = pendingCallback.use_count();
    EXPECT_EQ(leasesAfterClose, 0U);
    EXPECT_EQ(callbacksAfterClose, 0U);
    EXPECT_EQ(calls, 2U);
    EXPECT_EQ(lateCalls, 0U);
    EXPECT_TRUE(closed.Holders.empty());
    EXPECT_EQ(closed.ResidentBytes, 0U);
    EXPECT_EQ(closed.ReservedBytes, 0U);
    assets->reset();
    ASSERT_TRUE(CloseProjectHost(host));
}

TEST(AssetHost, ForgeDds) { CheckForgeProducts("windows-x64-debug", "dds"); }

TEST(AssetHost, ForgeKtx) { CheckForgeProducts("android-arm64-debug", "ktx"); }

void WaitForLoad(asset::AssetManager& manager, const asset::AssetLoadHandle& load)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!load.IsComplete())
    {
        ASSERT_TRUE(load.IsActive());
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        ASSERT_TRUE(manager.Pump(8));
        std::this_thread::yield();
    }
}

TEST(AssetHost, ReopenSameSource)
{
    const DeploymentRequest request{
        .Identity = {.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = "windows-x64-debug"},
        .Entry = "Current.json",
    };
    std::string diagnostic;
    auto view = OpenStageView("Published", request, deployment::Layout::kBundle, diagnostic);
    ASSERT_TRUE(view) << diagnostic;
    auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    const auto* mapping = source->FindKey("/Game/input/gameplay.input");
    ASSERT_NE(mapping, nullptr);
    const asset::AssetRef<input::MappingProduct> ref(mapping->Id);
    const auto path = std::filesystem::path("Published/CompiledAssets") / mapping->Member;
    std::error_code error;
    std::filesystem::rename(path, "saved.recipe", error);
    ASSERT_FALSE(error) << error.message();

    engine::EngineHost host;
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    const asset::BudgetLimits limits{.Resident = 16ULL * 1024U * 1024U, .Soft = {}};
    asset::ClientId previous;
    asset::LoadReport failure;
    {
        auto assets = app::OpenHostAssets(host, *source, limits);
        ASSERT_TRUE(assets);
        auto& manager = (*assets)->Manager();
        const auto client = manager.OpenClient();
        ASSERT_TRUE(client);
        previous = *client;
        const auto load = ref.LoadAsync(manager, {.Client = previous});
        ASSERT_TRUE(load);
        ASSERT_NO_FATAL_FAILURE(WaitForLoad(manager, *load));
        const auto report = load->InspectItem(0);
        ASSERT_TRUE(report && report->Failure);
        ASSERT_EQ(report->Stage, asset::LoadStage::kRead);
        failure = *report;
    }
    {
        auto assets = app::OpenHostAssets(host, *source, limits);
        ASSERT_TRUE(assets);
        auto& manager = (*assets)->Manager();
        const auto client = manager.OpenClient();
        ASSERT_TRUE(client);
        EXPECT_EQ(client->Domain, previous.Domain);
        EXPECT_EQ(client->Value, previous.Value);
        EXPECT_NE(*client, previous);
        const auto load = ref.LoadAsync(manager, {.Client = *client});
        ASSERT_TRUE(load);
        ASSERT_NO_FATAL_FAILURE(WaitForLoad(manager, *load));
        const auto report = load->InspectItem(0);
        ASSERT_TRUE(report && report->Failure);
        EXPECT_EQ(report->Failure, failure.Failure);
        EXPECT_EQ(report->Batch, failure.Batch);
        EXPECT_EQ(report->Generation, failure.Generation);
        EXPECT_EQ(report->Attempt, failure.Attempt);
        EXPECT_FALSE(manager.Retry(failure, {.Client = *client}));
        EXPECT_FALSE(ref.LoadAsync(manager, {.Client = previous}));
        const std::array specs{asset::LoadSpec{.Id = mapping->Id, .Kind = mapping->Kind}};
        EXPECT_FALSE(manager.LoadBatch(specs, {.Client = previous}));

        std::filesystem::rename("saved.recipe", path, error);
        ASSERT_FALSE(error) << error.message();
        const auto retry = manager.Retry(*report, {.Client = *client});
        ASSERT_TRUE(retry);
        EXPECT_FALSE(manager.CloseClient(previous));
        ASSERT_NO_FATAL_FAILURE(WaitForLoad(manager, *retry));
        EXPECT_TRUE(retry->Get<input::MappingProduct>());
        EXPECT_TRUE(manager.CloseClient(*client));
    }
    ASSERT_TRUE(CloseProjectHost(host));
}

TEST(AssetHost, TwoWorldsOneManager)
{
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    const DeploymentRequest request{
        .Identity = {.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = "windows-x64-debug"},
        .Entry = "Current.json",
    };
    std::string diagnostic;
    auto view = OpenStageView("Published", request, deployment::Layout::kBundle, diagnostic);
    ASSERT_TRUE(view) << diagnostic;
    ASSERT_EQ(view->Entry.Startup.Mappings.size(), 1U);
    const auto mapping = view->Entry.Startup.Mappings.front();
    const asset::AssetRef<input::MappingProduct> ref({.Asset = std::bit_cast<asset::AssetId>(mapping)});
    auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    engine::EngineHost first;
    engine::EngineHost second;
    ASSERT_TRUE(StartProjectHost(first, {}, queries));
    ASSERT_TRUE(StartProjectHost(second, {}, queries));
    engine::HostOperationReport report;
    const auto context = first.CreateContext(report);
    ASSERT_TRUE(context);
    const auto left = first.CreateWorld(*context, report);
    const auto right = first.CreateWorld(*context, report);
    ASSERT_TRUE(left && right);
    EXPECT_NE(*left, *right);
    constexpr auto kLimit = 16ULL * 1024U * 1024U;
    const asset::BudgetLimits limits{.Resident = kLimit, .Soft = {}};
    EXPECT_FALSE(app::OpenHostAssets(first, *source, {.Resident = kLimit, .Hard = 1, .Soft = {}}));
    auto a = app::OpenHostAssets(first, *source, limits);
    auto b = app::OpenHostAssets(second, *source, limits);
    ASSERT_TRUE(a && b);
    const auto duplicateA = app::OpenHostAssets(first, *source, limits);
    const auto duplicateB = app::OpenHostAssets(second, *source, limits);
    ASSERT_FALSE(duplicateA);
    ASSERT_FALSE(duplicateB);
    EXPECT_EQ(duplicateA.error(), module::MakeModuleError(module::ModuleError::kDeclarationConflict));
    EXPECT_EQ(duplicateB.error(), duplicateA.error());
    const auto firstHostManagers = static_cast<unsigned>(a.has_value()) + static_cast<unsigned>(duplicateA.has_value());
    const auto secondHostManagers =
        static_cast<unsigned>(b.has_value()) + static_cast<unsigned>(duplicateB.has_value());
    EXPECT_EQ(firstHostManagers, 1U);
    EXPECT_EQ(secondHostManagers, 1U);
    auto& shared = (*a)->Manager();
    auto& isolated = (*b)->Manager();
    EXPECT_NE(&shared, &isolated);
    {
        const auto leftWorld = ecs::AcquireWorld(first, *left);
        const auto rightWorld = ecs::AcquireWorld(first, *right);
        ASSERT_TRUE(leftWorld && rightWorld);
        auto leftBorrow = leftWorld->TryBorrow();
        auto rightBorrow = rightWorld->TryBorrow();
        ASSERT_TRUE(leftBorrow && rightBorrow);
        const auto one = shared.OpenClient();
        const auto two = shared.OpenClient();
        ASSERT_TRUE(one && two);
        const auto pending = ref.LoadAsync(shared, {.Client = *one});
        auto remaining = ref.LoadAsync(shared, {.Client = *two});
        ASSERT_TRUE(pending && remaining);
        ASSERT_TRUE(shared.CloseClient(*one));
        leftBorrow->Release();
        ASSERT_TRUE(first.BeginCloseScope(*left, report));
        ASSERT_TRUE(first.TryFinishCloseScope(*left, report));
        EXPECT_FALSE(leftWorld->TryBorrow());
        EXPECT_TRUE(rightWorld->TryBorrow());
        auto preview = ref.LoadSynchronous(shared);
        ASSERT_TRUE(preview);
        ASSERT_TRUE(shared.Pump(8));
        auto otherWorld = remaining->Get<input::MappingProduct>();
        ASSERT_TRUE(otherWorld);
        auto separate = ref.LoadSynchronous(isolated);
        ASSERT_TRUE(separate);
        const auto previewValue = preview->Borrow();
        const auto worldValue = otherWorld->Borrow();
        const auto separateValue = separate->Borrow();
        ASSERT_TRUE(previewValue && worldValue && separateValue);
        EXPECT_EQ(previewValue->Get(), worldValue->Get());
        EXPECT_NE(previewValue->Get(), separateValue->Get());
        const auto firstHostMappingDecodes = shared.Inspect().Decodes;
        const auto secondHostMappingDecodes = isolated.Inspect().Decodes;
        EXPECT_EQ(firstHostMappingDecodes, 1U);
        EXPECT_EQ(secondHostMappingDecodes, 1U);
        ASSERT_TRUE(shared.CloseClient(*two));
        rightBorrow->Release();
        ASSERT_TRUE(first.BeginCloseScope(*right, report));
        ASSERT_TRUE(first.TryFinishCloseScope(*right, report));
        EXPECT_EQ((*worldValue)->Mapping.Id, mapping);
        asset::DrainReport blockers;
        const auto busy = shared.TryClose(blockers);
        ASSERT_FALSE(busy);
        EXPECT_EQ(busy.error(), asset::MakeAssetError(asset::AssetError::kBusy));
        EXPECT_FALSE(blockers.Blockers.empty());
    }
    asset::DrainReport drained;
    ASSERT_TRUE(shared.TryClose(drained));
    EXPECT_EQ(shared.Inspect().ResidentBytes, 0U);
    a->reset();
    ASSERT_TRUE(CloseProjectHost(first));
    EXPECT_TRUE(ref.IsValid(isolated));
    b->reset();
    ASSERT_TRUE(CloseProjectHost(second));
}
} // namespace
} // namespace pg::project::test
