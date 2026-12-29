#include "AssetFixture.h"
#include <ApplicationModule.h>
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetLoaderBridge.h>
#include <AssetManager.h>
#include <AssetRecipeEnvelope.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <Deployment/AssetSourceAdapter.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputMapping.h>
#include <InputModule.h>
#include <IoDispatcher.h>
#include <LoaderRegistry.h>
#include <LogTypes.h>
#include <MappingAsset.h>
#include <ModuleDescriptor.h>
#include <RenderAssets.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <Result.h>
#include <SceneAsset.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <ScopeAccess.h>
#include <TaskScheduler.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
class RendererSessionTestAccess final
{
public:
    // Open 在首次创建设备前写入 LastOwner，Close 后仍保留，可检出瞬时打开再关闭。
    [[nodiscard]] static bool EverOpened(const RendererSession& session)
    {
        const std::scoped_lock lock(session.PublicationMutex);
        return session.LastOwner != std::thread::id{};
    }
};
} // namespace pg::renderer::detail

namespace pg::asset::test
{
namespace
{
constexpr std::string_view kScene = "03000000000000000000000000000000";
constexpr std::string_view kMesh = "04000000000000000000000000000000";
constexpr std::string_view kMaterial = "05000000000000000000000000000000";
constexpr std::string_view kTexture = "06000000000000000000000000000000";

ProductId Id(unsigned byte) { return {.Asset = {.Bytes = {static_cast<std::byte>(byte)}}}; }

std::string Cbor(const Json& value)
{
    const auto bytes = Json::to_cbor(value);
    return {bytes.begin(), bytes.end()};
}

Json Edge(std::string_view id, std::string_view kind, bool hard)
{
    return {
        {"asset", id},         {"subId", 0},         {"kind", kind}, {"load", hard ? "Hard" : "Soft"},
        {"location", "Local"}, {"scope", "Runtime"},
    };
}

void Word(std::string& bytes, std::size_t offset, std::uint32_t value)
{
    std::memcpy(&bytes.at(offset), &value, sizeof(value));
}

// v1.63 的静态三角形，Geometry、GeometryData、Shadow 三段，位置和 UV 紧跟三个 16 位索引。
std::string Triangle()
{
    std::string bytes("GeometryTF");
    bytes.resize(852);
    Word(bytes, 10, 384);
    Word(bytes, 210, 0x500);
    Word(bytes, 214, 3);
    Word(bytes, 218, 3);
    Word(bytes, 366, 3);
    Word(bytes, 370, 1);
    Word(bytes, 398, 80);
    Word(bytes, 482, 366);
    Word(bytes, 650, 12);
    Word(bytes, 682, 4);
    Word(bytes, 726, 3);
    Word(bytes, 758, 3);
    bytes.at(800) = 1;
    bytes.at(802) = 2;
    Word(bytes, 816, 0x3f800000);
    Word(bytes, 832, 0x3f800000);
    return bytes;
}

std::string Dds()
{
    std::string bytes{"DDS "};
    bytes.resize(152);
    Word(bytes, 4, 124);
    Word(bytes, 8, 0x21001);
    Word(bytes, 12, 1);
    Word(bytes, 16, 1);
    Word(bytes, 28, 1);
    Word(bytes, 76, 32);
    Word(bytes, 80, 4);
    bytes.replace(84, 4, "DX10");
    Word(bytes, 108, 0x401008);
    Word(bytes, 128, 29);
    return bytes;
}

std::string Ktx()
{
    std::string bytes{"\xabKTX 11\xbb\r\n\x1a\n"};
    bytes.resize(72);
    Word(bytes, 12, 0x04030201);
    Word(bytes, 16, 0x1401);
    Word(bytes, 20, 1);
    Word(bytes, 24, 0x8c42);
    Word(bytes, 28, 0x8c43);
    Word(bytes, 32, 0x8c42);
    Word(bytes, 36, 1);
    Word(bytes, 52, 1);
    Word(bytes, 56, 1);
    Word(bytes, 64, 4);
    return bytes;
}

struct AssetDomain : testing::Test
{
    engine::EngineHost Host;
    Bundle Files;
    std::unique_ptr<task::TaskScheduler> Tasks;
    std::unique_ptr<AssetManager> Manager;
    Json Products = Json::array();
    std::map<std::string, std::string> Members;

protected:
    void SetUp() override
    {
        Files.Entry.Catalogs.clear();
        Files.Entry.Install = {};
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
    }

