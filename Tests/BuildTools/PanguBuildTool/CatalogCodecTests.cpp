#include "BuiltinBuilder.h"
#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "CatalogWriter.h"
#include "CookCandidate.h"
#include "StageFixture.h"

#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <Deployment/Catalog.h>
#include <Deployment/MemberPath.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::build::test
{
namespace
{
using namespace deployment;
using CatalogCodec = StageFixture;

const Identity kIdentity{
    .ProjectId = "a7820e5409314f2b92de6f077a2e18c3",
    .Target = "windows-x64-release",
};
constexpr std::string_view kAsset = "00000000000000000000000000007000";
constexpr std::string_view kMember = "Products/00000000000000000000000000007000/0.bin";
constexpr std::string_view kSha = "0757241fa846855871c4ec6994954cbe0e0e7a8fd7bb3f7487462f6ce4215780";
constexpr std::string_view kGolden =
    R"({"version":1,"projectId":"a7820e5409314f2b92de6f077a2e18c3","owner":"Project","target":"windows-x64-release",)"
    R"("products":[{"asset":"00000000000000000000000000007000","subId":0,"kind":"example.palette/Palette",)"
    R"("encoding":"PaletteRGB8","encodingVersion":1,"member":"Products/00000000000000000000000000007000/0.bin",)"
    R"("key":"/Game/Colors/day.palette","dependencies":[]}],)"
    R"("members":[{"name":"Products/00000000000000000000000000007000/0.bin","size":6,)"
    R"("sha256":"0757241fa846855871c4ec6994954cbe0e0e7a8fd7bb3f7487462f6ce4215780","storage":"file"}]})";

[[nodiscard]] auto Decode(std::string_view text) { return DecodeCatalog(std::as_bytes(std::span{text}), kIdentity); }

[[nodiscard]] std::string Edit(std::string_view from, std::string_view to)
{
    std::string json{kGolden};
    const auto position = json.find(from);
    EXPECT_NE(position, std::string::npos) << from;
    if (position != std::string::npos)
    {
        json.replace(position, from.size(), to);
    }
    return json;
}

[[nodiscard]] std::string WithMember(std::string_view member)
{
    auto json = Edit(kMember, member);
    const auto position = json.find(kMember, json.find(R"("members":[)"));
    EXPECT_NE(position, std::string::npos);
    if (position != std::string::npos)
    {
        json.replace(position, kMember.size(), member);
    }
    return json;
}

[[nodiscard]] ddc::Result<std::map<std::string, ddc::Bytes>> CookCatalogs(const BuiltinCookRequest& request)
{
    const std::array<std::string, 3> tags{"Public.Show", "Public.Common", "Public.Show"};
    std::map<std::string, ddc::Bytes> result;
    const auto cooked = CookForStage(request,
                                     [&](const StageView& view) -> ddc::Result<void>
                                     {
                                         const auto catalogs = MakeCatalogs(view, kIdentity, tags);
                                         if (!catalogs)
                                         {
                                             return std::unexpected(catalogs.error());
                                         }
                                         for (const auto& catalog : *catalogs)
                                         {
                                             auto bytes = EncodeCatalog(catalog);
                                             if (!bytes)
                                             {
                                                 return std::unexpected(bytes.error());
                                             }
                                             result.emplace(catalog.Owner, std::move(*bytes));
                                         }
                                         return {};
                                     });
    if (!cooked)
    {
        return std::unexpected(cooked.error());
    }
    return result;
}

TEST_F(CatalogCodec, GoldenAndOrder)
{
    constexpr std::array<std::uint8_t, 6> kPalette{0xff, 0, 0, 0, 0xff, 0};
    const Catalog catalog{
        .Identity = kIdentity,
        .Owner = "Project",
        .Products =
            {
                {
                    .Id = {.Asset = std::string{kAsset}},
                    .Kind = "example.palette/Palette",
                    .Encoding = "PaletteRGB8",
                    .EncodingVersion = 1,
                    .Member = std::string{kMember},
                    .Key = "/Game/Colors/day.palette",
                },
            },
        .Members =
            {
                {
                    .Name = std::string{kMember},
                    .Size = kPalette.size(),
                    .Sha256 = ddc::HashBytes(std::as_bytes(std::span{kPalette})).ToHex(),
                    .Storage = "file",
                },
            },
    };
    const auto encoded = EncodeCatalog(catalog);
    ASSERT_TRUE(encoded) << Explain(encoded.error());
    EXPECT_EQ(*encoded, Bytes(kGolden));
    const auto decoded = Decode(kGolden);
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded->Members.size(), 1U);
    EXPECT_EQ(decoded->Members.front().Size, 6U);
    EXPECT_EQ(decoded->Members.front().Sha256, kSha);

    CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto scene = Json::parse(kEmptyScene, nullptr, false);
    scene.emplace("tags", Json::array({"Public.Show", "Private.Author", "Public.Common"}));
    workspace.Write("Scenes/origin.scene", scene.dump());
    constexpr ProductId kEngineScene{.Asset = {.Low = 0x7000}};
    scene.at("asset") = FormatAssetId(kEngineScene.Asset);
    scene.erase("tags");
    WriteAssetFixture(workspace.Work() / "Engine/Assets/Scenes/engine.scene", scene.dump());
    const std::array roots{kWorld, kEngineScene};
    auto request = StageRequest(workspace);
    request.Selection.Roots = roots;
    const auto first = CookCatalogs(request);
    ASSERT_TRUE(first) << Explain(first.error());
    workspace.ReverseMounts();
    request = StageRequest(workspace);
    request.Selection.Roots = roots;
    const auto reversed = CookCatalogs(request);
    ASSERT_TRUE(reversed) << Explain(reversed.error());
    EXPECT_EQ(*first, *reversed);
    ASSERT_EQ(first->size(), 2U);
    ASSERT_TRUE(first->contains("Engine"));
    ASSERT_TRUE(first->contains("Project"));
    const auto engine = DecodeCatalog(first->at("Engine"), kIdentity);
    ASSERT_TRUE(engine);
    ASSERT_EQ(engine->Products.size(), 1U);
    EXPECT_EQ(engine->Products.front().Id.Asset, FormatAssetId(kEngineScene.Asset));
    EXPECT_EQ(engine->Members.size(), 1U);
    const auto project = DecodeCatalog(first->at("Project"), kIdentity);
    ASSERT_TRUE(project);
    ASSERT_EQ(project->Products.size(), 2U);
    EXPECT_EQ(project->Products.front().Encoding, "scene-recipe");
    EXPECT_EQ(project->Products.front().Key, "/Game/scenes/origin.scene");
    EXPECT_EQ(project->Products.front().Tags, (std::vector<std::string>{"Public.Common", "Public.Show"}));
    EXPECT_EQ(project->Products.back().Encoding, "input-recipe");
    EXPECT_TRUE(std::ranges::contains(project->Members, "Input/index.json", &CatalogMember::Name));

    request.Selection.Roots = {};
    request.Scan.Analysis.InitialMappings = {};
    const auto empty = CookCatalogs(request);
    ASSERT_TRUE(empty) << Explain(empty.error());
    ASSERT_EQ(empty->size(), 1U);
    ASSERT_TRUE(empty->contains("Project"));
    const auto projectEmpty = DecodeCatalog(empty->at("Project"), kIdentity);
    ASSERT_TRUE(projectEmpty);
    EXPECT_TRUE(projectEmpty->Products.empty());
    EXPECT_TRUE(projectEmpty->Members.empty());
}

TEST_F(CatalogCodec, NumericSubIdOrder)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto request = StageRequest(workspace);
    const auto cooked = CookForStage(request,
                                     [&](const StageView& view) -> ddc::Result<void>
                                     {
                                         const auto scene = std::ranges::find(view.Products, kWorld, &BoundProduct::Id);
                                         const auto planned =
                                             std::ranges::find(view.Plan.Products, kWorld, &PlannedProduct::Id);
                                         if (scene == view.Products.end() || planned == view.Plan.Products.end())
                                         {
                                             ADD_FAILURE() << "缺少已验证场景夹具";
                                             return {};
                                         }
                                         const auto files = view.Plan.Snapshot->FindFile(planned->Source->Analysis.Key);
                                         if (files.size() != 1U)
                                         {
                                             ADD_FAILURE() << "场景来源文件不唯一";
                                             return {};
                                         }
                                         // 内建场景 Cook 仅生成主产品。复用本轮物理字节，构造独立的子产品目录夹具。
                                         auto plan = view.Plan;
                                         plan.Products = {*planned, *planned};
                                         plan.InitialMappings.clear();
                                         std::array products{*scene, *scene};
                                         constexpr std::array<std::uint32_t, 2> kSubIds{10, 2};
                                         for (std::size_t i = 0; i < products.size(); ++i)
                                         {
                                             auto& bound = products.at(i);
                                             bound.Id.SubId = kSubIds.at(i);
                                             bound.Member = BuildProductMember(bound.Kind, bound.Id, *files.front());
                                             plan.Products.at(i).Id = bound.Id;
                                         }
                                         auto candidate = Materialize(plan, products, {}, request.ScratchRoot);
                                         if (!candidate)
                                         {
                                             return std::unexpected(candidate.error());
                                         }
                                         auto catalogs = MakeCatalogs(
                                             StageView{
                                                 .Session = view.Session,
                                                 .Plan = plan,
                                                 .Candidate = *candidate,
                                                 .Products = products,
                                             },
                                             kIdentity, {});
                                         if (!catalogs)
                                         {
                                             return std::unexpected(catalogs.error());
                                         }
                                         if (catalogs->size() != 1U || catalogs->front().Products.size() != 2U)
                                         {
                                             ADD_FAILURE() << "子产品目录缺少预期成员";
                                             return {};
                                         }
                                         const auto& sorted = catalogs->front().Products;
                                         EXPECT_EQ(sorted.front().Id.SubId, 2U);
                                         EXPECT_EQ(sorted.back().Id.SubId, 10U);
                                         EXPECT_FALSE(sorted.front().Key);
                                         EXPECT_FALSE(sorted.back().Key);
                                         const auto first = EncodeCatalog(catalogs->front());
                                         if (!first)
                                         {
                                             return std::unexpected(first.error());
                                         }
                                         std::ranges::reverse(plan.Products);
                                         std::ranges::reverse(products);
                                         catalogs = MakeCatalogs(
                                             StageView{
                                                 .Session = view.Session,
                                                 .Plan = plan,
                                                 .Candidate = *candidate,
                                                 .Products = products,
                                             },
                                             kIdentity, {});
                                         if (!catalogs)
                                         {
                                             return std::unexpected(catalogs.error());
                                         }
                                         const auto reversed = EncodeCatalog(catalogs->front());
                                         if (!reversed)
                                         {
                                             return std::unexpected(reversed.error());
                                         }
                                         EXPECT_EQ(*first, *reversed);
                                         return {};
                                     });
    ASSERT_TRUE(cooked) << Explain(cooked.error());
}

