#include "AssetFixture.h"
#include "FakeFrameBackend.h"
#include "NativeSurface.h"
#include "RecordTable.h"
#include "RenderFixture.h"
#include "RenderSceneStore.h"
#include "RenderWorldFixture.h"
#include "SceneTransfers.h"
#include "StageStartup.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetModule.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <CpuAssetLoader.h>
#include <Deployment/AssetSourceAdapter.h>
#include <Deployment/Catalog.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputModule.h>
#include <LogTypes.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <ScopeAccess.h>
#include <TaskModule.h>
#include <World.h>
#include <WorldRenderScene.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace
{
using renderer::detail::RendererSessionTestAccess;
using renderer::test::View;

constexpr std::string_view kTileMaterial = "07000000000000000000000000000000";
constexpr std::string_view kTile = "08000000000000000000000000000000";
constexpr std::string_view kOptional = "09000000000000000000000000000000";
constexpr std::string_view kShared = "0e000000000000000000000000000000";
constexpr auto kWallPath = "CompiledAssets/Wall.tex";
constexpr auto kMeshPath = "CompiledAssets/Panel.bin";

struct SoftPair
{
    bool Share{};
    char Pixel{'z'};
};

// 仅测试提供 Shader 产品。一个字节对应反射出的资源槽位，正式 FSL 继续独立交付。
struct InterfaceCodec
{
    static Result<Footprint> Estimate(const ProductInfo& /*product*/)
    {
        return Footprint{.ResidentBytes = sizeof(app::ShaderInterface), .ScratchBytes = sizeof(app::ShaderInterface)};
    }
    static Result<app::ShaderInterface> Read(const DecodeInput& input)
    {
        const auto bytes = input.Block().View();
        if (bytes.size() != 1U)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        return app::ShaderInterface{.RequiredBindings = std::to_integer<unsigned>(bytes.front())};
    }
    static std::uint64_t Size(const app::ShaderInterface& value) { return sizeof(value); }
};

const module::ModuleDefinition* QueryShaderProvider() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xd8}, std::byte{0x17}}},
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "Shader test",
                .BuildIdentity = {},
            },
        .RegisterModule =
            [](module::RegistrationContext& context) noexcept
        {
            return DeclareCpuLoader<app::ShaderInterface, InterfaceCodec>(
                context, module::DeclarationId{.Bytes = {std::byte{0xd8}, std::byte{0x19}}}, "test-interface");
        },
    };
    return &kDefinition;
}

struct ShaderSet
{
    char Vertex;
    char Fragment;
};

Bundle Stage(char pixel, bool rebind = false, bool changeMesh = false, std::string_view softTarget = kTile,
             const SoftPair* pair = nullptr, std::string_view softParent = kOptional, bool wide = false,
             const ShaderSet* shaders = nullptr)
{
    Bundle files;
    files.Entry.Catalogs.clear();
    files.Entry.Install = {};
    Json products = Json::array();
    Json members = Json::array();
    const auto add = [&](std::string_view id, std::string_view kind, std::string_view encoding,
                         const std::string& member, const std::string& bytes, Json dependencies = Json::array())
    {
        products.push_back({
            {"asset", id},
            {"subId", 0},
            {"kind", kind},
            {"encoding", encoding},
            {"encodingVersion", 1},
            {"member", member},
            {"dependencies", std::move(dependencies)},
        });
        members.push_back(Member(member, bytes));
        files.Pack->Files["CompiledAssets/" + member] = AsBytes(bytes);
    };
    auto mesh = Triangle();
    if (changeMesh)
    {
        Word(mesh, 816, 0x40000000);
    }
    auto wall = Dds();
    wall.at(148) = pixel;
    if (wide)
    {
        wall.resize(156);
        Word(wall, 8, 0x21005);
        Word(wall, 16, 2);
        Word(wall, 132, 2);
    }
    auto tile = Dds();
    tile.at(148) = 't';
    const auto material = [&](std::string_view id, std::string_view texture, const std::string& member)
    {
        add(id, "Material", "material-recipe", member, Cbor({"PGMATERIAL", 1U, id, {texture, 0U, 7U, 0U, 0U, 0U}}),
            Json::array({Edge(texture, "Texture", true)}));
    };
    add(softParent, "Material", "material-recipe", "Optional.recipe",
        Cbor({"PGMATERIAL", 1U, softParent, {softTarget, 0U, 7U, 1U, 0U, 0U}}),
        Json::array({Edge(softTarget, "Texture", false)}));
    add(kMesh, "Mesh", "geometry-tf", "Panel.bin", mesh);
    material(kTileMaterial, kTile, "Tile.recipe");
    add(kTile, "Texture", "dds", "Tile.tex", tile);
    material(kMaterial, rebind ? kTile : kTexture, "Wall.recipe");
    add(kTexture, "Texture", "dds", "Wall.tex", wall);
    if (shaders != nullptr)
    {
        constexpr std::string_view kVertex = "10000000000000000000000000000000";
        constexpr std::string_view kFragment = "11000000000000000000000000000000";
        constexpr std::string_view kOther = "12000000000000000000000000000000";
        add(kVertex, "Shader", "test-interface", "Main.vert", std::string(1, shaders->Vertex));
        add(kFragment, "Shader", "test-interface", "Main.frag", std::string(1, shaders->Fragment),
            Json::array({Edge(kVertex, "Shader", true)}));
        add(kOther, "Shader", "test-interface", "Other.comp", std::string(1, 1));
    }
    if (pair != nullptr)
    {
        // 就绪目标未变时，两个 Soft 父分别成组，按产品顺序先于各自的旧纹理和共享目标提交。
        constexpr std::string_view kA = "0a000000000000000000000000000000";
        constexpr std::string_view kB = "0b000000000000000000000000000000";
        constexpr std::string_view kX = "0c000000000000000000000000000000";
        constexpr std::string_view kY = "0d000000000000000000000000000000";
        const auto soft = [&](std::string_view id, std::string_view texture, const std::string& member)
        {
            add(id, "Material", "material-recipe", member, Cbor({"PGMATERIAL", 1U, id, {texture, 0U, 7U, 1U, 0U, 0U}}),
                Json::array({Edge(texture, "Texture", false)}));
        };
        soft(kA, pair->Share ? kShared : kX, "Xa.recipe");
        soft(kB, pair->Share ? kShared : kY, "Xb.recipe");
        tile.at(148) = 'x';
        add(kX, "Texture", "dds", "Xx.tex", tile);
        tile.at(148) = 'y';
        add(kY, "Texture", "dds", "Xy.tex", tile);
        tile.at(148) = pair->Pixel;
        add(kShared, "Texture", "dds", "Xz.tex", tile);
    }
    std::ranges::sort(products.get_ref<Json::array_t&>(),
                      [](const auto& left, const auto& right) { return left.at("asset") < right.at("asset"); });
    std::ranges::sort(members.get_ref<Json::array_t&>(),
                      [](const auto& left, const auto& right) { return left.at("name") < right.at("name"); });
    files.AddCatalog("Project", "Catalog.json", products, members);
    return files;
}