    void TearDown() override
    {
        Manager.reset();
        Tasks.reset();
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.BeginShutdown(report));
        EXPECT_TRUE(Host.TryFinishShutdown(report));
    }

    void Add(std::string_view id, std::string_view kind, std::string_view encoding, const std::string& member,
             std::string bytes, Json dependencies = Json::array())
    {
        Products.push_back({
            {"asset", id},
            {"subId", 0},
            {"kind", kind},
            {"encoding", encoding},
            {"encodingVersion", 1},
            {"member", member},
            {"dependencies", std::move(dependencies)},
        });
        Members.emplace(member, std::move(bytes));
    }

    void Scene(bool twoFields = false, bool hardMaterial = false)
    {
        scene::SceneRecipe recipe;
        const scene::AssetId root{.High = 0x0300000000000000};
        auto& instance = recipe.Instances.emplace_back();
        instance.Asset = root;
        Json rows = Json::array();
        Json edges = Json::array();
        for (unsigned i = 0; i < (twoFields ? 2U : 1U); ++i)
        {
            auto& node = instance.Nodes.emplace_back();
            node.Key.Node.Low = i + 1U;
            node.SourceAsset = root;
            node.Name = "Triangle";
            auto& component = node.Components.emplace_back();
            component.Id = scene::kSceneRenderableComponent;
            component.Fields.push_back({
                .Id = scene::kSceneMeshField,
                .Type = scene::kSceneResourceKeyType,
                .Data = scene::ResourceKey{std::to_string(rows.size())},
            });
            rows.push_back({kMesh, 0U, 6U, i == 1U ? 0U : 1U, 0U, 0U});
            edges.push_back(Edge(kMesh, "Mesh", i == 1U));
            component.Fields.push_back({
                .Id = scene::kSceneMaterialField,
                .Type = scene::kSceneResourceKeyType,
                .Data = scene::ResourceKey{std::to_string(rows.size())},
            });
            rows.push_back({kMaterial, 0U, 4U, hardMaterial ? 0U : 1U, 0U, 0U});
            edges.push_back(Edge(kMaterial, "Material", hardMaterial));
        }
        auto encoded = scene::EncodeRecipe(recipe);
        ASSERT_TRUE(encoded);
        Add(kScene, "Scene", "scene-recipe", "Scene.recipe", Cbor({"PGSCENE", 1U, *encoded, rows}), edges);
        Add(kMesh, "Mesh", "geometry-tf", "Triangle.bin", Triangle());
        Add(kMaterial, "Material", "material-recipe", "Material.recipe",
            Cbor({"PGMATERIAL", 1U, kMaterial, {kTexture, 0U, 7U, 0U, 0U, 0U}}),
            Json::array({Edge(kTexture, "Texture", true)}));
        Add(kTexture, "Texture", "dds", "Color.tex", Dds());
    }

    void Mappings()
    {
        const auto read = [](std::string_view name)
        {
            std::ifstream stream{std::filesystem::path{PG_INPUT_PARITY_ROOT} / name, std::ios::binary};
            return std::string{std::istreambuf_iterator<char>{stream}, {}};
        };
        Members.emplace("Input/index.json", read("Input/index.json"));
        for (const auto* id : {"01000000000000000000000000000000", "02000000000000000000000000000000"})
        {
            const auto member = std::string{"Input/"} + id + ".input.recipe";
            Add(id, "InputMapping", "input-recipe", member, read(member));
        }
    }

