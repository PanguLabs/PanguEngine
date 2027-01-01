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
#include <AssetSourceAccess.h>
#include <AssetUpdate.h>
#include <Deployment/AssetSourceAdapter.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <HostOperation.h>
#include <HostServiceAccess.h>
#include <HostStartupConfig.h>
#include <InputModule.h>
#include <LoaderRegistry.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <RecordTable.h>
#include <RenderAssets.h>
#include <RendererModule.h>
#include <Result.h>
#include <TaskError.h>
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
#include <map>
#include <memory>
#include <optional>
#include <span>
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
    char SecondaryColor{'B'};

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
    void Material(std::string_view id, std::string_view name, std::string_view child, bool soft = false)
    {
        auto bytes = Json::to_cbor(Json{"PGMATERIAL", 1U, id, {child, 0U, 7U, soft ? 1U : 0U, 0U, 0U}});
        Add(id, name, {bytes.begin(), bytes.end()},
            Json::array({
                Json{
                    {"asset", child},
                    {"subId", 0},
                    {"kind", "Texture"},
                    {"load", soft ? "Soft" : "Hard"},
                    {"location", "Local"},
                    {"scope", "Runtime"},
                },
            }));
    }
    Result<AssetSource> Open(std::string_view child = kA, char color = 'A', std::optional<char> other = 'X',
                             ControlledSource* backend = nullptr, bool forwardReads = false)
    {
        Files.Entry.Catalogs.clear();
        Files.Entry.Install = {};
        Material(kMaterial, "Material.recipe", child);
        Add(kA, "A.tex", Texture(color));
        Add(kB, "B.tex", Texture(SecondaryColor));
        if (other)
        {
            Add(kOther, "Other.tex", Texture(*other));
        }
        std::ranges::sort(Products.get_ref<Json::array_t&>(),
                          [](const Json& left, const Json& right) { return left.at("asset") < right.at("asset"); });
        std::ranges::sort(Members.get_ref<Json::array_t&>(),
                          [](const Json& left, const Json& right) { return left.at("name") < right.at("name"); });
        Files.AddCatalog("Project", "Catalog.json", Products, Members);
        auto view = Files.Open();
        if (!view)
        {
            ADD_FAILURE() << view.error().Field;
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        if (backend != nullptr)
        {
            if (forwardReads)
            {
                backend->State->Package.emplace(std::move(view->Source));
            }
            view->Source = deployment::Source{[state = backend->State](std::string_view name, std::uint64_t limit)
                                              { return state->Receive(name, limit); }};
        }
        auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
        if (source && backend != nullptr)
        {
            backend->State->Batch = detail::AssetSourceAccess::Batch(*source).Value;
        }
        return source;
    }
};

