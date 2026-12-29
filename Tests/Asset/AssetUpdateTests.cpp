#include "AssetFixture.h"
#include "ControlledSource.h"
#include <ApplicationModule.h>
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetLoaderBridge.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <Deployment/AssetSourceAdapter.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputModule.h>
#include <LoaderRegistry.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <RecordTable.h>
#include <RenderAssets.h>
#include <RendererModule.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <gtest/gtest.h>
#include <latch>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace
{
constexpr std::string_view kMaterial = "05000000000000000000000000000000";
constexpr std::string_view kA = "06000000000000000000000000000000";
constexpr std::string_view kB = "07000000000000000000000000000000";
constexpr std::string_view kOther = "08000000000000000000000000000000";
constexpr std::string_view kNew = "09000000000000000000000000000000";

ProductId Id(unsigned byte) { return {.Asset = {.Bytes = {static_cast<std::byte>(byte)}}}; }

std::string Texture(char color)
{
    std::string bytes{"DDS "};
    bytes.resize(152);
    const auto word = [&](std::size_t offset, std::uint32_t value)
    { std::memcpy(&bytes.at(offset), &value, sizeof(value)); };
    word(4, 124);
    word(8, 0x21001);
    word(12, 1);
    word(16, 1);
    word(28, 1);
    word(76, 32);
    word(80, 4);
    bytes.replace(84, 4, "DX10");
    word(108, 0x401008);
    word(128, 29);
    bytes.at(148) = color;
    return bytes;
}

struct Edition
{
    Edition() = default;
    Bundle Files;
    Json Products = Json::array();
    Json Members = Json::array();

    void Add(std::string_view id, std::string_view name, const std::string& bytes, Json dependencies = Json::array())
    {
        const bool texture = dependencies.empty();
        Products.push_back({
            {"asset", id},
            {"subId", 0},
            {"kind", texture ? "Texture" : "Material"},
            {"encoding", texture ? "dds" : "material-recipe"},
            {"encodingVersion", 1},
            {"member", name},
            {"dependencies", std::move(dependencies)},
        });
        Members.push_back(Member(name, bytes));
        Files.Pack->Files["CompiledAssets/" + std::string(name)] = AsBytes(bytes);
    }
    void Material(std::string_view id, std::string_view name, std::string_view child)
    {
        auto bytes = Json::to_cbor(Json{"PGMATERIAL", 1U, id, {child, 0U, 7U, 0U, 0U, 0U}});
        Add(id, name, {bytes.begin(), bytes.end()},
            Json::array({
                Json{
                    {"asset", child},
                    {"subId", 0},
                    {"kind", "Texture"},
                    {"load", "Hard"},
                    {"location", "Local"},
                    {"scope", "Runtime"},
                },
            }));
    }
    Result<AssetSource> Open(std::string_view child = kA, char color = 'A', std::optional<char> other = 'X',
                             ControlledSource* backend = nullptr)
    {
        Files.Entry.Catalogs.clear();
        Files.Entry.Install = {};
        Material(kMaterial, "Material.recipe", child);
        Add(kA, "A.tex", Texture(color));
        Add(kB, "B.tex", Texture('B'));
        if (other)
        {
            Add(kOther, "Other.tex", Texture(*other));
        }
        std::ranges::sort(Products.get_ref<Json::array_t&>(),
                          [](const Json& left, const Json& right) { return left.at("asset") < right.at("asset"); });
        std::ranges::sort(Members.get_ref<Json::array_t&>(),
                          [](const Json& left, const Json& right) { return left.at("name") < right.at("name"); });
        Files.AddCatalog("Project", "catalog.json", Products, Members);
        auto view = Files.Open();
        if (!view)
        {
            ADD_FAILURE() << view.error().Field;
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        if (backend != nullptr)
        {
            view->Source = deployment::Source{[state = backend->State](std::string_view name, std::uint64_t limit)
                                              { return state->Receive(name, limit); }};
        }
        return deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    }
};

struct World final : UpdateParticipant
{
    bool Reject{};
    unsigned Commits{};
    unsigned Aborts{};
    unsigned Notices{};
    unsigned NoticeErrors{};
    void OnNotifyFailure(Error failure) noexcept override
    {
        EXPECT_EQ(failure, MakeAssetError(AssetError::kBusy));
        ++NoticeErrors;
    }
    std::byte Pending{};
    std::byte Visible{};
    std::function<void()> Callback;
    Status Prepare(UpdateReason /*reason*/, const PreparedPayload& value) noexcept override
    {
        const auto* material = value.Get<app::MaterialAsset>();
        if (Reject || material == nullptr || material->BoundTexture == nullptr)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        Pending = material->BoundTexture->Pixels().front();
        return {};
    }
    void Commit() noexcept override
    {
        ++Commits;
        Visible = Pending;
    }
    void Abort() noexcept override
    {
        ++Aborts;
        Pending = {};
    }
    Status Notify() noexcept override
    {
        ++Notices;
        if (Callback)
        {
            Callback();
        }
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
};

struct UpdateHost
{
    engine::EngineHost Host;
    std::unique_ptr<task::TaskScheduler> Tasks;
    std::unique_ptr<AssetManager> Manager;
    void Start(AssetSource source, std::uint64_t resident, std::uint64_t domain)
    {
        const std::array<module::QueryModuleFn, 4> queries{
            ecs::QueryEcsModule,
            input::QueryInputModule,
            renderer::QueryRendererModule,
            app::QueryApplicationModule,
        };
        engine::HostStartupConfig config;
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = log::OutputMask::kNone;
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.Start(config, report));
        auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 8});
        ASSERT_TRUE(tasks);
        Tasks = std::move(*tasks);
        auto registry = app::BuildLoaderRegistry(Host);
        ASSERT_TRUE(registry);
        auto manager = AssetManager::Create({
            .Source = std::move(source),
            .Domain = domain,
            .Limits = {.Resident = resident, .ReplacementExtra = 4096, .Hard = resident + 4096, .Soft = {}},
            .Loaders = std::make_shared<LoaderRegistry>(std::move(*registry)),
            .Scheduler = *Tasks,
            .Types =
                {
                    AssetTypeRegistration::For<app::MaterialAsset>(),
                    AssetTypeRegistration::For<app::TextureAsset>(),
                },
            .Readers = 2,
        });
        ASSERT_TRUE(manager);
        Manager = std::move(*manager);
    }

    void Stop()
    {
        Manager.reset();
        Tasks.reset();
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.BeginShutdown(report));
        EXPECT_TRUE(Host.TryFinishShutdown(report));
    }
};

