#include "BuiltinCook.h"
#include "BuiltinCookCommand.h"
#include "BuiltinCookFixture.h"
#include "RenderDefaults.h"
#include "StageFixture.h"
#include <AssetIdentity.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <array>
#include <gtest/gtest.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build::test
{
namespace
{
using namespace deployment;
constexpr std::string_view kProjectTexture = "00000000000000000000000000005000";
constexpr std::string_view kOther = "00000000000000000000000000005001";

constexpr std::array<std::string_view, 2> kNonTextures{
    "9afee9856c9c45409061417447c418b2",
    "9afee9856c9c45409061417447c418b3",
};

[[nodiscard]] Json Key(std::string_view id) { return {{"asset", id}, {"subId", 0U}}; }

using RenderDefaults = StageFixture;

TEST_F(RenderDefaults, ConsumerRoots)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    Json request = {
        {"version", 1U},
        {"target", "Windows"},
        {"engineRoot", "Engine"},
        {"projectRoot", "Game"},
        {"buildRoot", "Build"},
        {"destination", "Install"},
        {"cache", {{"mode", "disabled"}}},
        {"tools", Json::object()},
        {"owners", Json::array({{{"domain", "Project"}, {"id", "game"}}, {{"domain", "Engine"}, {"id", "engine"}}})},
        {"mounts", Json::array({{{"virtualPrefix", "/Game"}, {"physicalRoot", "Game/Assets"}, {"owner", "game"}}})},
        {"initialMappings", Json::array()},
        {"cook", {{"roots", Json::array()}}},
    };
    std::vector<ProductId> roots;
    const auto read = [&]
    {
        return cook_request::WithCookRequest(
            request, TestRoot() / "policy.json",
            [&](const BuiltinCookRequest& cook,
                const std::optional<deployment::RenderDefaults>& defaults) -> ddc::Result<void>
            {
                roots.assign(cook.Selection.DefaultResources.begin(), cook.Selection.DefaultResources.end());
                for (const auto& root : roots)
                {
                    std::cout << "root " << FormatAssetId(root.Asset) << ":" << root.SubId << '\n';
                }
                EXPECT_EQ(defaults.has_value(), !roots.empty());
                return {};
            });
    };
    ASSERT_TRUE(read());
    EXPECT_TRUE(roots.empty());
    request.emplace("renderDefaults", Json{{"consumers", Json::array()}});
    ASSERT_TRUE(read());
    EXPECT_TRUE(roots.empty());
    request.at("renderDefaults") = {{"consumers", {"geometry"}}};
    EXPECT_FALSE(read());
    request.at("mounts").push_back(
        {{"virtualPrefix", "/Engine"}, {"physicalRoot", "Engine/Assets"}, {"owner", "game"}});
    EXPECT_FALSE(read());
    request.at("mounts").back().at("owner") = "engine";
    request.at("cook").emplace("defaults", Json::array({Key(kProjectTexture)}));
    const auto parsed = read();
    ASSERT_TRUE(parsed) << Explain(parsed.error());
    ASSERT_EQ(roots.size(), 2U);
    EXPECT_EQ(roots.front(), kBrick);
    EXPECT_EQ(FormatAssetId(roots.back().Asset), "9afee9856c9c45409061417447c418b2");
    EXPECT_TRUE(cook_request::ParseRequest(R"({"renderDefaults":{"consumers":[],"consumers":[]}})").is_null());

    pg::build::RenderDefaults selected;
    ASSERT_TRUE(ResolveRenderDefaults(Json::object(), selected));
    EXPECT_TRUE(selected.Roles.empty());
    ASSERT_TRUE(ResolveRenderDefaults({{"consumers", Json::array()}}, selected));
    EXPECT_TRUE(selected.Roles.empty());
    for (const auto* role : {"baseColor", "normal", "geometry", "errorMaterial"})
    {
        ASSERT_TRUE(ResolveRenderDefaults({{"consumers", {role}}}, selected));
        ASSERT_EQ(selected.Roles.size(), 1U);
        ASSERT_TRUE(selected.Roles.contains(role));
        std::cout << role << " " << selected.Roles.at(role).Asset << '\n';
    }
    EXPECT_FALSE(ResolveRenderDefaults({{"consumers", {"other"}}}, selected));
    EXPECT_FALSE(ResolveRenderDefaults({{"consumers", {"geometry", "geometry"}}}, selected));
    EXPECT_FALSE(ResolveRenderDefaults({{"overrides", {{"normal", Key(kOther)}}}}, selected));
    EXPECT_FALSE(ResolveRenderDefaults({{"consumers", {"baseColor"}}, {"optionalTextures", {Key(kOther), Key(kOther)}}},
                                       selected));
}

TEST_F(RenderDefaults, UndeliveredOptionalKinds)
{
    pg::build::RenderDefaults selected;
    ASSERT_TRUE(ResolveRenderDefaults({{"consumers", {"baseColor"}}}, selected));
    const auto& base = selected.Roles.at("baseColor");
    CatalogIndex index{.Owners = {"Engine"}};
    index.Products.emplace(base, IndexedProduct{.Product = {.Id = base, .Kind = "Texture"}});
    // 包中只有基色，没有目标产品或依赖边可供判断可选项的类型。
    for (const auto id : kNonTextures)
    {
        SCOPED_TRACE(id);
        pg::build::RenderDefaults policy;
        EXPECT_FALSE(ResolveRenderDefaults({{"consumers", {"baseColor"}}, {"optionalTextures", {Key(id)}}}, policy));
        selected.OptionalTextures = {ProductKey{.Asset = std::string(id)}};
        EXPECT_FALSE(CheckRenderDefaults(selected, index));
    }
    for (const std::string_view id : {kOther, std::string_view{"9afee9856c9c45409061417447c418b1"}})
    {
        ASSERT_TRUE(ResolveRenderDefaults({{"consumers", {"baseColor"}}, {"optionalTextures", {Key(id)}}}, selected));
        EXPECT_TRUE(CheckRenderDefaults(selected, index));
    }
}

TEST_F(RenderDefaults, OverrideOwnership)
{
    pg::build::RenderDefaults selected;
    const Json policy{
        {"consumers", {"baseColor", "errorMaterial"}},
        {"overrides", {{"baseColor", Key(kProjectTexture)}}},
    };
    ASSERT_TRUE(ResolveRenderDefaults(policy, selected));
    const ProductKey projectTexture{.Asset = std::string(kProjectTexture)};
    EXPECT_EQ(selected.Roles.at("baseColor"), projectTexture);
    const auto& material = selected.Roles.at("errorMaterial");
    CatalogIndex index{.Owners = {"Engine", "Project"}};
    index.Products.emplace(material, IndexedProduct{.Product = {.Id = material, .Kind = "Material"}});
    EXPECT_FALSE(CheckRenderDefaults(selected, index));
    index.Products.emplace(projectTexture, IndexedProduct{.Product = {.Id = projectTexture, .Kind = "Texture"}});
    EXPECT_FALSE(CheckRenderDefaults(selected, index));
    auto& texture = index.Products.at(projectTexture);
    texture.CatalogOrdinal = 1;
    ASSERT_TRUE(CheckRenderDefaults(selected, index));
    texture.Product.Kind = "Mesh";
    EXPECT_FALSE(CheckRenderDefaults(selected, index));
    texture.Product.Kind = "Texture";
    selected.OptionalTextures.insert(projectTexture);
    EXPECT_FALSE(CheckRenderDefaults(selected, index));
    selected.OptionalTextures.clear();
    const ProductKey soft{.Asset = std::string(kOther)};
    selected.OptionalTextures.insert(soft);
    auto& edges = index.Products.at(material).Product.Dependencies;
    edges.push_back({.Id = soft, .Kind = "Texture", .Load = "Hard"});
    EXPECT_FALSE(CheckRenderDefaults(selected, index));
    edges.back().Load = "Soft";
    EXPECT_TRUE(CheckRenderDefaults(selected, index));
    edges.back().Kind = "Material";
    EXPECT_FALSE(CheckRenderDefaults(selected, index));
}

TEST_F(RenderDefaults, StartupRoundTrip)
{
    Entry entry{
        .Identity = {.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = "windows-x64-release"},
        .Root = std::string(kBundleRoot),
    };
    const auto old = EncodeEntry(entry);
    ASSERT_TRUE(old);
    const auto decode = [&](const auto& bytes) { return DecodeEntry(bytes, entry.Identity, Layout::kBundle); };
    auto previous = decode(*old);
    ASSERT_TRUE(previous);
    EXPECT_FALSE(previous->Startup.RenderDefaults);
    EXPECT_EQ(EncodeEntry(*previous).value_or(deployment::Bytes{}), *old);
    auto& selected = entry.Startup.RenderDefaults.emplace();
    ASSERT_TRUE(ResolveRenderDefaults({{"consumers", {"baseColor"}}, {"optionalTextures", {Key(kOther)}}}, selected));
    auto encoded = EncodeEntry(entry);
    ASSERT_TRUE(encoded);
    const auto restored = decode(*encoded);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->Startup.RenderDefaults, entry.Startup.RenderDefaults);
    std::string text;
    for (const auto byte : *encoded)
    {
        text.push_back(static_cast<char>(byte));
    }
    auto root = Json::parse(text, nullptr, false);
    ASSERT_TRUE(root.is_object());
    auto& startup = root.at("startup");
    auto& defaults = startup.at("renderDefaults");
    EXPECT_EQ(defaults.at("baseColor"), Key(selected.Roles.at("baseColor").Asset));
    EXPECT_EQ(defaults.at("optionalTextures"), Json::array({Key(kOther)}));
    defaults.emplace("wrongRole", Key(kOther));
    EXPECT_FALSE(decode(Bytes(root.dump())));
    defaults.erase("wrongRole");
    defaults.at("optionalTextures").push_back(Key(kOther));
    EXPECT_FALSE(decode(Bytes(root.dump())));
    for (const auto id : kNonTextures)
    {
        SCOPED_TRACE(id);
        defaults.at("optionalTextures") = Json::array({Key(id)});
        EXPECT_FALSE(decode(Bytes(root.dump())));
        selected.OptionalTextures = {ProductKey{.Asset = std::string(id)}};
        EXPECT_FALSE(EncodeEntry(entry));
    }
    defaults.at("optionalTextures") = Json::array({defaults.at("baseColor")});
    EXPECT_FALSE(decode(Bytes(root.dump())));
    const auto pos = text.find(R"("baseColor":)");
    ASSERT_NE(pos, std::string::npos);
    text.insert(pos, R"("baseColor":)" + Key(kOther).dump() + ",");
    EXPECT_FALSE(decode(Bytes(text)));
    startup.erase("renderDefaults");
    EXPECT_EQ(Bytes(root.dump()), *old);
}
} // namespace
} // namespace pg::build::test