struct World final : UpdateParticipant
{
    bool Reject{};
    unsigned Commits{};
    unsigned Aborts{};
    unsigned Notices{};
    unsigned NoticeErrors{};
    std::vector<ProductChange> Changes;
    Status NotifyChanges(std::span<const ProductChange> changes) noexcept override
    {
        Changes.assign(changes.begin(), changes.end());
        return Notify();
    }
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

struct GroupTrace
{
    unsigned Prepares{};
    unsigned Commits{};
    unsigned Aborts{};
    std::vector<ProductId> Members;
    std::vector<ProductId> Changed;
    std::vector<ProductId> Candidates;
    std::function<Status()> Check;
    std::function<void()> OnAbort;
};

struct HostChange final : GroupChange
{
    explicit HostChange(GroupTrace& trace)
        : Trace(&trace)
    {
    }
    GroupTrace* Trace;
    Status Validate() const noexcept override { return Trace->Check ? Trace->Check() : Status{}; }
    void Commit() noexcept override { ++Trace->Commits; }
    void Abort() noexcept override
    {
        ++Trace->Aborts;
        if (Trace->OnAbort)
        {
            Trace->OnAbort();
        }
    }
};

struct HostGroups final : GroupParticipant
{
    std::map<ProductId, GroupTrace> Groups;
    Result<std::unique_ptr<GroupChange>> PrepareGroup(UpdateReason /*reason*/, const AssetSource& source,
                                                      std::span<const GroupItem> items) noexcept override
    {
        if (items.empty())
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        auto& trace = Groups[std::ranges::min(items, {}, &GroupItem::Id).Id];
        ++trace.Prepares;
        for (const auto& item : items)
        {
            trace.Members.push_back(item.Id);
            if (item.ContentChanged)
            {
                trace.Changed.push_back(item.Id);
            }
            if (item.Candidate != nullptr)
            {
                EXPECT_NE(source.FindProduct(item.Id), nullptr);
                trace.Candidates.push_back(item.Id);
            }
        }
        return std::make_unique<HostChange>(trace);
    }
};

TEST_F(AssetUpdate, EditorSourceParity)
{
    auto original = Edition{}.Open();
    auto competing = Edition{}.Open(kA, 'V');
    auto editor = Edition{}.Open(kA, 'Z');
    ControlledSource backend;
    auto second = Edition{}.Open(kA, 'Z', 'X', &backend, true);
    ASSERT_TRUE(original && competing && editor && second);
    ASSERT_NO_FATAL_FAILURE(Start(*original));
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    const auto weak = material->Weak();
    const auto world = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    const auto& records = detail::RecordTable::Of(*Manager);
    const auto check = [](const auto& handle, char color)
    {
        ASSERT_TRUE(handle && *handle);
        const auto value = handle->Borrow();
        ASSERT_TRUE(value);
        EXPECT_EQ((*value)->BoundTexture->Pixels().front(), static_cast<std::byte>(color));
    };
    for (const auto* source : {&*editor, &*second})
    {
        const auto before = records.Inspect(Id(5));
        const auto notices = world->Notices;
        auto frozen = material->Borrow();
        ASSERT_TRUE(frozen);
        const auto oldBytes = (*frozen)->BoundTexture->Pixels().front();
        world->Reject = true;
        auto rejected = Manager->PrepareUpdate(*source, UpdateReason::kRefresh);
        ASSERT_TRUE(rejected);
        UpdateReport report;
        EXPECT_FALSE(Manager->CommitUpdate(*rejected, report));
        const auto failure = std::ranges::find(report.Groups, false, &UpdateGroupReport::Accepted);
        ASSERT_NE(failure, report.Groups.end());
        EXPECT_EQ(failure->Sources.at(Id(5)), detail::AssetSourceAccess::Batch(*original).Value);
        ASSERT_EQ(failure->Failures.size(), 1U);
        EXPECT_EQ(failure->Failures.front().Stage, UpdateStage::kPrepare);
        EXPECT_EQ(material->Revision(), before.Revision);
        EXPECT_EQ(world->Notices, notices);
        world->Reject = false;
        auto stale = Manager->PrepareUpdate(*competing, UpdateReason::kRefresh);
        auto ticket = Manager->PrepareUpdate(*source, UpdateReason::kRefresh);
        ASSERT_TRUE(stale && ticket);
        check(material, 'A');
        check(weak.Lock(), 'A');
        check(Material.LoadSynchronous(*Manager), 'A');
        check(Material.Get(*Manager), 'A');
        ASSERT_TRUE(Manager->CommitUpdate(*ticket, report));
        EXPECT_FALSE(Manager->CommitUpdate(*stale));
        EXPECT_EQ(report.ProposedBatch, detail::AssetSourceAccess::Batch(*source).Value);
        unsigned accepted{};
        for (const auto& group : report.Groups)
        {
            if (!group.Accepted || group.Changes.empty())
            {
                continue;
            }
            ++accepted;
            EXPECT_EQ(group.Sources.at(Id(5)), report.ProposedBatch);
            ASSERT_EQ(group.Failures.size(), 1U);
            EXPECT_EQ(group.Failures.front().Stage, UpdateStage::kNotify);
            EXPECT_EQ(group.Failures.front().Cause, MakeAssetError(AssetError::kBusy));
            ASSERT_EQ(group.Changes.size(), 2U);
            const auto& change = group.Changes.back();
            EXPECT_EQ(change.Id, Id(5));
            EXPECT_EQ(change.Generation, before.Generation);
            EXPECT_EQ(change.OldRevision, before.Revision);
            EXPECT_EQ(change.NewRevision, before.Revision + 1);
            EXPECT_TRUE(change.Has(ChangeFlag::kDependencies));
        }
        EXPECT_EQ(accepted, 1U);
        EXPECT_EQ(world->Notices - notices, 1U);
        EXPECT_EQ(material->Revision(), before.Revision + 1);
        EXPECT_EQ(records.Inspect(Id(5)).Generation, before.Generation);
        EXPECT_EQ(oldBytes, (*frozen)->BoundTexture->Pixels().front());
        check(material, 'Z');
        check(weak.Lock(), 'Z');
        check(Material.LoadSynchronous(*Manager), 'Z');
        check(Material.Get(*Manager), 'Z');
        frozen = {};
        ASSERT_TRUE(Manager->Pump(0));
        EXPECT_EQ(Manager->Inspect().Retiring, 0U);
        auto rollback = Manager->PrepareUpdate(*original, UpdateReason::kRollback);
        ASSERT_TRUE(rollback);
        ASSERT_TRUE(Manager->CommitUpdate(*rollback));
        EXPECT_EQ(material->Revision(), before.Revision + 2);
    }
}

TEST_F(AssetUpdate, NotifyScope)
{
    Edition original;
    original.Material(kNew, "Soft.recipe", kOther, true);
    auto a = original.Open();
    Edition tagged;
    tagged.Material(kNew, "Soft.recipe", kOther, true);
    tagged.Products.back().emplace("tags", Json::array({"preview"}));
    tagged.Products.back().emplace("key", "/Game/Renamed");
    auto b = tagged.Open();
    Edition next;
    next.Material(kNew, "Soft.recipe", kOther, true);
    auto c = next.Open(kA, 'Z', 'Y');
    ASSERT_TRUE(a && b && c);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    const auto soft = AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(*Manager);
    const auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(soft && material);
    const auto prior = soft->Revision();
    const auto world = std::make_shared<World>();
    const auto unrelated = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(9), unrelated));
    auto metadata = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
    ASSERT_TRUE(metadata);
    UpdateReport report;
    ASSERT_TRUE(Manager->CommitUpdate(*metadata, report));
    unsigned events{};
    for (const auto& group : report.Groups)
    {
        for (const auto& change : group.Changes)
        {
            ++events;
            EXPECT_EQ(change.Id, Id(9));
            EXPECT_EQ(change.OldRevision, change.NewRevision);
            EXPECT_TRUE(change.Has(ChangeFlag::kMetadata));
            EXPECT_TRUE(change.Has(ChangeFlag::kLocation));
            EXPECT_FALSE(change.Has(ChangeFlag::kContent));
        }
    }
    EXPECT_EQ(events, 1U);
    EXPECT_EQ(soft->Revision(), prior);
    auto ticket = Manager->PrepareUpdate(*c, UpdateReason::kRefresh);
    ASSERT_TRUE(ticket);
    EXPECT_FALSE(Manager->RemoveUpdateParticipant(Id(5), world));
    world->Callback = [&] { EXPECT_FALSE(Manager->CommitUpdate(*ticket)); };
    ASSERT_TRUE(Manager->CommitUpdate(*ticket, report));
    EXPECT_EQ(world->Notices, 1U);
    ASSERT_EQ(world->Changes.size(), 2U);
    EXPECT_TRUE(world->Changes.front().Has(ChangeFlag::kContent));
    EXPECT_TRUE(world->Changes.back().Has(ChangeFlag::kDependencies));
    EXPECT_EQ(unrelated->Notices, 0U);
    ASSERT_TRUE(Manager->RemoveUpdateParticipant(Id(5), world));
    unsigned callbacksAfterRevoke{};
    world->Callback = [&] { ++callbacksAfterRevoke; };
    auto rollback = Manager->PrepareUpdate(*a, UpdateReason::kRollback);
    ASSERT_TRUE(rollback);
    ASSERT_TRUE(Manager->CommitUpdate(*rollback, report));
    EXPECT_EQ(callbacksAfterRevoke, 0U);
    EXPECT_EQ(world->Commits, 1U);
    EXPECT_EQ(material->Revision(), 3U);
    const auto coldReads = original.Files.Pack->Reads["CompiledAssets/Other.tex"] +
                           tagged.Files.Pack->Reads["CompiledAssets/Other.tex"] +
                           next.Files.Pack->Reads["CompiledAssets/Other.tex"];
    EXPECT_EQ(coldReads, 0U);
}