struct AssetUpdate : testing::Test
{
    UpdateHost Primary;
    AssetManager* Manager{};
    AssetRef<app::MaterialAsset> Material{Id(5)};
    AssetRef<app::TextureAsset> Other{Id(8)};
    void Start(AssetSource source, std::uint64_t resident = 65536)
    {
        ASSERT_NO_FATAL_FAILURE(Primary.Start(std::move(source), resident, 1));
        Manager = Primary.Manager.get();
    }

protected:
    void TearDown() override { Primary.Stop(); }
};

TEST_F(AssetUpdate, CrossFrameDependency)
{
    // 只保留材质及切换的两张纹理，所有产品共享一个依赖组。
    auto a = Edition{}.Open(kA, 'A', std::nullopt);
    auto b = Edition{}.Open(kB, 'A', std::nullopt);
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    const auto first = std::make_shared<World>();
    const auto second = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), first));
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), second));
    auto left = Material.LoadSynchronous(*Manager);
    auto right = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(left && right);
    const auto weak = right->Weak();
    const auto& records = detail::RecordTable::Of(*Manager);
    const auto originalGeneration = records.Inspect(Id(5)).Generation;
    const auto textureA = std::byte{'A'};
    const auto textureB = std::byte{'B'};
    std::latch acquired(1);
    std::latch read(1);
    std::byte oldBorrowTexture{};
    std::jthread worker(
        [&]
        {
            auto old = left->Borrow();
            acquired.count_down();
            read.wait();
            ASSERT_TRUE(old);
            oldBorrowTexture = (*old)->BoundTexture->Pixels().front();
        });
    acquired.wait();
    second->Reject = true;
    EXPECT_FALSE(Manager->PrepareUpdate(*b, UpdateReason::kRefresh));
    const auto revisionAfterFailure = left->Revision();
    EXPECT_EQ(revisionAfterFailure, 1U);
    EXPECT_EQ(first->Aborts, 1U);
    EXPECT_EQ(first->Commits, 0U);
    EXPECT_FALSE(AssetRef<app::TextureAsset>(Id(7)).IsValid(*Manager));
    second->Reject = false;
    auto retry = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    EXPECT_TRUE(retry);
    if (retry)
    {
        first->Callback = [&]
        {
            EXPECT_FALSE(Manager->CommitUpdate(*retry));
            EXPECT_EQ(left->Revision(), 2U);
        };
        EXPECT_EQ(right->Revision(), 1U);
        EXPECT_TRUE(Manager->CommitUpdate(*retry));
        EXPECT_FALSE(Manager->CommitUpdate(*retry));
        first->Callback = {};
    }
    const auto revisionAfterRetry = right->Revision();
    const auto generationAfterRetry = records.Inspect(Id(5)).Generation;
    EXPECT_EQ(revisionAfterRetry, 2U);
    EXPECT_EQ(generationAfterRetry, originalGeneration);
    EXPECT_EQ(first->Visible, textureB);
    EXPECT_EQ(second->Visible, textureB);
    EXPECT_EQ(first->Notices, 1U);
    EXPECT_EQ(first->NoticeErrors, 1U);
    EXPECT_FALSE(Manager->TryUnload(Id(6)));
    EXPECT_EQ(Manager->Inspect().IdleBytes, 0U);
    read.count_down();
    worker.join();
    EXPECT_EQ(oldBorrowTexture, textureA);
    auto promoted = weak.Lock();
    ASSERT_TRUE(promoted && *promoted);
    auto current = promoted->Borrow();
    ASSERT_TRUE(current);
    const auto newBorrowTexture = (*current)->BoundTexture->Pixels().front();
    EXPECT_EQ(newBorrowTexture, textureB);
    EXPECT_EQ(Material.Get(*Manager)->Revision(), 2U);
    EXPECT_TRUE(Manager->ClearIdle());
    EXPECT_FALSE(AssetRef<app::TextureAsset>(Id(6)).IsValid(*Manager));
    auto rollback = Manager->PrepareUpdate(*a, UpdateReason::kRollback);
    ASSERT_TRUE(rollback);
    ASSERT_TRUE(Manager->CommitUpdate(*rollback));
    const auto revisionAfterRollback = left->Revision();
    EXPECT_EQ(revisionAfterRollback, 3U);
    EXPECT_EQ(first->Visible, textureA);
    EXPECT_EQ((*current)->BoundTexture->Pixels().front(), textureB);
}