TEST_F(CatalogCodec, RejectBeforeAllocation)
{
    EXPECT_FALSE(Decode(Edit(R"("version":1)", R"("version":1,"version":1)")));
    EXPECT_FALSE(Decode(Edit(R"("version":1)", R"("version":1,"\u0076ersion":1)")));
    EXPECT_FALSE(Decode(Edit(R"("asset":")", R"("asset":"00000000000000000000000000007000","asset":")")));
    EXPECT_FALSE(Decode(Edit(R"("subId":0)", R"("subId":4294967296)")));
    const auto largeMember = Decode(Edit(R"("size":6)", R"("size":9007199254740993)"));
    ASSERT_TRUE(largeMember);
    EXPECT_EQ(largeMember->Members.front().Size, 9007199254740993ULL);
    EXPECT_FALSE(Decode(Edit(R"("size":6)", R"("size":18446744073709551616)")));
    EXPECT_FALSE(Decode(Edit(R"("size":6)", R"("size":6.0)")));
    EXPECT_FALSE(Decode(Edit(R"("size":6)", R"("size":-1)")));
    EXPECT_FALSE(Decode(Edit(R"("version":1)", R"("version":2)")));
    EXPECT_FALSE(Decode(Edit(kIdentity.ProjectId, "11111111111111111111111111111111")));
    EXPECT_FALSE(Decode(Edit(kIdentity.Target, "linux-x64-release")));
    EXPECT_FALSE(Decode(Edit(kAsset, "00000000000000000000000000000000")));
    EXPECT_FALSE(Decode(Edit("PaletteRGB8", R"(\ud800)")));
    EXPECT_FALSE(Decode(Edit("PaletteRGB8", "\xc0\x80")));
    EXPECT_FALSE(Decode(Edit(R"("subId":0)", R"("subId":0,"source":"/machine/file")")));
    std::string nulTerminated{kGolden};
    nulTerminated.push_back('\0');
    nulTerminated += "extra";
    EXPECT_FALSE(Decode(nulTerminated));
}