TEST_F(AssetUpdate, DrainSubscription)
{
    auto prior = Edition{}.Open();
    auto next = Edition{}.Open(kA, 'Z');
    ASSERT_TRUE(prior && next);
    ASSERT_NO_FATAL_FAILURE(Start(*prior));
    const auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    auto pin = engine::detail::HostResourceAccess::TryPin(Primary.Host, input::kInputModuleId);
    ASSERT_TRUE(pin);
    const auto world = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world, std::move(*pin)));
    DrainReport report;
    world->Callback = [&]
    {
        EXPECT_EQ(Manager->DrainLoader(input::kInputModuleId, report),
                  std::unexpected(task::MakeTaskError(task::TaskError::kReentrant)));
    };
    auto first = Manager->PrepareUpdate(*next, UpdateReason::kRefresh);
    ASSERT_TRUE(first);
    ASSERT_TRUE(Manager->CommitUpdate(*first));
    EXPECT_EQ(world->Notices, 1U);
    auto pending = Manager->PrepareUpdate(*prior, UpdateReason::kRollback);
    ASSERT_TRUE(pending);
    ASSERT_TRUE(Manager->DrainLoader(input::kInputModuleId, report));
    EXPECT_EQ(world->Aborts, 1U);
    EXPECT_FALSE(Manager->CommitUpdate(*pending));
    auto retry = Manager->PrepareUpdate(*prior, UpdateReason::kRollback);
    ASSERT_TRUE(retry);
    ASSERT_TRUE(Manager->CommitUpdate(*retry));
    EXPECT_EQ(world->Notices, 1U);
    EXPECT_EQ(material->Revision(), 3U);
}