TEST_F(AssetUpdate, RejectMixedBatch)
{
    Edition original;
    auto a = original.Open();
    Edition next;
    next.Material(kNew, "New.recipe", kA);
    auto b = next.Open(kA, 'Z', 'Y');
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto left = Material.LoadSynchronous(*Manager);
    auto other = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(left && other);
    const auto world = std::make_shared<World>();
    world->Reject = true;
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    auto update = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(update);
    EXPECT_FALSE(Manager->CommitUpdate(*update));
    EXPECT_EQ(left->Revision(), 1U);
    EXPECT_EQ(other->Revision(), 2U);
    EXPECT_EQ((*other->Borrow())->Pixels().front(), std::byte{'Y'});
    auto added = AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(*Manager);
    ASSERT_FALSE(added);
    EXPECT_EQ(added.error(), MakeAssetError(AssetError::kNotAdmitted));
    left = {};
    EXPECT_TRUE(Manager->ClearIdle());
    ASSERT_TRUE(Material.LoadSynchronous(*Manager));
    EXPECT_EQ(original.Files.Pack->Reads["CompiledAssets/A.tex"], 2U);
    EXPECT_EQ(next.Files.Pack->Reads["CompiledAssets/New.recipe"], 0U);
}

TEST_F(AssetUpdate, RecheckDeletionBeforeSlotReuse)
{
    ControlledSource old;
    auto a = Edition{}.Open(kA, 'A', 'X', &old);
    auto removed = Edition{}.Open(kA, 'A', std::nullopt);
    ASSERT_TRUE(a && removed);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto client = Manager->OpenClient();
    ASSERT_TRUE(client);
    const auto& records = detail::RecordTable::Of(*Manager);
    auto first = Other.LoadAsync(*Manager, {.Client = *client});
    ASSERT_TRUE(first);
    ASSERT_TRUE(Manager->Pump(0));
    ASSERT_TRUE(old.Arrived(1));
    first->Release();
    ASSERT_TRUE(Manager->Pump(0));
    old.Release(0, AsBytes(Texture('X')));
    const auto empty = records.Inspect(Id(8));
    ASSERT_EQ(empty.State, detail::RecordState::kUnloaded);
    auto deletion = Manager->PrepareUpdate(*removed, UpdateReason::kRefresh);
    ASSERT_TRUE(deletion);
    auto restarted = Other.LoadAsync(*Manager, {.Client = *client});
    ASSERT_TRUE(restarted);
    ASSERT_TRUE(Manager->Pump(0));
    ASSERT_TRUE(old.Arrived(2));
    const auto refused = Manager->CommitUpdate(*deletion);
    EXPECT_EQ(refused, std::unexpected(MakeAssetError(AssetError::kBusy)));
    EXPECT_FALSE(restarted->IsComplete());
    old.Release(1, AsBytes(Texture('X')));
    restarted->Release();
    ASSERT_TRUE(Manager->Pump(0));
    auto retry = Manager->PrepareUpdate(*removed, UpdateReason::kRefresh);
    ASSERT_TRUE(retry);
    ASSERT_TRUE(Manager->CommitUpdate(*retry));
    auto next = AssetRef<app::TextureAsset>(Id(7)).LoadSynchronous(*Manager);
    ASSERT_TRUE(next);
    const auto reused = records.Inspect(Id(7));
    EXPECT_EQ(reused.Slot, empty.Slot);
    EXPECT_GT(reused.Generation, empty.Generation);
    EXPECT_EQ((*next->Borrow())->Pixels().front(), std::byte{'B'});
    EXPECT_EQ(Manager->Inspect().InFlight, 0U);
}