scene::SceneRenderable Panel(unsigned material = 5)
{
    return {
        .Mesh = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"}},
        .Material =
            {
                .Value = {},
                .Product = scene::ResourceProduct{.Asset = Id(material).Asset.Bytes, .Kind = "Material"},
            },
    };
}

struct Ids
{
    renderer::MeshId Mesh;
    renderer::MaterialId Material;
    renderer::TextureId Texture;
    bool operator==(const Ids&) const = default;
};

struct RenderUpdate : testing::Test
{
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    Bundle Files = Stage('a');
    std::unique_ptr<project::StageSession> Current;
    module::ScopeBorrow<renderer::RendererSession> Session;
    View First;
    View Second;

protected:
    void SetUp() override
    {
        const std::array queries{
            task::QueryTaskModule,
            QueryAssetModule,
            ecs::QueryEcsModule,
            input::QueryInputModule,
            renderer::test::QueryTestRenderer,
            app::QueryApplicationModule,
            renderer::test::QueryTestBridge,
            QueryShaderProvider,
        };
        engine::HostStartupConfig config;
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = log::OutputMask::kNone;
        ASSERT_TRUE(Host.Start(config, Report));
        auto view = Files.Open();
        ASSERT_TRUE(view) << view.error().Field;
        std::string diagnostic;
        auto stage = project::StartStageSession(Host, std::move(*view), "", {}, diagnostic);
        ASSERT_TRUE(stage) << diagnostic;
        Current = std::make_unique<project::StageSession>(std::move(*stage));
        auto access = renderer::AcquireRenderer(Host);
        ASSERT_TRUE(access);
        auto session = access->TryBorrow();
        ASSERT_TRUE(session);
        Session = std::move(*session);
        ASSERT_TRUE(Session->Open({}));
        for (auto* target : {&First, &Second})
        {
            ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, Report, *Session, *target));
            target->World->Native().entity().set(Panel());
            ASSERT_NO_FATAL_FAILURE(Sync(*target));
        }
    }

    void Sync(View& view) const
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;)
        {
            const auto result = view.Bridge->Sync(*view.World, *Session);
            if (result)
            {
                return;
            }
            ASSERT_EQ(result.error(),
                      renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kBusy));
            ASSERT_LT(std::chrono::steady_clock::now(), deadline);
            std::this_thread::yield();
        }
    }

    void Close(View& view)
    {
        if (view.Scope.IsValid())
        {
            view.World.Release();
            view.Bridge.Release();
            EXPECT_TRUE(Host.BeginCloseScope(view.Scope, Report));
            EXPECT_TRUE(Host.TryFinishCloseScope(view.Scope, Report));
            view.Scope = {};
        }
    }

    void TearDown() override
    {
        Close(First);
        Close(Second);
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
            Session.Release();
        }
        Current.reset();
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }

    [[nodiscard]] auto& Backend() const { return RendererSessionTestAccess::FakeBackend(*Session); }
    [[nodiscard]] auto& Manager() const { return Current->Assets->Manager(); }
    [[nodiscard]] const auto& Records(const View& view) const
    {
        return *RendererSessionTestAccess::Scenes(*Session).Find(view.Scene);
    }
    [[nodiscard]] Ids Resources(const View& view) const
    {
        const auto& records = Records(view);
        Ids ids;
        records.Instances.Visit(
            [&](auto, const auto& instance)
            {
                if (ids.Material == renderer::MaterialId{})
                {
                    ids.Mesh = instance.Mesh;
                    ids.Material = instance.Material;
                    ids.Texture = records.Materials.Find(ids.Material.Key)->Texture;
                }
            });
        return ids;
    }
    [[nodiscard]] auto Both() const { return std::array{Resources(First), Resources(Second)}; }
    [[nodiscard]] auto Hashes() const
    {
        return std::array{
            Digest(Backend().TextureContent(Resources(First).Texture)),
            Digest(Backend().TextureContent(Resources(Second).Texture)),
        };
    }
    [[nodiscard]] Status Refresh(const Bundle& files, UpdateReason reason = UpdateReason::kRefresh) const
    {
        auto view = files.Open();
        if (!view)
        {
            ADD_FAILURE() << view.error().Field;
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        return Current->Refresh(std::move(*view), reason);
    }
    [[nodiscard]] Result<UpdateTicket> Prepare(const Bundle& files)
    {
        auto view = files.Open();
        if (!view)
        {
            ADD_FAILURE() << view.error().Field;
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
        if (!source)
        {
            return std::unexpected(source.error());
        }
        return Manager().PrepareUpdate(std::move(*source), UpdateReason::kRefresh);
    }
};

TEST_F(RenderUpdate, PartialAcceptance)
{
    auto texture = AssetRef<app::TextureAsset>(Id(6)).Get(Manager());
    ASSERT_TRUE(texture && *texture);
    const auto oldRevision = texture->Revision();
    const auto prior = Manager().Inspect().InitialBatch;
    const auto next = Stage('b', false, true);
    Backend().Controls().FailReplacement = Resources(Second).Texture;
    auto ticket = Prepare(next);
    ASSERT_TRUE(ticket);
    UpdateReport report;
    const auto status = Manager().CommitUpdate(*ticket, report);
    ASSERT_FALSE(status);
    EXPECT_NE(report.ProposedBatch, prior);
    unsigned acceptedGroups{};
    unsigned rejectedGroups{};
    unsigned migrations{};
    for (const auto& group : report.Groups)
    {
        if (!group.Accepted)
        {
            ++rejectedGroups;
            EXPECT_EQ(group.Products, (std::vector{Id(5), Id(6)}));
            EXPECT_EQ(group.Sources.at(Id(5)), prior);
            EXPECT_EQ(group.Sources.at(Id(6)), prior);
            EXPECT_TRUE(group.Changes.empty());
            ASSERT_EQ(group.Failures.size(), 1U);
            const auto& failure = group.Failures.front();
            EXPECT_EQ(failure.Cause, status.error());
            EXPECT_EQ(failure.Stage, UpdateStage::kPrepare);
            EXPECT_EQ(failure.Chain, (std::vector{Id(5), Id(6)}));
        }
        else if (!group.Changes.empty())
        {
            ++acceptedGroups;
            EXPECT_EQ(group.Products, std::vector{Id(4)});
            EXPECT_EQ(group.Sources.at(Id(4)), report.ProposedBatch);
        }
        else
        {
            ++migrations;
            for (const auto id : group.Products)
            {
                EXPECT_EQ(group.Sources.at(id), report.ProposedBatch);
            }
        }
    }
    EXPECT_EQ(acceptedGroups, 1U);
    EXPECT_EQ(rejectedGroups, 1U);
    EXPECT_EQ(migrations, 2U);
    EXPECT_EQ(texture->Revision(), oldRevision);
    Files.Pack->Files.erase(kMeshPath);
    next.Pack->Files.erase(kWallPath);
    Backend().Controls().FailReplacement.reset();
    ASSERT_TRUE(Session->Reopen({}));
    const auto reopened = std::array{Files.Pack->Reads[kWallPath], next.Pack->Reads[kMeshPath]};
    const decltype(reopened) expectedMixedSources{3U, 3U};
    EXPECT_EQ(reopened, expectedMixedSources);
}

TEST_F(RenderUpdate, TextureLayout)
{
    const auto handles = Both();
    UpdateReport report;
    {
        auto ticket = Prepare(Stage('b', false, false, kTile, nullptr, kOptional, true));
        ASSERT_TRUE(ticket);
        ASSERT_TRUE(Manager().CommitUpdate(*ticket, report));
    }
    EXPECT_EQ(Both(), handles);
    const auto changed = std::ranges::find_if(report.Groups, [](const auto& group) { return !group.Changes.empty(); });
    ASSERT_NE(changed, report.Groups.end());
    ASSERT_EQ(changed->Changes.size(), 2U);
    const auto& texture = changed->Changes.front();
    EXPECT_EQ(texture.Id, Id(6));
    EXPECT_TRUE(texture.Has(ChangeFlag::kContent));
    EXPECT_TRUE(texture.Has(ChangeFlag::kLayout));
    EXPECT_EQ(texture.Details.Encoding, "dds");
    EXPECT_EQ(texture.Details.Width, 2U);
    EXPECT_EQ(texture.Details.Height, 1U);
    const auto& material = changed->Changes.back();
    EXPECT_EQ(material.Id, Id(5));
    EXPECT_TRUE(material.Has(ChangeFlag::kDependencies));
    ASSERT_EQ(material.Details.Dependencies.size(), 1U);
    EXPECT_EQ(material.Details.Dependencies.front().Id, texture.Id);
}

TEST_F(RenderUpdate, ShaderInterface)
{
    const auto package = [](ShaderSet shaders)
    { return Stage('a', false, false, kTile, nullptr, kOptional, false, &shaders); };
    const std::array main{Id(0x10), Id(0x11)};
    const std::array other{Id(0x12)};
    const auto initial = package({.Vertex = 1, .Fragment = 2});
    auto first = Prepare(initial);
    ASSERT_TRUE(first);
    ASSERT_TRUE(Manager().CommitUpdate(*first));
    EXPECT_EQ(initial.Pack->Reads["CompiledAssets/Main.vert"], 0U);
    auto graphics = Current->Assets->BindShaderPipeline(main, 7);
    auto compute = Current->Assets->BindShaderPipeline(other, 1);
    ASSERT_TRUE(graphics && compute);
    const auto checks = (*graphics)->InterfaceChecks;
    const auto unrelated = (*compute)->InterfaceChecks;
    auto vertex = AssetRef<app::ShaderInterface>(main.front()).Get(Manager());
    ASSERT_TRUE(vertex && *vertex);
    EXPECT_EQ((*vertex->Borrow())->RequiredBindings, 1U);
    const auto compatible = package({.Vertex = 3, .Fragment = 4});
    auto update = Prepare(compatible);
    ASSERT_TRUE(update);
    EXPECT_EQ((*vertex->Borrow())->RequiredBindings, 1U);
    UpdateReport report;
    ASSERT_TRUE(Manager().CommitUpdate(*update, report));
    const auto acceptedBatch = report.ProposedBatch;
    EXPECT_EQ((*graphics)->InterfaceChecks, checks + 1);
    EXPECT_EQ((*compute)->InterfaceChecks, unrelated);
    EXPECT_EQ((*vertex->Borrow())->RequiredBindings, 3U);
    EXPECT_EQ(vertex->Revision(), 2U);
    const auto changed = std::ranges::find_if(report.Groups, [](const auto& group) { return !group.Changes.empty(); });
    ASSERT_NE(changed, report.Groups.end());
    ASSERT_EQ(changed->Changes.size(), 2U);
    for (const auto& change : changed->Changes)
    {
        EXPECT_TRUE(change.Has(ChangeFlag::kLayout));
    }
    auto rejected = Prepare(package({.Vertex = 1, .Fragment = 8}));
    ASSERT_TRUE(rejected);
    EXPECT_FALSE(Manager().CommitUpdate(*rejected, report));
    const auto failed = std::ranges::find(report.Groups, false, &UpdateGroupReport::Accepted);
    ASSERT_NE(failed, report.Groups.end());
    ASSERT_EQ(failed->Failures.size(), 1U);
    EXPECT_EQ(failed->Failures.front().Stage, UpdateStage::kPrepare);
    EXPECT_EQ(failed->Failures.front().Cause, MakeAssetError(AssetError::kTypeMismatch));
    EXPECT_EQ(failed->Sources.at(main.front()), acceptedBatch);
    EXPECT_EQ(failed->Sources.at(main.back()), acceptedBatch);
    EXPECT_EQ((*graphics)->InterfaceChecks, checks + 2);
    EXPECT_EQ((*compute)->InterfaceChecks, unrelated);
    EXPECT_EQ((*vertex->Borrow())->RequiredBindings, 3U);
    EXPECT_EQ(vertex->Revision(), 2U);
    auto late = Prepare(package({.Vertex = 7, .Fragment = 4}));
    ASSERT_TRUE(late);
    {
        const std::array vertexOnly{main.front()};
        const auto added = Current->Assets->BindShaderPipeline(vertexOnly, 3);
        ASSERT_TRUE(added);
        EXPECT_FALSE(Manager().CommitUpdate(*late, report));
        EXPECT_EQ(vertex->Revision(), 2U);
    }
    auto retry = Prepare(package({.Vertex = 7, .Fragment = 4}));
    ASSERT_TRUE(retry);
    ASSERT_TRUE(Manager().CommitUpdate(*retry, report));
    EXPECT_EQ(vertex->Revision(), 3U);
    EXPECT_EQ((*compute)->InterfaceChecks, unrelated);
}

TEST_F(RenderUpdate, SecondSceneRejects)
{
    const auto original = Both();
    const auto previous = Hashes();
    const auto texture = AssetRef<app::TextureAsset>(Id(6)).Get(Manager());
    const auto mesh = AssetRef<app::MeshAsset>(Id(4)).Get(Manager());
    ASSERT_TRUE(texture && mesh);
    const auto next = Stage('b', false, true);
    Backend().Controls().FailReplacement = original.back().Texture;
    const auto rejected = Refresh(next);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(renderer::GetRendererCause(rejected.error()), renderer::RendererError::kAssetUploadFailed);
    EXPECT_EQ(Hashes(), previous);
    EXPECT_EQ(Both(), original);
    EXPECT_EQ(texture->Revision(), 1U);
    EXPECT_EQ(mesh->Revision(), 2U);
    EXPECT_EQ(Backend().Observations().MemoryTexturePreparations.size(), 4U);
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size(), 2U);
    EXPECT_EQ(Backend().Observations().MemoryMeshUploads.size(), 4U);
    Files.Pack->Files.erase(kMeshPath);
    next.Pack->Files.erase(kWallPath);
    Backend().Controls().FailReplacement.reset();
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Both(), original);
    EXPECT_EQ(Hashes(), previous);
    EXPECT_EQ(Files.Pack->Reads[kWallPath], 3U);
    EXPECT_EQ(next.Pack->Reads[kMeshPath], 3U);
}