TEST_F(AssetUpdate, AllRejected)
{
    auto original = Edition{}.Open(kA, 'A', std::nullopt);
    auto next = Edition{}.Open(kB, 'A', std::nullopt);
    ASSERT_TRUE(original && next);
    ASSERT_NO_FATAL_FAILURE(Start(*original));
    const auto prior = Manager->Inspect().InitialBatch;
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    const auto world = std::make_shared<World>();
    world->Reject = true;
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    UpdateReport report;
    const auto single = Manager->PrepareUpdate(*next, UpdateReason::kRefresh, report);
    ASSERT_FALSE(single);
    EXPECT_EQ(report.ProposedBatch, detail::AssetSourceAccess::Batch(*next).Value);
    ASSERT_EQ(report.Groups.size(), 1U);
    const auto& group = report.Groups.front();
    EXPECT_FALSE(group.Accepted);
    EXPECT_EQ(group.Products, (std::vector{Id(5), Id(6), Id(7)}));
    EXPECT_EQ(group.Sources.at(Id(7)), prior);
    EXPECT_TRUE(group.Changes.empty());
    ASSERT_EQ(group.Failures.size(), 1U);
    EXPECT_EQ(group.Failures.front().Stage, UpdateStage::kPrepare);
    EXPECT_EQ(group.Failures.front().Cause, single.error());
    EXPECT_EQ(group.Failures.front().Chain, std::vector{Id(5)});
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);

    // 保留两道独立的硬边，组内读取损坏的目标，逐条核对各自的失败路径。
    Edition changed;
    changed.Material(kNew, "Other.recipe", kB);
    auto added = changed.Open(kA, 'A', std::nullopt);
    ASSERT_TRUE(added);
    world->Reject = false;
    auto ticket = Manager->PrepareUpdate(*added, UpdateReason::kRefresh, report);
    ASSERT_TRUE(ticket);
    EXPECT_TRUE(report.Groups.empty());
    ASSERT_TRUE(Manager->CommitUpdate(*ticket, report));
    const auto other = AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(*Manager);
    ASSERT_TRUE(other);
    Edition corrupt;
    corrupt.SecondaryColor = 'Y';
    corrupt.Material(kNew, "Other.recipe", kB);
    auto broken = corrupt.Open(kA, 'Z', std::nullopt);
    ASSERT_TRUE(broken);
    corrupt.Files.Pack->Files.erase("CompiledAssets/A.tex");
    corrupt.Files.Pack->Files.erase("CompiledAssets/B.tex");
    const auto multiple = Manager->PrepareUpdate(*broken, UpdateReason::kRefresh, report);
    ASSERT_FALSE(multiple);
    ASSERT_EQ(report.Groups.size(), 2U);
    for (const auto& refused : report.Groups)
    {
        EXPECT_FALSE(refused.Accepted);
        ASSERT_EQ(refused.Failures.size(), 1U);
        const auto& failure = refused.Failures.front();
        EXPECT_EQ(failure.Stage, UpdateStage::kPrepare);
        EXPECT_EQ(failure.Cause, MakeAssetError(AssetError::kReadFailed));
        EXPECT_EQ(failure.Chain,
                  refused.Products.front() == Id(5) ? (std::vector{Id(5), Id(6)}) : (std::vector{Id(9), Id(7)}));
        for (const auto id : refused.Products)
        {
            EXPECT_EQ(refused.Sources.at(id), detail::AssetSourceAccess::Batch(*added).Value);
        }
    }
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    EXPECT_EQ(material->Revision(), 1U);
    EXPECT_EQ(other->Revision(), 1U);
}