TEST_F(AssetUpdate, IndependentMigrationSurvivesRejectedContent)
{
    Edition original;
    Edition next;
    auto a = original.Open();
    auto b = next.Open(kB);
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto material = Material.LoadSynchronous(*Manager);
    auto other = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(material && other);
    const auto world = std::make_shared<World>();
    world->Reject = true;
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    auto update = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(update);
    EXPECT_EQ(Manager->CommitUpdate(*update), std::unexpected(MakeAssetError(AssetError::kInvalidSource)));
    EXPECT_EQ(material->Revision(), 1U);
    EXPECT_EQ((*material->Borrow())->BoundTexture->Pixels().front(), std::byte{'A'});
    EXPECT_EQ(other->Revision(), 1U);
    EXPECT_EQ(next.Files.Pack->Reads["CompiledAssets/Other.tex"], 0U);
    other = {};
    ASSERT_TRUE(Manager->TryUnload(Id(8)));
    ASSERT_TRUE(Other.LoadSynchronous(*Manager));
    EXPECT_EQ(next.Files.Pack->Reads["CompiledAssets/Other.tex"], 1U);
    EXPECT_EQ(original.Files.Pack->Reads["CompiledAssets/Other.tex"], 1U);
}

TEST_F(AssetUpdate, ParticipantHasOneHostAndProduct)
{
    Edition original;
    original.Material(kNew, "New.recipe", kOther);
    auto a = original.Open();
    Edition changed;
    changed.Material(kNew, "New.recipe", kOther);
    auto b = changed.Open(kA, 'B', 'Y');
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    const auto world = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    EXPECT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    EXPECT_EQ(Manager->AddUpdateParticipant(Id(9), world), std::unexpected(MakeAssetError(AssetError::kBusy)));
    UpdateHost second;
    ASSERT_NO_FATAL_FAILURE(second.Start(*a, 65536, 2));
    EXPECT_EQ(second.Manager->AddUpdateParticipant(Id(5), world), std::unexpected(MakeAssetError(AssetError::kBusy)));
    const auto reusable = std::make_shared<World>();
    EXPECT_TRUE(second.Manager->AddUpdateParticipant(Id(5), reusable));
    second.Stop();
    EXPECT_TRUE(Manager->AddUpdateParticipant(Id(9), reusable));
    const auto material = Material.LoadSynchronous(*Manager);
    auto another = AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(*Manager);
    ASSERT_TRUE(material && another);
    auto update = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(update);
    ASSERT_TRUE(Manager->CommitUpdate(*update));
    EXPECT_EQ(world->Commits, 1U);
    EXPECT_EQ(world->Visible, std::byte{'B'});
    EXPECT_EQ(reusable->Visible, std::byte{'Y'});
    EXPECT_EQ((*another->Borrow())->BoundTexture->Pixels().front(), std::byte{'Y'});
}