TEST_F(RenderUpdate, RepackAndRollback)
{
    const auto original = Both();
    const auto texture = AssetRef<app::TextureAsset>(Id(6)).Get(Manager());
    ASSERT_TRUE(texture);
    const auto weak = texture->Weak();
    auto old = texture->Borrow();
    ASSERT_TRUE(old);
    const auto before = detail::RecordTable::Of(Manager()).Inspect(Id(6)).Generation;
    std::vector<unsigned> revisions;
    const auto observe = [&]
    {
        const auto revision = texture->Revision();
        ASSERT_TRUE(revision);
        revisions.push_back(static_cast<unsigned>(*revision));
    };
    observe();
    const auto changed = Stage('b');
    Backend().Controls().FailReplacement = original.back().Texture;
    EXPECT_FALSE(Refresh(changed));
    observe();
    Backend().Controls().FailReplacement.reset();
    ASSERT_TRUE(Refresh(changed));
    observe();
    EXPECT_EQ((*old)->Pixels().front(), std::byte{'a'});
    auto promoted = weak.Lock();
    ASSERT_TRUE(promoted);
    auto current = promoted->Borrow();
    ASSERT_TRUE(current);
    EXPECT_EQ((*current)->Pixels().front(), std::byte{'b'});
    const auto hashes = Hashes();
    EXPECT_EQ(Backend().TextureContent(original.back().Texture).front(), 'b');
    EXPECT_EQ(hashes.front(), hashes.back());
    const auto uploads = Backend().Observations().MemoryTexturePreparations.size();
    const auto repack = Stage('b');
    ASSERT_TRUE(Refresh(repack, UpdateReason::kMigration));
    observe();
    EXPECT_EQ(Backend().Observations().MemoryTexturePreparations.size() - uploads, 0U);
    changed.Pack->Files.clear();
    ASSERT_TRUE(Session->Reopen({}));
    observe();
    EXPECT_EQ(Both(), original);
    EXPECT_EQ(Hashes(), hashes);
    EXPECT_EQ(repack.Pack->Reads[kWallPath], 2U);
    ASSERT_TRUE(Refresh(Files, UpdateReason::kRollback));
    observe();
    EXPECT_EQ(revisions, (std::vector<unsigned>{1, 1, 2, 2, 2, 3}));
    EXPECT_EQ(detail::RecordTable::Of(Manager()).Inspect(Id(6)).Generation, before);
    EXPECT_EQ((*current)->Pixels().front(), std::byte{'b'});
    EXPECT_EQ(Manager().Inspect().Borrows, 2U);
    *current = {};
    *old = {};
    EXPECT_EQ(Manager().Inspect().Borrows, 0U);
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Backend().TextureContent(original.front().Texture).front(), 'a');
}