TEST_F(AssetUpdate, SourceOnlyGroup)
{
    auto a = Edition{}.Open();
    auto b = Edition{}.Open();
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    const auto host = std::make_shared<HostGroups>();
    ASSERT_TRUE(Manager->SetGroupParticipant(host));
    const auto before = Manager->Inspect();
    for (int i = 0; i < 2; ++i)
    {
        auto ticket = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
        ASSERT_TRUE(ticket);
        ASSERT_TRUE(Manager->CommitUpdate(*ticket));
    }
    const auto& sourceOnly = host->Groups.at(Id(5));
    EXPECT_EQ(sourceOnly.Prepares, 1U);
    EXPECT_EQ(sourceOnly.Commits, 1U);
    EXPECT_EQ(sourceOnly.Aborts, 0U);
    EXPECT_TRUE(std::ranges::is_permutation(sourceOnly.Members, std::array{Id(5), Id(6)}));
    EXPECT_TRUE(sourceOnly.Candidates.empty());
    EXPECT_TRUE(sourceOnly.Changed.empty());
    EXPECT_EQ(host->Groups.size(), 3U);
    EXPECT_EQ(Manager->Inspect().Decodes - before.Decodes, 0U);
    EXPECT_EQ(Manager->Inspect().PhysicalReads - before.PhysicalReads, 0U);
    const auto revisionAfterRepack = material->Revision();
    EXPECT_EQ(revisionAfterRepack, 1U);
}