TEST_F(CatalogCodec, Limits)
{
    const std::array bounds{
        std::pair{DeploymentBound::kBytes, 64U * 1024U * 1024U},
        std::pair{DeploymentBound::kRecords, 262144U},
        std::pair{DeploymentBound::kDependencies, 1048576U},
        std::pair{DeploymentBound::kStringBytes, 4096U},
        std::pair{DeploymentBound::kDepth, 16U},
    };
    for (const auto [kind, limit] : bounds)
    {
        EXPECT_TRUE(CheckDeploymentBound(kind, limit, "limit"));
        const auto outside = CheckDeploymentBound(kind, limit + 1U, "limit");
        ASSERT_FALSE(outside);
        EXPECT_EQ(outside.error().Code, DeploymentErrorCode::kLimit);
    }

    std::string oversized{kGolden};
    oversized.resize(kMaxDeploymentBytes, ' ');
    EXPECT_TRUE(Decode(oversized));
    oversized.push_back(' ');
    const auto decodedOversize = Decode(oversized);
    ASSERT_FALSE(decodedOversize);
    EXPECT_EQ(decodedOversize.error().Code, DeploymentErrorCode::kLimit);
    EXPECT_TRUE(Decode(Edit("PaletteRGB8", std::string(kMaxDeploymentStringBytes, 'a'))));
    const auto oversizedString = Decode(Edit("PaletteRGB8", std::string(kMaxDeploymentStringBytes + 1U, 'a')));
    ASSERT_FALSE(oversizedString);
    EXPECT_EQ(oversizedString.error().Code, DeploymentErrorCode::kLimit);
    std::string tags = R"("dependencies":[],"tags":[)";
    for (std::size_t i = 0; i < kMaxDeploymentRecords; ++i)
    {
        tags += R"("a",)";
    }
    tags += R"("a"])";
    const auto oversizedTable = Decode(Edit(R"("dependencies":[])", tags));
    ASSERT_FALSE(oversizedTable);
    EXPECT_EQ(oversizedTable.error().Code, DeploymentErrorCode::kLimit);
    EXPECT_EQ(oversizedTable.error().Field, "tags");
}