TEST_F(RenderUpdate, ReopenBetweenPrepareAndCommit)
{
    const auto previous = Hashes();
    const auto original = Both();
    const auto next = Stage('b');
    auto ticket = Prepare(next);
    ASSERT_TRUE(ticket);
    ASSERT_TRUE(Session->Reopen({}));
    const auto uploads = Backend().Observations().MemoryTextureUploads.size();
    EXPECT_FALSE(Manager().CommitUpdate(*ticket));
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size() - uploads, 0U);
    EXPECT_EQ(Hashes(), previous);
    EXPECT_EQ(Both(), original);
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Hashes(), previous);
    EXPECT_EQ(next.Pack->Reads[kWallPath], 1U);
}

TEST_F(RenderUpdate, MaterialChangesTexture)
{
    First.World->Native().entity().set(Panel(7));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    const auto before = Both();
    const auto uploads = Backend().Observations().MemoryTextureUploads.size();
    const auto next = Stage('a', true);
    ASSERT_TRUE(Refresh(next));
    const auto after = Both();
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        EXPECT_EQ(after.at(i).Mesh, before.at(i).Mesh);
        EXPECT_EQ(after.at(i).Material, before.at(i).Material);
        EXPECT_NE(after.at(i).Texture, before.at(i).Texture);
        EXPECT_EQ(Backend().TextureContent(after.at(i).Texture).front(), 't');
    }
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size() - uploads, 1U);
    EXPECT_EQ(Records(First).Textures.Find(after.front().Texture.Key)->Users, 2U);
    EXPECT_EQ(Records(First).Textures.Find(before.front().Texture.Key), nullptr);
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Both(), after);
    ASSERT_TRUE(Refresh(Files, UpdateReason::kRollback));
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 'a');
}