TEST_F(AssetUpdate, IndependentReopen)
{
    ControlledSource old;
    ControlledSource next;
    Edition original;
    Edition repacked;
    auto a = original.Open(kA, 'A', 'X', &old, true);
    auto b = repacked.Open(kA, 'A', 'X', &next, true);
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(std::move(*a)));
    const auto batchA = Manager->Inspect().InitialBatch;
    auto material = Material.LoadSynchronous(*Manager);
    auto other = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(material && other);
    const auto host = std::make_shared<HostGroups>();
    ASSERT_TRUE(Manager->SetGroupParticipant(host));
    auto& rejected = host->Groups[Id(5)];
    rejected.Check = [] -> Status { return std::unexpected(MakeAssetError(AssetError::kBusy)); };
    auto ticket = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
    ASSERT_TRUE(ticket);
    EXPECT_EQ(Manager->CommitUpdate(*ticket), std::unexpected(MakeAssetError(AssetError::kBusy)));
    EXPECT_EQ(rejected.Aborts, 1U);
    EXPECT_EQ(host->Groups.at(Id(8)).Commits, 1U);
    original.Files.Pack->Files.erase("CompiledAssets/Other.tex");
    const auto checksBeforeRead = Manager->Inspect().HashChecks;
    const auto block = Manager->ReopenBlock(Id(8));
    ASSERT_TRUE(block);
    const auto checksAfterRead = Manager->Inspect().HashChecks;
    EXPECT_EQ(checksAfterRead - checksBeforeRead, 1U);
    const Bytes reopenedB(block->View().begin(), block->View().end());
    const auto bytesB = AsBytes(Texture('X'));
    EXPECT_EQ(reopenedB, bytesB);
    ASSERT_EQ(next.PhysicalReads(), 1U);
    EXPECT_EQ(next.At(0).Batch, detail::AssetSourceAccess::Batch(*b).Value);
    EXPECT_EQ(next.At(0).Name, "Other.tex");
    const auto index = old.PhysicalReads();
    const std::weak_ptr lifetime = old.State;
    old.State.reset();
    ASSERT_FALSE(lifetime.expired());
    ASSERT_TRUE(Manager->ReopenBlock(Id(6)));
    ASSERT_FALSE(lifetime.expired());
    {
        const ControlledSource observed{lifetime.lock()};
        ASSERT_EQ(observed.PhysicalReads(), index + 1);
        const auto rejectedGroupBatch = observed.At(index).Batch;
        EXPECT_EQ(rejectedGroupBatch, batchA);
        EXPECT_EQ(observed.At(index).Name, "A.tex");
    }
    EXPECT_EQ(material->Revision(), 1U);
    EXPECT_EQ(other->Revision(), 1U);
    ASSERT_TRUE(Manager->SetGroupParticipant({}));
    auto retry = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
    ASSERT_TRUE(retry);
    ASSERT_TRUE(Manager->CommitUpdate(*retry));
    EXPECT_TRUE(lifetime.expired());
    EXPECT_EQ(rejected.Prepares, 1U);
}