    void Bind(AssetSource& source) const
    {
        const std::array selected{input::MappingId{{2}}, input::MappingId{{1}}};
        const std::array initial{input::MappingActivation{.Id = selected.back()}};
        auto io = IoDispatcher::Create(*Tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 1024ULL * 1024U});
        ASSERT_TRUE(io);
        auto ticket = (*io)->Request(source, {.Owner = Package{}, .Kind = ChunkKind::kInputIndex},
                                     task::Priority::kHigh, [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
        ASSERT_TRUE(ticket);
        auto block = (*io)->Wait(*ticket, std::chrono::steady_clock::now() + std::chrono::seconds{5});
        ASSERT_TRUE(block);
        std::string diagnostic;
        auto members = input::ValidateCookedIndex(block->View(), selected, initial, diagnostic);
        ASSERT_TRUE(members) << diagnostic;
        ASSERT_EQ(members->size(), 2U);
        EXPECT_EQ(members->front().Id, selected.front());
        auto bound = input::BindMappingIndex(source, *members);
        ASSERT_TRUE(bound);
        EXPECT_FALSE(source.FindProduct(Id(1))->RecipeDigest);
        EXPECT_TRUE(bound->FindProduct(Id(1))->RecipeDigest);
        source = std::move(*bound);
        EXPECT_EQ((*io)->LogicalChecks(), 1U);
    }

    void Start(std::uint64_t limit = 1024ULL * 1024U)
    {
        Json members = Json::array();
        for (const auto& [name, bytes] : Members)
        {
            members.push_back(Member(name, bytes));
            Files.Pack->Files["CompiledAssets/" + name] = AsBytes(bytes);
        }
        Files.AddCatalog("Project", "catalog.json", Products, members);
        auto view = Files.Open();
        ASSERT_TRUE(view) << view.error().Field;
        auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
        ASSERT_TRUE(source);
        if (Members.contains("Input/index.json"))
        {
            ASSERT_NO_FATAL_FAILURE(Bind(*source));
        }
        auto registry = app::BuildLoaderRegistry(Host);
        ASSERT_TRUE(registry);
        auto manager = AssetManager::Create({
            .Source = *source,
            .Domain = 1,
            .Limits = {.Resident = limit, .Soft = {}},
            .Loaders = std::make_shared<LoaderRegistry>(std::move(*registry)),
            .Scheduler = *Tasks,
            .Types =
                {
                    AssetTypeRegistration::For<ecs::SceneAsset>(),
                    AssetTypeRegistration::For<app::MeshAsset>(),
                    AssetTypeRegistration::For<app::MaterialAsset>(),
                    AssetTypeRegistration::For<app::TextureAsset>(),
                    AssetTypeRegistration::For<input::MappingProduct>(),
                },
        });
        ASSERT_TRUE(manager);
        Manager = std::move(*manager);
    }

    [[nodiscard]] unsigned Reads(const std::string& member) const
    {
        return Files.Pack->Reads["CompiledAssets/" + member];
    }
};

TEST_F(AssetDomain, HeadlessScene)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    ASSERT_NO_FATAL_FAILURE(Start());
    auto handle = AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager);
    ASSERT_TRUE(handle);
    auto scene = handle->Borrow();
    ASSERT_TRUE(scene);
    ASSERT_EQ((*scene)->Resources.size(), 2U);
    EXPECT_EQ((*scene)->Resources.front().Id, Id(4));
    EXPECT_EQ((*scene)->Resources.front().Load, LoadPolicy::kSoft);
    EXPECT_EQ(Reads("Triangle.bin"), 0U);
    EXPECT_EQ(Reads("Color.tex"), 0U);
    EXPECT_EQ(Reads("Material.recipe"), 0U);
    const auto material = AssetRef<app::MaterialAsset>(Id(5)).LoadSynchronous(*Manager);
    ASSERT_TRUE(material);
    EXPECT_EQ(Reads("Color.tex"), 1U);
    EXPECT_FALSE(Manager->TryUnload(Id(6)));
    auto access = renderer::AcquireRenderer(Host);
    ASSERT_TRUE(access);
    auto session = access->TryBorrow();
    ASSERT_TRUE(session);
    EXPECT_FALSE(renderer::detail::RendererSessionTestAccess::EverOpened(*session->Get()));
    EXPECT_EQ(session->Get()->OverlayDeviceGeneration(), 0U);
    auto description = material->Borrow();
    ASSERT_TRUE(description);
    ASSERT_NE((*description)->BoundTexture, nullptr);
    EXPECT_EQ((*description)->BoundTexture->Pixels().size(), 4U);
}