TEST_F(RenderUpdate, AbortNewMaterialTarget)
{
    const auto original = Both();
    const auto next = Stage('a', true);
    const auto ticket = Prepare(next);
    ASSERT_TRUE(ticket);
    EXPECT_EQ(Both(), original);
    EXPECT_EQ(Backend().Observations().MemoryTexturePreparations.size(), 4U);
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size(), 2U);
    ASSERT_TRUE(Manager().AbortUpdate(*ticket));
    EXPECT_TRUE(Backend().Observations().MemoryTextureStorage.back().expired());
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Both(), original);
    ASSERT_TRUE(Refresh(next));
    for (const auto& ids : Both())
    {
        EXPECT_EQ(Backend().TextureContent(ids.Texture).front(), 't');
    }
    EXPECT_EQ(next.Pack->Reads["CompiledAssets/Tile.tex"], 2U);
}

TEST_F(RenderUpdate, LateOldUpload)
{
    auto& work = Backend().Work();
    auto input = std::make_shared<int>();
    const std::weak_ptr<int> guard = input;
    const auto old = work.Begin(std::move(input));
    ASSERT_TRUE(old);
    auto ticket = Prepare(Stage('c'));
    ASSERT_TRUE(ticket);
    ASSERT_TRUE(Session->Reopen({}));
    auto replacement = std::make_shared<int>();
    const std::weak_ptr<int> fresh = replacement;
    const auto next = work.Begin(std::move(replacement));
    ASSERT_TRUE(next);
    EXPECT_EQ(next->Serial, old->Serial);
    EXPECT_NE(next->DeviceGeneration, old->DeviceGeneration);
    EXPECT_FALSE(Manager().CommitUpdate(*ticket));
    EXPECT_FALSE(guard.expired());
    work.ReadEnded(*old);
    work.ReadEnded(*old);
    work.Collect();
    EXPECT_TRUE(guard.expired());
    EXPECT_FALSE(fresh.expired());
    work.ReadEnded(*next);
    work.Collect();
    EXPECT_TRUE(fresh.expired());
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 'a');
}

TEST_F(RenderUpdate, VisibilityChanges)
{
    const auto next = Stage('b');
    auto ticket = Prepare(next);
    ASSERT_TRUE(ticket);
    First.World->Native().entity().set(Panel());
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    EXPECT_FALSE(Manager().CommitUpdate(*ticket));
    ticket = Prepare(next);
    ASSERT_TRUE(ticket);
    Close(Second);
    EXPECT_FALSE(Manager().CommitUpdate(*ticket));
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 'a');
    ASSERT_TRUE(Refresh(next));
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 'b');
}