TEST_F(AssetUpdate, StalePreparedGroup)
{
    auto a = Edition{}.Open(kA, 'A', std::nullopt);
    auto b = Edition{}.Open(kB, 'A', std::nullopt);
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    auto material = Material.LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    const auto world = std::make_shared<World>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Id(5), world));
    const auto host = std::make_shared<HostGroups>();
    ASSERT_TRUE(Manager->SetGroupParticipant(host));
    auto ticket = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(ticket);
    auto& stale = host->Groups.at(Id(5));
    EXPECT_TRUE(std::ranges::is_permutation(stale.Members, std::array{Id(5), Id(6), Id(7)}));
    EXPECT_TRUE(std::ranges::is_permutation(stale.Candidates, std::array{Id(5), Id(7)}));
    EXPECT_EQ(stale.Changed, std::vector{Id(5)});
    stale.Check = [&] -> Status
    {
        EXPECT_EQ(material->Revision(), 1U);
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    };
    UpdateReport report;
    EXPECT_EQ(Manager->CommitUpdate(*ticket, report), std::unexpected(MakeAssetError(AssetError::kInvalidHandle)));
    ASSERT_EQ(report.Groups.size(), 1U);
    ASSERT_EQ(report.Groups.front().Failures.size(), 1U);
    EXPECT_EQ(report.Groups.front().Failures.front().Stage, UpdateStage::kValidate);
    EXPECT_FALSE(Manager->AbortUpdate(*ticket));
    EXPECT_EQ(stale.Commits, 0U);
    EXPECT_EQ(stale.Aborts, 1U);
    EXPECT_EQ(world->Aborts, 1U);
    EXPECT_EQ(material->Revision(), 1U);
    EXPECT_EQ((*material->Borrow())->BoundTexture->Pixels().front(), std::byte{'A'});
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetUpdate, CancelPreparedGroups)
{
    auto a = Edition{}.Open();
    auto b = Edition{}.Open();
    ASSERT_TRUE(a && b);
    ASSERT_NO_FATAL_FAILURE(Start(*a));
    const auto host = std::make_shared<HostGroups>();
    ASSERT_TRUE(Manager->SetGroupParticipant(host));
    const auto aborted = std::make_shared<std::vector<ProductId>>();
    for (const auto id : {Id(5), Id(7), Id(8)})
    {
        host->Groups[id].OnAbort = [aborted, id] { aborted->push_back(id); };
    }
    const std::vector expected{Id(8), Id(7), Id(5)};
    auto first = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
    ASSERT_TRUE(first);
    auto second = Manager->PrepareUpdate(*b, UpdateReason::kMigration);
    ASSERT_TRUE(second);
    EXPECT_FALSE(Manager->CommitUpdate(*first));
    EXPECT_EQ(*aborted, expected);
    aborted->clear();
    ASSERT_TRUE(Manager->AbortUpdate(*second));
    EXPECT_EQ(*aborted, expected);
    aborted->clear();
    ASSERT_TRUE(Manager->PrepareUpdate(*b, UpdateReason::kMigration));
    ASSERT_TRUE(Manager->BeginClose());
    ASSERT_TRUE(Manager->BeginClose());
    EXPECT_EQ(*aborted, expected);
}

TEST_F(AssetUpdate, ReopenPreservesIdleRecord)
{
    ControlledSource backend;
    auto source = Edition{}.Open(kA, 'A', 'X', &backend);
    ASSERT_TRUE(source);
    ASSERT_NO_FATAL_FAILURE(Start(*source));
    const std::jthread reader(
        [&]
        {
            ASSERT_TRUE(backend.Arrived(1));
            backend.Release(0, AsBytes(Texture('X')));
            ASSERT_TRUE(backend.Arrived(2));
            const auto during = Manager->Inspect();
            EXPECT_EQ(during.InFlight, 0U);
            EXPECT_EQ(during.Idle, 1U);
            EXPECT_EQ(during.ReservedBytes, Texture('X').size());
            backend.Release(1, AsBytes(Texture('X')));
        });
    ASSERT_TRUE(Other.LoadSynchronous(*Manager));
    ASSERT_EQ(Manager->Inspect().Idle, 1U);
    ASSERT_TRUE(Manager->ReopenBlock(Id(8)));
}