TEST_F(AssetUpdate, LatestAttemptWins)
{
    auto a = Edition{}.Open();
    auto b = Edition{}.Open(kA, 'B');
    auto c = Edition{}.Open(kA, 'C');
    ASSERT_TRUE(a && b && c);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    auto old = material->Borrow();
    ASSERT_TRUE(old);
    auto first = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    auto next = Manager->PrepareUpdate(*c, UpdateReason::kRefresh);
    ASSERT_TRUE(first && next);
    ASSERT_TRUE(Manager->CommitUpdate(*next));
    unsigned staleCommits{};
    if (Manager->CommitUpdate(*first))
    {
        ++staleCommits;
    }
    EXPECT_EQ(staleCommits, 0U);
    EXPECT_EQ(material->Revision(), 2U);
    EXPECT_EQ((*old)->BoundTexture->Pixels().front(), std::byte{'A'});
    EXPECT_EQ((*material->Borrow())->BoundTexture->Pixels().front(), std::byte{'C'});
    EXPECT_EQ(Manager->Inspect().Retiring, 2U);
    old = {};
    EXPECT_TRUE(Manager->Pump(0));
    EXPECT_EQ(Manager->Inspect().Retiring, 0U);
}

TEST_F(AssetUpdate, RepackAndAbort)
{
    Edition original;
    Edition repacked;
    auto a = original.Open();
    auto b = repacked.Open();
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    const auto world = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    auto changed = Edition{}.Open(kB);
    ASSERT_TRUE(changed);
    auto abort = Manager->PrepareUpdate(*changed, UpdateReason::kRefresh);
    ASSERT_TRUE(abort);
    EXPECT_TRUE(Manager->AbortUpdate(*abort));
    EXPECT_EQ(world->Aborts, 1U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    for (int i = 0; i < 2; ++i)
    {
        auto migration = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
        ASSERT_TRUE(migration);
        ASSERT_TRUE(Manager->CommitUpdate(*migration));
        EXPECT_EQ(material->Revision(), 1U);
    }
    EXPECT_EQ(world->Notices, 0U);
    EXPECT_EQ(repacked.Files.Pack->Reads["CompiledAssets/A.tex"], 0U);
    material = {};
    EXPECT_TRUE(Manager->ClearIdle());
    EXPECT_TRUE(Material.LoadSynchronous(*Manager));
    EXPECT_EQ(repacked.Files.Pack->Reads["CompiledAssets/A.tex"], 1U);
    EXPECT_EQ(original.Files.Pack->Reads["CompiledAssets/A.tex"], 1U);
}

TEST_F(AssetUpdate, RetireSourceOnHost)
{
    Edition original;
    const std::weak_ptr<PackageFiles> lifetime = original.Files.Pack;
    auto a = original.Open();
    auto b = Edition{}.Open();
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(std::move(*a)));
    original.Files.Pack.reset();
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    auto old = material->Borrow();
    ASSERT_TRUE(old);
    auto migration = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
    ASSERT_TRUE(migration);
    ASSERT_TRUE(Manager->CommitUpdate(*migration));
    EXPECT_FALSE(lifetime.expired());
    std::jthread worker([&] { old = {}; });
    worker.join();
    EXPECT_FALSE(lifetime.expired());
    ASSERT_TRUE(Manager->Pump(0));
    EXPECT_TRUE(lifetime.expired());
}