TEST_F(RenderUpdate, VisibleSoftRebindAfterMigration)
{
    First.World->Native().entity().set(Panel(9));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    const auto wall = Resources(First).Texture;
    const auto uploads = Backend().Observations().MemoryTextureUploads.size();
    ASSERT_TRUE(Refresh(Stage('a', false, false, kTexture)));
    EXPECT_EQ(Records(First).Textures.Find(wall.Key)->Users, 2U);
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size(), uploads);
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Records(First).Textures.Find(wall.Key)->Users, 2U);
}

TEST_F(RenderUpdate, SoftUserKeepsUpdatedTextureAfterHardDeparture)
{
    ASSERT_TRUE(Refresh(Stage('a', false, false, kTexture)));
    const auto wall = Resources(First).Texture;
    First.World->Native().entity().set(Panel(9));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    ASSERT_EQ(Records(First).Textures.Find(wall.Key)->Users, 2U);

    ASSERT_TRUE(Refresh(Stage('b', true, false, kTexture)));
    const auto* retained = Records(First).Textures.Find(wall.Key);
    ASSERT_NE(retained, nullptr);
    EXPECT_EQ(retained->Users, 1U);
    EXPECT_EQ(Backend().TextureContent(wall).front(), 'b');
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Backend().TextureContent(wall).front(), 'b');
}

TEST_F(RenderUpdate, LastHardUserRetiresAfterSoftDeparture)
{
    // 软引用先提交，后提交的 Hard 组同时携带旧纹理的来源迁移。
    constexpr std::string_view kEarlyMaterial = "03000000000000000000000000000000";
    ASSERT_TRUE(Refresh(Stage('a', false, false, kTexture, nullptr, kEarlyMaterial)));
    const auto wall = Resources(First).Texture;
    First.World->Native().entity().set(Panel(3));
    First.World->Native().entity().set(Panel(7));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    ASSERT_EQ(Records(First).Textures.Find(wall.Key)->Users, 2U);

    const auto next = Stage('a', true, false, kTile, nullptr, kEarlyMaterial);
    ASSERT_TRUE(Refresh(next));
    EXPECT_EQ(Records(First).Textures.Find(wall.Key), nullptr);
    // 不经过下一轮 World 同步，直接重建设备也不能读取已退役的原件。
    ASSERT_EQ(next.Pack->Files.erase(kWallPath), 1U);
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 't');
}

TEST_F(RenderUpdate, VisibleSoftRebindLoadsColdTarget)
{
    SoftPair pair;
    const auto initial = Stage('a', false, false, kTile, &pair);
    ASSERT_TRUE(Refresh(initial));
    First.World->Native().entity().set(Panel(9));
    First.World->Native().entity().set(Panel(10));
    Second.World->Native().entity().set(Panel(10));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    ASSERT_NO_FATAL_FAILURE(Sync(Second));
    const AssetRef<app::TextureAsset> target(Id(14));
    ASSERT_FALSE(target.IsValid(Manager()));
    const auto previous = AssetRef<app::MaterialAsset>(Id(10)).Get(Manager());
    ASSERT_TRUE(previous);
    const auto old = previous->Borrow();
    ASSERT_TRUE(old);
    pair.Share = true;
    pair.Pixel = 'w';
    const auto next = Stage('a', false, true, kShared, &pair);
    const auto before = Manager().Inspect();
    const auto ticket = Prepare(next);
    ASSERT_TRUE(ticket);
    EXPECT_FALSE(target.IsValid(Manager()));
    EXPECT_GT(Manager().Inspect().ReservedBytes, before.ReservedBytes);
    ASSERT_TRUE(Manager().AbortUpdate(*ticket));
    EXPECT_FALSE(target.IsValid(Manager()));
    EXPECT_EQ(Manager().Inspect().ReservedBytes, before.ReservedBytes);
    Backend().Controls().FailReplacement =
        renderer::TextureId{.Scene = Second.Scene, .Key = Records(Second).Textures.Next()};
    const auto rejected = Refresh(next);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(renderer::GetRendererCause(rejected.error()), renderer::RendererError::kAssetUploadFailed);
    Backend().Controls().FailReplacement.reset();
    EXPECT_FALSE(target.IsValid(Manager()));
    EXPECT_EQ(detail::RecordTable::Of(Manager()).Inspect(Id(10)).Revision, 1U);
    EXPECT_EQ(detail::RecordTable::Of(Manager()).Inspect(Id(4)).Revision, 2U);
    ASSERT_TRUE(Session->Reopen({}));
    ASSERT_TRUE(Refresh(next));
    EXPECT_TRUE(target.IsValid(Manager()));
    EXPECT_EQ(detail::RecordTable::Of(Manager()).Inspect(Id(14)).External, 3U);
    EXPECT_EQ(next.Pack->Reads["CompiledAssets/Xz.tex"], 3U);
    EXPECT_EQ(next.Pack->Reads["CompiledAssets/Xy.tex"], 0U);
    EXPECT_EQ((*old)->BaseColor.GetProductId(), Id(12));
    const auto current = previous->Borrow();
    ASSERT_TRUE(current);
    EXPECT_EQ((*current)->BaseColor.GetProductId(), Id(14));
    ASSERT_TRUE(Session->Reopen({}));
    for (const auto* view : {&First, &Second})
    {
        const auto wall = Resources(*view).Texture;
        unsigned matches{};
        Records(*view).Textures.Visit(
            [&](auto key, const auto&)
            {
                if (key != wall.Key)
                {
                    ++matches;
                    EXPECT_EQ(Backend().TextureContent({.Scene = view->Scene, .Key = key}).front(), 'w');
                }
            });
        EXPECT_EQ(matches, 1U);
    }
}