TEST_F(AssetUpdate, ReopenLimitsAndDrain)
{
    Edition original;
    auto source = original.Open();
    ASSERT_TRUE(source);
    ASSERT_NO_FATAL_FAILURE(Start(*source, 1024));
    EXPECT_FALSE(Manager->ReopenBlock(Id(9)));
    EXPECT_FALSE(Manager->ReopenBlock(Id(8)));
    EXPECT_EQ(Manager->Inspect().PhysicalReads, 0U);
    auto texture = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(texture);
    std::jthread worker(
        [&]
        {
            auto wrongThread = Manager->ReopenBlock(Id(8));
            ASSERT_FALSE(wrongThread);
            EXPECT_EQ(wrongThread.error(), task::MakeTaskError(task::TaskError::kWrongThread));
        });
    worker.join();
    auto& bytes = original.Files.Pack->Files.at("CompiledAssets/Other.tex");
    bytes.at(148) = std::byte{'Y'};
    auto corrupt = Manager->ReopenBlock(Id(8));
    ASSERT_FALSE(corrupt);
    EXPECT_EQ(corrupt.error(), MakeAssetError(AssetError::kReadFailed));
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    bytes.at(148) = std::byte{'X'};
    std::vector<BlockLease> held;
    auto block = Manager->ReopenBlock(Id(8));
    while (block && held.size() < 40)
    {
        held.push_back(std::move(*block));
        block = Manager->ReopenBlock(Id(8));
    }
    ASSERT_FALSE(block);
    ASSERT_FALSE(held.empty());
    EXPECT_EQ(block.error(), MakeAssetError(AssetError::kLimitExceeded));
    EXPECT_EQ(Manager->Inspect().ReservedBytes, bytes.size() * held.size());
    EXPECT_EQ(Manager->Inspect().Decodes, 1U);
    EXPECT_EQ(texture->Revision(), 1U);
    EXPECT_EQ((*texture->Borrow())->Pixels().front(), std::byte{'X'});
    texture = {};
    DrainReport report;
    EXPECT_EQ(Manager->TryClose(report), std::unexpected(MakeAssetError(AssetError::kBusy)));
    EXPECT_TRUE(std::ranges::any_of(report.Blockers, [](const DrainBlocker& blocker)
                                    { return blocker.Holder == DrainHolder::kBlock && blocker.Id == Id(8); }));
    EXPECT_FALSE(Manager->ReopenBlock(Id(8)));
    held.clear();
    EXPECT_TRUE(Manager->TryClose(report));
}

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
    UpdateReport report;
    EXPECT_FALSE(Manager->CommitUpdate(*update, report));
    const auto rejected = std::ranges::find(report.Groups, false, &UpdateGroupReport::Accepted);
    ASSERT_NE(rejected, report.Groups.end());
    EXPECT_EQ(rejected->Sources.at(Id(9)), 0U);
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
    unsigned delivered{};
    auto earlier = Other.LoadAsync(*Manager, {.Client = *client, .Completion = [&] noexcept { ++delivered; }});
    auto cancelled = Other.LoadAsync(*Manager, {.Client = *client});
    ASSERT_TRUE(earlier && cancelled);
    ASSERT_TRUE(Manager->Pump(0));
    ASSERT_TRUE(old.Arrived(1));
    ASSERT_TRUE(cancelled->Cancel());
    auto refresh = Manager->PrepareUpdate(*b, UpdateReason::kRefresh);
    ASSERT_TRUE(refresh);
    ASSERT_TRUE(Manager->CommitUpdate(*refresh));
    auto current = Other.LoadSynchronous(*Manager);
    ASSERT_TRUE(current);
    EXPECT_EQ((*current->Borrow())->Pixels().front(), std::byte{'Y'});
    ASSERT_TRUE(earlier->IsComplete());
    EXPECT_EQ(earlier->InspectItem(0)->Batch, detail::AssetSourceAccess::Batch(*b).Value);
    const auto transferred = earlier->Get<app::TextureAsset>();
    ASSERT_TRUE(transferred);
    EXPECT_EQ((*transferred->Borrow())->Pixels().front(), std::byte{'Y'});
    ASSERT_TRUE(Manager->Pump(4));
    EXPECT_EQ(delivered, 1U);
    EXPECT_EQ(cancelled->InspectItem(0)->Failure, MakeAssetError(AssetError::kCancelled));
    EXPECT_FALSE(cancelled->Get<app::TextureAsset>());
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
    EXPECT_EQ(delivered, 1U);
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
    UpdateReport report;
    auto failed = Manager->CommitUpdate(*ticket, report);
    ASSERT_EQ(report.Groups.size(), 2U);
    const auto rejected = std::ranges::find(report.Groups, false, &UpdateGroupReport::Accepted);
    ASSERT_NE(rejected, report.Groups.end());
    ASSERT_EQ(rejected->Failures.size(), 1U);
    EXPECT_EQ(rejected->Failures.front().Stage, UpdateStage::kCommit);
    const auto migration = std::ranges::find(report.Groups, true, &UpdateGroupReport::Accepted);
    ASSERT_NE(migration, report.Groups.end());
    EXPECT_TRUE(migration->Changes.empty());
    EXPECT_EQ(migration->Sources.at(Id(8)), report.ProposedBatch);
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