TEST_F(AssetUpdate, OldReadFinishesLast)
{
    ControlledSource old;
    auto a = Edition{}.Open(kA, 'A', 'X', &old);
    auto b = Edition{}.Open(kA, 'A', 'Y');
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto client = Manager->OpenClient();
    ASSERT_TRUE(client);
    auto earlier = Other.LoadAsync(*Manager, {.Client = *client});
    ASSERT_TRUE(earlier);
    ASSERT_TRUE(Manager->Pump(0));
    ASSERT_TRUE(old.Arrived(1));
    auto refresh = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(refresh);
    ASSERT_TRUE(Manager->CommitUpdate(*refresh));
    auto current = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(current);
    EXPECT_EQ((*current->Borrow())->Pixels().front(), std::byte{'Y'});
    ASSERT_TRUE(earlier->IsComplete());
    EXPECT_EQ(earlier->InspectItem(0)->Failure, MakeAssetError(AssetError::kCancelled));
    EXPECT_FALSE(earlier->Get<app::TextureAsset>());
    EXPECT_GT(Manager->Inspect().ReservedBytes, 0U);
    // 新批次与仍在读取的首轮路径和字节相同，仍须独立读取。
    Edition latest;
    auto c = latest.Open();
    ASSERT_TRUE(c);
    auto restore = Manager->PrepareUpdate(*c, UpdateReason::kRollback);
    ASSERT_TRUE(restore);
    ASSERT_TRUE(Manager->CommitUpdate(*restore));
    EXPECT_EQ(latest.Files.Pack->Reads["CompiledAssets/Other.tex"], 1U);
    EXPECT_EQ(current->Revision(), 2U);
    old.Release(0, AsBytes(Texture('X')));
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (Manager->Inspect().ReservedBytes != 0 && std::chrono::steady_clock::now() < end)
    {
        ASSERT_TRUE(Manager->Pump(4));
        std::this_thread::yield();
    }
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    EXPECT_EQ((*current->Borrow())->Pixels().front(), std::byte{'X'});
    EXPECT_EQ(current->Revision(), 2U);
}

TEST_F(AssetUpdate, ReusedSlotRejectsPreparedVersion)
{
    auto a = Edition{}.Open();
    auto b = Edition{}.Open(kA, 'A', 'Y');
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto initial = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(initial);
    auto update = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(update);
    initial = {};
    ASSERT_TRUE(Manager->TryUnload(Id(8)));
    auto replacement = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(replacement);
    EXPECT_FALSE(Manager->CommitUpdate(*update));
    EXPECT_EQ((*replacement->Borrow())->Pixels().front(), std::byte{'X'});
    EXPECT_EQ(replacement->Revision(), 1U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetUpdate, LateBorrowRejectsWholeGroup)
{
    auto a = Edition{}.Open();
    auto b = Edition{}.Open(kB);
    ASSERT_TRUE(a && b);
    // 两份纹理和八份材质，无第九份材质的常驻空间。
    constexpr auto kLimit = (8 * sizeof(app::MaterialAsset)) + (2 * (sizeof(app::TextureAsset) + 4));
    ASSERT_NO_FATAL_FAILURE(Start(*a, kLimit));
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    std::vector<AssetBorrow<app::MaterialAsset>> frames;
    for (int i = 0; i < 7; ++i)
    {
        auto borrow = material->Borrow();
        ASSERT_TRUE(borrow);
        frames.push_back(std::move(*borrow));
        auto update = Manager->PrepareUpdate((i % 2 == 0) ? *b : *a, UpdateReason::kRefresh);
        ASSERT_TRUE(update);
        ASSERT_TRUE(Manager->CommitUpdate(*update));
    }
    EXPECT_EQ(Manager->Inspect().ResidentBytes, kLimit);
    auto ticket = Manager->PrepareUpdate(*a, UpdateReason::kRollback);
    ASSERT_TRUE(ticket);
    AssetBorrow<app::MaterialAsset> late;
    std::jthread worker(
        [&]
        {
            auto held = material->Borrow();
            ASSERT_TRUE(held);
            late = std::move(*held);
        });
    worker.join();
    auto failed = Manager->CommitUpdate(*ticket);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), MakeAssetError(AssetError::kLimitExceeded));
    EXPECT_EQ(material->Revision(), 8U);
    EXPECT_EQ((*material->Borrow())->BoundTexture->Pixels().front(), std::byte{'B'});
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    late = {};
    auto retry = Manager->PrepareUpdate(*a, UpdateReason::kRollback);
    ASSERT_TRUE(retry);
    ASSERT_TRUE(Manager->CommitUpdate(*retry));
    EXPECT_EQ(material->Revision(), 9U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, kLimit);
}
} // namespace
} // namespace pg::asset::test