TEST_F(RenderUpdate, ColdSoftTargetHonorsBudget)
{
    Close(First);
    Close(Second);
    const auto source = Current->Assets->Source();
    Current->Assets.reset();
    constexpr std::uint64_t kLimit = 4096;
    auto reopened = app::OpenHostAssets(Host, source, {.Resident = kLimit, .Soft = {}});
    ASSERT_TRUE(reopened);
    Current->Assets = std::move(*reopened);
    ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, Report, *Session, First));
    SoftPair pair;
    ASSERT_TRUE(Refresh(Stage('a', false, false, kTile, &pair)));
    First.World->Native().entity().set(Panel(10));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    std::vector<BlockLease> blocks;
    const auto count = (kLimit - Manager().Inspect().ResidentBytes) / Files.Pack->Files.at(kWallPath).size();
    for (std::uint64_t i = 0; i < count; ++i)
    {
        auto block = Manager().ReopenBlock(Id(12));
        ASSERT_TRUE(block);
        blocks.push_back(std::move(*block));
    }
    pair.Share = true;
    const auto next = Stage('a', false, false, kTile, &pair);
    const auto denied = Refresh(next);
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error(), MakeAssetError(AssetError::kLimitExceeded));
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 'x');
    blocks.clear();
    ASSERT_TRUE(Refresh(next));
    EXPECT_EQ(Backend().TextureContent(Resources(First).Texture).front(), 'z');
}

TEST_F(RenderUpdate, IndependentSoftParentsJoinVisibleTarget)
{
    SoftPair pair;
    const auto refresh = [&] { return Refresh(Stage('a', false, false, kShared, &pair)); };
    ASSERT_TRUE(refresh());
    for (const auto material : {9U, 10U, 11U})
    {
        First.World->Native().entity().set(Panel(material));
    }
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    const auto uploads = Backend().Observations().MemoryTextureUploads.size();
    pair.Share = true;
    ASSERT_TRUE(refresh());
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size(), uploads);
    ASSERT_TRUE(Session->Reopen({}));
    const auto wall = Resources(First).Texture;
    unsigned matches{};
    Records(First).Textures.Visit(
        [&](auto key, const auto& texture)
        {
            if (key != wall.Key)
            {
                ++matches;
                EXPECT_EQ(texture.Users, 3U);
                EXPECT_EQ(Backend().TextureContent({.Scene = First.Scene, .Key = key}).front(), 'z');
            }
        });
    EXPECT_EQ(matches, 1U);
}

TEST_F(RenderUpdate, IndependentSoftParentsShareNewTarget)
{
    SoftPair pair;
    const auto refresh = [&] { return Refresh(Stage('a', false, false, kTile, &pair)); };
    ASSERT_TRUE(refresh());
    const auto left = First.World->Native().entity().set(Panel(10));
    const auto right = First.World->Native().entity().set(Panel(11));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    const auto wall = Resources(First).Texture;
    const auto target = AssetRef<app::TextureAsset>(Id(14)).LoadSynchronous(Manager());
    ASSERT_TRUE(target);
    const auto otherTextures = [&]
    {
        std::vector<renderer::TextureId> ids;
        Records(First).Textures.Visit(
            [&](auto key, const auto&)
            {
                if (key != wall.Key)
                {
                    ids.push_back({.Scene = First.Scene, .Key = key});
                }
            });
        return ids;
    };
    const auto original = otherTextures();
    ASSERT_EQ(original.size(), 2U);
    pair.Share = true;
    const auto uploads = Backend().Observations().MemoryTextureUploads.size();
    const auto cancelled = Prepare(Stage('a', false, false, kTile, &pair));
    ASSERT_TRUE(cancelled);
    ASSERT_TRUE(Manager().AbortUpdate(*cancelled));
    EXPECT_EQ(otherTextures(), original);
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size(), uploads);
    EXPECT_TRUE(Backend().Observations().MemoryTextureStorage.back().expired());
    const auto preparations = Backend().Observations().MemoryTexturePreparations.size();
    ASSERT_TRUE(refresh());
    EXPECT_EQ(Backend().Observations().MemoryTexturePreparations.size() - preparations, 1U);
    EXPECT_EQ(Backend().Observations().MemoryTextureUploads.size() - uploads, 1U);
    const auto shared = otherTextures();
    ASSERT_EQ(shared.size(), 1U);
    for (const auto id : shared)
    {
        EXPECT_EQ(Records(First).Textures.Find(id.Key)->Users, 2U);
    }
    pair.Pixel = 'v';
    ASSERT_TRUE(refresh());
    EXPECT_EQ(otherTextures(), shared);
    for (const auto id : shared)
    {
        EXPECT_EQ(Backend().TextureContent(id).front(), 'v');
    }
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(otherTextures(), shared);
    for (const auto id : shared)
    {
        EXPECT_EQ(Backend().TextureContent(id).front(), 'v');
    }
    const auto first = AssetRef<app::TextureAsset>(Id(12)).LoadSynchronous(Manager());
    const auto second = AssetRef<app::TextureAsset>(Id(13)).LoadSynchronous(Manager());
    ASSERT_TRUE(first && second);
    pair.Share = false;
    ASSERT_TRUE(refresh());
    ASSERT_TRUE(Session->Reopen({}));
    const auto split = otherTextures();
    ASSERT_EQ(split.size(), 2U);
    EXPECT_EQ(Records(First).Textures.Find(shared.front().Key), nullptr);
    std::vector<char> pixels;
    for (const auto id : split)
    {
        EXPECT_EQ(Records(First).Textures.Find(id.Key)->Users, 1U);
        pixels.push_back(Backend().TextureContent(id).front());
    }
    std::ranges::sort(pixels);
    EXPECT_EQ(pixels, (std::vector<char>{'x', 'y'}));
    left.destruct();
    right.destruct();
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    EXPECT_TRUE(otherTextures().empty());
}