TEST_F(AssetDomain, SceneKeepsOnlyStableMaterialIdentity)
{
    ASSERT_NO_FATAL_FAILURE(Scene(false, true));
    ASSERT_NO_FATAL_FAILURE(Start());
    auto scene = AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager);
    ASSERT_TRUE(scene);
    auto borrowed = scene->Borrow();
    ASSERT_TRUE(borrowed);
    Bundle updated;
    updated.Entry.Catalogs.clear();
    updated.Entry.Install = {};
    Members.at("Color.tex").at(148) = 'B';
    Json members = Json::array();
    for (const auto& [name, bytes] : Members)
    {
        members.push_back(Member(name, bytes));
        updated.Pack->Files["CompiledAssets/" + name] = AsBytes(bytes);
    }
    updated.AddCatalog("Project", "catalog.json", Products, members);
    auto view = updated.Open();
    ASSERT_TRUE(view);
    auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    auto update = Manager->PrepareUpdate(*source, UpdateReason::kRefresh);
    ASSERT_TRUE(update);
    ASSERT_TRUE(Manager->CommitUpdate(*update));
    EXPECT_EQ(scene->Revision(), 1U);
    EXPECT_EQ((*borrowed)->Resources.back().Id, Id(5));
    const auto material = AssetRef<app::MaterialAsset>(Id(5)).Get(*Manager);
    ASSERT_TRUE(material && *material);
    EXPECT_EQ(material->Revision(), 2U);
    EXPECT_EQ((*material->Borrow())->BoundTexture->Pixels().front(), std::byte{'B'});
    EXPECT_EQ(Manager->Inspect().Retiring, 0U);
    EXPECT_EQ(updated.Pack->Reads["CompiledAssets/Scene.recipe"], 0U);
}

TEST_F(AssetDomain, SoftMaterialTexture)
{
    ASSERT_NO_FATAL_FAILURE(Scene(false, true));
    Products.at(2).at("dependencies").at(0).at("load") = "Soft";
    Members.at("Material.recipe") = Cbor({"PGMATERIAL", 1U, kMaterial, {kTexture, 0U, 7U, 1U, 0U, 0U}});
    ASSERT_NO_FATAL_FAILURE(Start());
    const auto handle = AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager);
    ASSERT_TRUE(handle);
    const auto material = AssetRef<app::MaterialAsset>(Id(5)).Get(*Manager);
    ASSERT_TRUE(material && *material);
    auto description = material->Borrow();
    ASSERT_TRUE(description);
    EXPECT_EQ((*description)->BaseColor.GetProductId(), Id(6));
    EXPECT_EQ((*description)->BoundTexture, nullptr);
    EXPECT_EQ(Reads("Material.recipe"), 1U);
    EXPECT_EQ(Reads("Color.tex"), 0U);
}

TEST_F(AssetDomain, MaterialFailureRollback)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    Members.at("Material.recipe") = Cbor({"PGMATERIAL", 1U, kMaterial, {kMesh, 0U, 7U, 0U, 0U, 0U}});
    ASSERT_NO_FATAL_FAILURE(Start());
    const auto texture = AssetRef<app::TextureAsset>(Id(6)).LoadSynchronous(*Manager);
    ASSERT_TRUE(texture);
    const auto original = Manager->Inspect();
    EXPECT_FALSE(AssetRef<app::MaterialAsset>(Id(5)).LoadSynchronous(*Manager));
    const auto after = Manager->Inspect();
    EXPECT_EQ(after.Dependencies, original.Dependencies);
    EXPECT_EQ(after.External, original.External);
    EXPECT_EQ(after.ReservedBytes, 0U);
}

TEST_F(AssetDomain, TwoReferencePolicies)
{
    ASSERT_NO_FATAL_FAILURE(Scene(true));
    ASSERT_NO_FATAL_FAILURE(Start());
    auto handle = AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager);
    ASSERT_TRUE(handle);
    auto scene = handle->Borrow();
    ASSERT_TRUE(scene);
    const auto& rows = (*scene)->Resources;
    ASSERT_EQ(rows.size(), 4U);
    EXPECT_EQ(rows.at(0).Id, rows.at(2).Id);
    EXPECT_EQ(rows.at(0).Load, LoadPolicy::kSoft);
    EXPECT_EQ(rows.at(2).Load, LoadPolicy::kHard);
    EXPECT_EQ(Reads("Triangle.bin"), 1U);
    EXPECT_EQ(Manager->Inspect().Dependencies, 1U);
    EXPECT_FALSE(Manager->TryUnload(Id(4)));
}

TEST_F(AssetDomain, SoftReferenceSurvivesRemovalOfHardField)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    ASSERT_NO_FATAL_FAILURE(Start());
    auto handle = AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager);
    ASSERT_TRUE(handle);
    auto scene = handle->Borrow();
    ASSERT_TRUE(scene);
    ASSERT_EQ((*scene)->Resources.size(), 2U);
    ASSERT_TRUE(AssetRef<app::MeshAsset>(Id(4)).LoadSynchronous(*Manager));
    EXPECT_TRUE(Manager->TryUnload(Id(4)));
    EXPECT_EQ((*scene)->Resources.front().Id, Id(4));
    EXPECT_EQ((*scene)->Resources.front().Load, LoadPolicy::kSoft);
}