TEST_F(CatalogCodec, DependenciesAndTags)
{
    constexpr std::string_view kDependencies =
        R"("dependencies":[{"asset":"00000000000000000000000000008000","subId":2,"kind":"Texture",)"
        R"("load":"Hard","location":"Local","scope":"Runtime"},)"
        R"({"asset":"00000000000000000000000000008000","subId":2,"kind":"Texture",)"
        R"("load":"Soft","location":"External","scope":"Runtime","provider":"weather"}],"tags":["Public.Common"])";
    const auto golden = Edit(R"("dependencies":[])", kDependencies);
    const auto catalog = Decode(golden);
    ASSERT_TRUE(catalog);
    const auto& dependencies = catalog->Products.front().Dependencies;
    ASSERT_EQ(dependencies.size(), 2U);
    EXPECT_EQ(dependencies.front().Id, dependencies.back().Id);
    EXPECT_EQ(dependencies.front().Load, "Hard");
    EXPECT_EQ(dependencies.back().Load, "Soft");
    EXPECT_EQ(dependencies.back().Provider, "weather");
    const auto encoded = EncodeCatalog(*catalog);
    ASSERT_TRUE(encoded);
    EXPECT_EQ(*encoded, Bytes(golden));
}

TEST_F(CatalogCodec, ReservedInputIndex)
{
    const auto original = Decode(kGolden);
    ASSERT_TRUE(original);
    constexpr std::array<std::string_view, 7> kReserved{
        "Input/index.json",
        "input/INDEX.json",
        "Input/index.j\xc5\xbfon",
        "Input/index.json/child.bin",
        "input/INDEX.json/child.bin",
        "Input",
        "input",
    };
    for (const auto name : kReserved)
    {
        auto catalog = *original;
        catalog.Products.front().Member = name;
        catalog.Members.front().Name = name;
        EXPECT_FALSE(EncodeCatalog(catalog)) << name;
        EXPECT_FALSE(Decode(WithMember(name))) << name;
    }

    auto package = *original;
    package.Products.clear();
    package.Members.front().Name = kInputIndexName;
    const auto encodedPackage = EncodeCatalog(package);
    ASSERT_TRUE(encodedPackage);
    const auto decodedPackage = DecodeCatalog(*encodedPackage, kIdentity);
    ASSERT_TRUE(decodedPackage);
    EXPECT_EQ(decodedPackage->Members.front().Name, kInputIndexName);

    auto engine = Json::parse(WithMember(kInputIndexName), nullptr, false);
    ASSERT_TRUE(engine.is_object());
    engine.at("products").clear();
    engine.at("owner") = "Engine";
    package.Owner = "Engine";
    EXPECT_FALSE(EncodeCatalog(package));
    EXPECT_FALSE(Decode(engine.dump()));

    auto plugin = *original;
    plugin.Owner = "ProjectPlugin/input";
    EXPECT_TRUE(EncodeCatalog(plugin));
    EXPECT_TRUE(Decode(Edit(R"("owner":"Project")", R"("owner":"ProjectPlugin/input")")));

    constexpr std::string_view kRecipe = "Input/00000000000000000000000000003000.input.recipe";
    const auto recipeJson = WithMember(kRecipe);
    const auto recipe = Decode(recipeJson);
    ASSERT_TRUE(recipe);
    const auto encodedRecipe = EncodeCatalog(*recipe);
    ASSERT_TRUE(encodedRecipe);
    EXPECT_EQ(*encodedRecipe, Bytes(recipeJson));
}