TEST_F(RenderUpdate, PendingSoftTargetIsRechecked)
{
    const auto material = AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(Manager());
    ASSERT_TRUE(material);
    First.World->Native().entity().set(Panel(9));
    ASSERT_FALSE(First.Bridge->Sync(*First.World, *Session));
    const AssetRef<app::TextureAsset> tile(Id(8));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!tile.IsValid(Manager()))
    {
        ASSERT_TRUE(Manager().Pump(16));
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        std::this_thread::yield();
    }
    // 旧纹理请求已完成，World 还未领取。新材质改为共享 Wall。
    ASSERT_TRUE(Refresh(Stage('a', false, false, kTexture)));
    ASSERT_NO_FATAL_FAILURE(Sync(First));
    EXPECT_EQ(detail::RecordTable::Of(Manager()).Inspect(Id(8)).External, 0U);
    EXPECT_EQ(detail::RecordTable::Of(Manager()).Inspect(Id(6)).External, 1U);
}

TEST_F(RenderUpdate, MixedBatchesReleaseOldReaders)
{
    const auto original = Both();
    const std::weak_ptr first = Files.Pack;
    auto reader = Current->View;
    Files.Pack.reset();
    auto second = Stage('b');
    const std::weak_ptr middle = second.Pack;
    Backend().Controls().FailReplacement = original.back().Texture;
    ASSERT_FALSE(Refresh(second));
    // 网格只换批次，纹理组仍从首包重开。
    first.lock()->Files.erase(kMeshPath);
    EXPECT_EQ(Backend().Observations().MemoryMeshUploads.size(), 2U);
    Backend().Controls().FailReplacement.reset();
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(second.Pack->Reads[kMeshPath], 2U);
    EXPECT_EQ(first.lock()->Reads[kWallPath], 3U);
    second.Pack.reset();
    Backend().Controls().FailReplacement = original.back().Texture;
    const auto third = Stage('c');
    ASSERT_FALSE(Refresh(third));
    EXPECT_TRUE(middle.expired());
    Backend().Controls().FailReplacement.reset();
    ASSERT_TRUE(Refresh(third));
    EXPECT_FALSE(first.expired());
    reader.reset();
    EXPECT_TRUE(first.expired());
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Backend().TextureContent(original.back().Texture).front(), 'c');
}

TEST_F(RenderUpdate, CorruptRecoveryKeepsIdsAndRetries)
{
    const auto original = Both();
    const auto next = Stage('b');
    ASSERT_TRUE(Refresh(next));
    auto& bytes = next.Pack->Files.at(kWallPath);
    bytes.back() = std::byte{1};
    EXPECT_FALSE(Session->Reopen({}));
    EXPECT_TRUE(Session->RecoveryError());
    EXPECT_EQ(Both(), original);
    bytes.back() = std::byte{};
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_FALSE(Session->RecoveryError());
    EXPECT_EQ(Both(), original);
    EXPECT_EQ(Backend().TextureContent(original.front().Texture).front(), 'b');
}

TEST_F(RenderUpdate, ReplacementWaitsForBothQueues)
{
    const auto old = Backend().Observations().MemoryTextureStorage.front();
    const auto spare = Backend().Observations().MemoryTextureStorage.back();
    ASSERT_TRUE(Session->Attach(renderer::SurfaceId{17}, renderer::NativeSurface{renderer::WaylandSurface{}},
                                {.Width = 640, .Height = 480}));
    auto& work = Backend().Work();
    const renderer::detail::QueueUse first{.DeviceGeneration = work.Generation(), .Queue = 0, .Value = 12};
    const renderer::detail::QueueUse second{.DeviceGeneration = work.Generation(), .Queue = 1, .Value = 4};
    Backend().Controls().Submissions = {first, second};
    constexpr renderer::RenderView kView{
        .WorldToClip = {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
    };
    EXPECT_EQ(Session->PresentScene(First.Scene, kView, {}), renderer::FrameResult::kPresentRequested);
    EXPECT_TRUE(Refresh(Stage('b')));
    EXPECT_TRUE(spare.expired());
    EXPECT_FALSE(old.expired());
    work.Complete(second);
    work.Complete(second);
    work.Collect();
    EXPECT_FALSE(old.expired());
    work.Complete(first);
    work.Collect();
    EXPECT_TRUE(old.expired());
}

TEST_F(RenderUpdate, RejectsDifferentStartup)
{
    const auto old = Hashes();
    auto next = Stage('b');
    auto defaults = Stage('b');
    defaults.Entry.Startup.RenderDefaults.emplace().Roles.emplace(
        "baseColor", deployment::ProductKey{.Asset = std::string(kTexture)});
    ASSERT_TRUE(defaults.Open());
    EXPECT_FALSE(Refresh(defaults));
    next.Entry.Startup.Window.Title = "Other";
    EXPECT_FALSE(Refresh(next));
    auto view = Files.Open();
    ASSERT_TRUE(view);
    view->Entry.Identity.Target = "other";
    EXPECT_FALSE(Current->Refresh(std::move(*view), UpdateReason::kRefresh));
    EXPECT_EQ(Backend().Observations().MemoryTexturePreparations.size(), 2U);
    EXPECT_EQ(Hashes(), old);
}

} // namespace
} // namespace pg::asset::test