TEST_F(AssetDomain, RejectWrongTypeAndUnsupportedVersionBeforeRead)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    Products.at(0).at("encodingVersion") = 2;
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<app::MeshAsset>(Id(5)).LoadSynchronous(*Manager));
    EXPECT_FALSE(AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager));
    EXPECT_EQ(Reads("Material.recipe"), 0U);
    EXPECT_EQ(Reads("Scene.recipe"), 0U);
}

TEST_F(AssetDomain, SceneIdentity)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    auto& body = Members.at("Scene.recipe");
    const auto root = body.find(kScene);
    ASSERT_NE(root, std::string::npos);
    body.replace(root, kScene.size(), kMesh);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager));
}

TEST_F(AssetDomain, RootIdentityUsesEmptyPlacement)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    auto envelope = Json::from_cbor(Members.at("Scene.recipe"));
    auto body = Json::parse(envelope.at(2).get_ref<const std::string&>());
    auto& instances = body.at("instances");
    auto root = instances.front();
    root.at("asset") = kMesh;
    root.at("nodes") = Json::array();
    instances.front().at("placement") = Json::array({kMesh});
    instances.push_back(root);
    envelope.at(2) = body.dump();
    Members.at("Scene.recipe") = Cbor(envelope);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager));
}

TEST_F(AssetDomain, WrongMeshFieldType)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    auto envelope = Json::from_cbor(Members.at("Scene.recipe"));
    auto body = Json::parse(envelope.at(2).get_ref<const std::string&>());
    auto& fields = body.at("instances").front().at("nodes").front().at("components").front().at("fields");
    fields.front().at("type") = "70672e7363656e650000000000000001";
    envelope.at(2) = body.dump();
    Members.at("Scene.recipe") = Cbor(envelope);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager));
}

TEST_F(AssetDomain, MaterialValueCannotBypassResourceValidation)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    auto envelope = Json::from_cbor(Members.at("Scene.recipe"));
    auto body = Json::parse(envelope.at(2).get_ref<const std::string&>());
    auto& fields = body.at("instances").front().at("nodes").front().at("components").front().at("fields");
    fields.back().at("kind") = "value";
    envelope.at(2) = body.dump();
    envelope.at(3).erase(1);
    Products.front().at("dependencies").erase(1);
    Members.at("Scene.recipe") = Cbor(envelope);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager));
}

TEST_F(AssetDomain, MappingRejectsInsufficientDomBudget)
{
    constexpr std::uint64_t kLimit = 4096;
    Mappings();
    ASSERT_NO_FATAL_FAILURE(Start(kLimit));
    auto mapping = AssetRef<input::MappingProduct>(Id(2)).LoadSynchronous(*Manager);
    ASSERT_FALSE(mapping);
    EXPECT_EQ(mapping.error(), MakeAssetError(AssetError::kLimitExceeded));
    EXPECT_EQ(Reads("Input/02000000000000000000000000000000.input.recipe"), 1U);
    const auto stats = Manager->Inspect();
    EXPECT_GT(stats.LastRequired, stats.LastAvailable);
    EXPECT_LE(stats.PeakBytes, kLimit);
    EXPECT_EQ(stats.ReservedBytes, 0U);
    EXPECT_EQ(stats.ResidentBytes, 0U);
}

TEST_F(AssetDomain, UndeclaredPolicy)
{
    ASSERT_NO_FATAL_FAILURE(Scene(true));
    Products.at(0).at("dependencies").at(2).at("load") = "Soft";
    ASSERT_NO_FATAL_FAILURE(Start());
    auto handle = AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager);
    ASSERT_FALSE(handle);
    EXPECT_EQ(handle.error(), MakeAssetError(AssetError::kUndeclaredDependency));
    EXPECT_EQ(Reads("Triangle.bin"), 0U);
}

TEST_F(AssetDomain, SceneTokenAndEnvelopeLimit)
{
    ASSERT_NO_FATAL_FAILURE(Scene());
    auto& body = Members.at("Scene.recipe");
    const auto token = body.find(R"("data":"0")");
    ASSERT_NE(token, std::string::npos);
    body.at(token + 8) = '1';
    Members.at("Material.recipe").resize(257);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<ecs::SceneAsset>(Id(3)).LoadSynchronous(*Manager));
    EXPECT_FALSE(AssetRef<app::MaterialAsset>(Id(5)).LoadSynchronous(*Manager));
    EXPECT_EQ(Reads("Material.recipe"), 0U);
    EXPECT_FALSE(
        deployment::recipe::SceneLimit(scene::kMaxSceneRecipeBytes, std::numeric_limits<std::uint64_t>::max()));
}