TEST_F(CatalogCodec, PortableNames)
{
    const auto composedKey = MemberKey("Colors/\xc3\xa9.bin");
    const auto decomposedKey = MemberKey("colors/e\xcc\x81.BIN");
    ASSERT_TRUE(composedKey);
    ASSERT_TRUE(decomposedKey);
    EXPECT_EQ(*composedKey, *decomposedKey);
    EXPECT_FALSE(MemberKey("CaTaLoG.JsOn"));
    for (const auto* bad : {"/foo", "foo\\bar", "foo//bar", "foo/./bar", "foo/../bar", "foo/COM1.txt", "foo."})
    {
        EXPECT_FALSE(MemberKey(bad)) << bad;
    }
    const auto name = WithMember("调色板.bin");
    const auto catalog = Decode(name);
    ASSERT_TRUE(catalog);
    EXPECT_EQ(catalog->Members.front().Name, "调色板.bin");
    const auto encoded = EncodeCatalog(*catalog);
    ASSERT_TRUE(encoded);
    EXPECT_EQ(*encoded, Bytes(name));

    constexpr std::array<std::string_view, 3> kFilePrefix{"foo", "foo-other", "Foo/bar"};
    constexpr std::array<std::string_view, 2> kDirectoryAlias{"Colors/one.bin", "colors/two.bin"};
    constexpr std::array<std::string_view, 2> kUnicodeAlias{"Caf\xc3\xa9/one.bin", "Cafe\xcc\x81/two.bin"};
    constexpr std::array<std::string_view, 3> kValid{"调色板.bin", "Colors/one.bin", "Colors/two.bin"};
    EXPECT_FALSE(ValidateMemberPaths(kFilePrefix));
    EXPECT_FALSE(ValidateMemberPaths(kDirectoryAlias));
    EXPECT_FALSE(ValidateMemberPaths(kUnicodeAlias));
    EXPECT_TRUE(ValidateMemberPaths(kValid));
}
} // namespace
} // namespace pg::build::test