TEST_F(AssetDomain, UnactivatedMappingDigest)
{
    Mappings();
    auto& overlay = Members.at("Input/02000000000000000000000000000000.input.recipe");
    ASSERT_FALSE(overlay.empty());
    // 仍可解码但与索引摘要不同，Catalog 已按修改后的内容重建。
    auto recipe = Json::from_cbor(overlay, true, false);
    ASSERT_TRUE(recipe.is_object());
    recipe.at("block") = !recipe.at("block").get<bool>();
    overlay = Cbor(recipe);
    ASSERT_NO_FATAL_FAILURE(Start());
    auto game = AssetRef<input::MappingProduct>(Id(1)).LoadSynchronous(*Manager);
    ASSERT_TRUE(game);
    auto mapping = game->Borrow();
    ASSERT_TRUE(mapping);
    EXPECT_EQ((*mapping)->Mapping.Id, input::MappingId{{1}});
    EXPECT_FALSE(AssetRef<input::MappingProduct>(Id(2)).LoadSynchronous(*Manager));
    EXPECT_EQ(Reads("Input/index.json"), 1U);
    EXPECT_EQ(Reads("Input/02000000000000000000000000000000.input.recipe"), 1U);
}

TEST_F(AssetDomain, MappingCatalogDigest)
{
    Mappings();
    ASSERT_NO_FATAL_FAILURE(Start());
    auto& member = Files.Pack->Files.at("CompiledAssets/Input/02000000000000000000000000000000.input.recipe");
    ASSERT_FALSE(member.empty());
    member.back() ^= std::byte{1};
    auto mapping = AssetRef<input::MappingProduct>(Id(2)).LoadSynchronous(*Manager);
    ASSERT_FALSE(mapping);
    EXPECT_EQ(mapping.error(), MakeAssetError(AssetError::kReadFailed));
}

TEST_F(AssetDomain, FormatAndLifetime)
{
    Add(kMesh, "Mesh", "geometry-tf", "Triangle.bin", Triangle());
    Add(kTexture, "Texture", "ktx", "Color.tex", Ktx());
    ASSERT_NO_FATAL_FAILURE(Start());
    auto mesh = AssetRef<app::MeshAsset>(Id(4)).LoadSynchronous(*Manager);
    ASSERT_TRUE(mesh);
    auto triangle = mesh->Borrow();
    ASSERT_TRUE(triangle);
    EXPECT_EQ((*triangle)->Indices().size(), 6U);
    EXPECT_EQ((*triangle)->Positions().size(), 36U);
    EXPECT_EQ((*triangle)->Texcoords().size(), 12U);
    auto texture = AssetRef<app::TextureAsset>(Id(6)).LoadSynchronous(*Manager);
    ASSERT_TRUE(texture);
    auto pixels = texture->Borrow();
    ASSERT_TRUE(pixels);
    *texture = {};
    EXPECT_EQ((*pixels)->Pixels().size(), 4U);
    EXPECT_EQ((*pixels)->Height, 1U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetDomain, TruncatedAndMislabeled)
{
    auto mesh = Triangle();
    mesh.pop_back();
    Add(kMesh, "Mesh", "geometry-tf", "Triangle.bin", mesh);
    Add(kTexture, "Texture", "dds", "Color.tex", Ktx());
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<app::MeshAsset>(Id(4)).LoadSynchronous(*Manager));
    EXPECT_FALSE(AssetRef<app::TextureAsset>(Id(6)).LoadSynchronous(*Manager));
}

TEST_F(AssetDomain, InvalidIndexAndTextureExtent)
{
    auto mesh = Triangle();
    mesh.at(802) = 3;
    auto dds = Dds();
    Word(dds, 16, 0xffffffff);
    Add(kMesh, "Mesh", "geometry-tf", "Triangle.bin", mesh);
    Add(kTexture, "Texture", "dds", "Color.tex", dds);
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_FALSE(AssetRef<app::MeshAsset>(Id(4)).LoadSynchronous(*Manager));
    EXPECT_FALSE(AssetRef<app::TextureAsset>(Id(6)).LoadSynchronous(*Manager));
}
} // namespace
} // namespace pg::asset::test
