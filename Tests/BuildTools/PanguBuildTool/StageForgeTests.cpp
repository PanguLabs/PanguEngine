#include "BuiltinCookFixture.h"

#include "BuiltinCook.h"
#include "BundleStage.h"
#include "DeploymentManifest.h"
#include "StageBatch.h"
#include "StageCommand.h"

#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistryFixture.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <PathEncoding.h>
#include <TestWorkspace.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build::test
{
namespace
{
constexpr std::string_view kProject = "a7820e5409314f2b92de6f077a2e18c3";
constexpr std::string_view kRawKey = "/Game/license.txt";
constexpr std::string_view kRawText = "Stage Forge fixture license\n";
constexpr std::string_view kTileSource = "/Game/textures/tile.png";
constexpr std::string_view kTextureGenerator = "builtin.texture";

#ifdef _WIN32
constexpr std::string_view kTarget = "Windows";
#elifdef __APPLE__
constexpr std::string_view kTarget = "macOS";
#else
constexpr std::string_view kTarget = "Linux";
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
constexpr std::string_view kArchitecture = "arm64";
#else
constexpr std::string_view kArchitecture = "x64";
#endif

// 与 Cook 成本用例使用同一份可稳定触发独立转换的 4×4 PNG。
constexpr auto kEditedPng = std::to_array(
    "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52\x00\x00\x00\x04\x00\x00\x00\x04"
    "\x08\x02\x00\x00\x00\x26\x93\x09\x29\x00\x00\x00\x3f\x49\x44\x41\x54\x78\x01\x01\x34\x00\xcb\xff"
    "\x00\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8"
    "\x00\x20\xf8\x00\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x00\x20\xf8\x00\x20\xf8"
    "\x00\x20\xf8\x00\x20\xf8\xb7\xc3\x11\x81\x3b\x78\x1a\xb5\x00\x00\x00\x00\x49\x45\x4e\x44\xae\x42\x60\x82");

using Files = std::map<std::string, std::string, std::less<>>;

struct PublishedFiles
{
    fs::path Root;
    Files Catalogs;
    Files Members;
    deployment::Bytes Description;
};

struct StageRun
{
    DeploymentManifest Manifest;
    StageReceipt Receipt;
    CookReport Cook;
    PublishedFiles Published;
};

[[nodiscard]] std::string ExplainDeployment(const deployment::DeploymentError& error)
{
    return error.Field + " " + error.Member;
}

[[nodiscard]] std::string Digest(std::string_view bytes)
{
    return ddc::HashBytes(std::as_bytes(std::span{bytes})).ToHex();
}

[[nodiscard]] std::string_view RelativeMember(const DeploymentManifest& manifest, std::string_view path)
{
    if (manifest.Layout == deployment::Layout::kDesktop && path.starts_with("Versions/"))
    {
        path.remove_prefix(std::string_view{"Versions/"}.size() + manifest.Batch.size() + 1U);
    }
    return path;
}

[[nodiscard]] testing::AssertionResult SameBytes(const fs::path& expected, std::string_view expectedBytes,
                                                 const fs::path& actual, std::string_view actualBytes)
{
    const auto [left, right] = std::ranges::mismatch(expectedBytes, actualBytes);
    if (left == expectedBytes.end() && right == actualBytes.end())
    {
        return testing::AssertionSuccess();
    }
    return testing::AssertionFailure() << "目录 " << actual.parent_path() << "，成员 " << actual.filename()
                                       << "，首个差异字节偏移 " << (right - actualBytes.begin()) << "，实际长度 "
                                       << actualBytes.size() << "，预期长度 " << expectedBytes.size() << "，预期文件 "
                                       << expected;
}

void ExpectSameFiles(const PublishedFiles& expected, const PublishedFiles& actual, const Files& expectedFiles,
                     const Files& actualFiles)
{
    ASSERT_EQ(actualFiles.size(), expectedFiles.size()) << actual.Root;
    for (const auto& [member, expectedBytes] : expectedFiles)
    {
        const auto found = actualFiles.find(member);
        ASSERT_NE(found, actualFiles.end()) << actual.Root / member;
        ASSERT_TRUE(SameBytes(expected.Root / member, expectedBytes, actual.Root / member, found->second));
    }
}

void ExpectSamePublication(const PublishedFiles& expected, const PublishedFiles& actual)
{
    ASSERT_NO_FATAL_FAILURE(ExpectSameFiles(expected, actual, expected.Catalogs, actual.Catalogs));
    ASSERT_NO_FATAL_FAILURE(ExpectSameFiles(expected, actual, expected.Members, actual.Members));
    EXPECT_EQ(actual.Description, expected.Description) << actual.Root;
}

void ReadPublished(const fs::path& root, const DeploymentManifest& manifest, PublishedFiles& published,
                   std::size_t extraProducts = 0)
{
    SCOPED_TRACE(root);
    const auto source = deployment::OpenFiles(root);
    ASSERT_TRUE(source) << ExplainDeployment(source.error());
    auto deployed = deployment::OpenDeployment(*source, manifest.Identity, manifest.Layout);
    ASSERT_TRUE(deployed) << ExplainDeployment(deployed.error());
    ASSERT_EQ(deployed->Entry.Root, manifest.Entry.Root);
    constexpr ProductId kTileMaterial{.Asset = {.Low = 0x6001}};
    constexpr std::array kExpectedProducts{kWorld, kMapping, kWall, kTile, kTileMaterial};
    ASSERT_EQ(deployed->Index.Products.size(), kExpectedProducts.size() + extraProducts);
    for (const auto product : kExpectedProducts)
    {
        const deployment::BlockKey key{
            .Owner = deployment::ProductKey{.Asset = FormatAssetId(product.Asset)},
            .Kind = deployment::BlockKind::kMain,
        };
        EXPECT_TRUE(deployed->Index.Blocks.contains(key));
    }

    auto entry = deployed->Entry;
    entry.Root = deployment::kBundleRoot;
    entry.Revision.reset();
    // 输入证据摘要绑定不同轮次的请求字节，逐轮单独复核。
    entry.InputManifestHash.reset();
    const auto normalized = deployment::EncodeEntry(entry);
    ASSERT_TRUE(normalized) << ExplainDeployment(normalized.error());
    published = {
        .Root =
            manifest.Layout == deployment::Layout::kDesktop ? root / fs::path(manifest.Entry.Root).parent_path() : root,
        .Description = *normalized,
    };

    for (const auto& member : manifest.Members)
    {
        if (member.Category == MemberCategory::kEntry)
        {
            continue;
        }
        const auto path = root / member.Path;
        auto actual = ReadCookFile(path);
        ASSERT_EQ(actual.size(), member.Length) << path;
        ASSERT_EQ(Digest(actual), member.Sha256) << path;
        auto& files = member.Category == MemberCategory::kCatalog ? published.Catalogs : published.Members;
        ASSERT_TRUE(files.emplace(RelativeMember(manifest, member.Path), std::move(actual)).second) << path;
    }
    ASSERT_EQ(published.Catalogs.size(), deployed->Entry.Catalogs.size());
    ASSERT_TRUE(
        deployed->Index.Blocks.contains({.Owner = deployment::Package{}, .Kind = deployment::BlockKind::kInputIndex}));
    for (const auto& [key, block] : deployed->Index.Blocks)
    {
        const auto& catalog = deployed->Entry.Catalogs.at(block.CatalogOrdinal);
        const auto path = deployed->Entry.Root + "/" + deployment::BlockMemberPath(catalog, block.Member.Name);
        const auto actual = deployment::ReadBlock(*deployed, key);
        ASSERT_TRUE(actual) << ExplainDeployment(actual.error());
        const auto file = published.Members.find(RelativeMember(manifest, path));
        ASSERT_NE(file, published.Members.end()) << path;
        EXPECT_EQ(*actual, Bytes(file->second)) << path;
    }

    EXPECT_EQ(std::ranges::count(manifest.Members, MemberCategory::kRaw, &DeploymentMember::Category), 1);
    const auto raw = std::ranges::find(manifest.Members, kRawKey, &DeploymentMember::Source);
    ASSERT_NE(raw, manifest.Members.end());
    EXPECT_EQ(raw->Category, MemberCategory::kRaw);
    const auto rawBytes = published.Members.find(RelativeMember(manifest, raw->Path));
    ASSERT_NE(rawBytes, published.Members.end()) << raw->Path;
    EXPECT_EQ(rawBytes->second, kRawText);
    const auto decision = manifest.RawDecisions.find(kRawKey);
    ASSERT_NE(decision, manifest.RawDecisions.end());
    EXPECT_EQ(decision->second.RuleLocation, "/raw/0");
    EXPECT_TRUE(decision->second.Exclusion.empty());
}

void RecordRound(std::string_view label, const PreparedBatch& batch, const CookReport& cook,
                 std::chrono::nanoseconds elapsed)
{
    const auto evidence = ReadCookFile(batch.PayloadRoot.parent_path() / kBatchEvidenceName);
    ASSERT_EQ(evidence.size(), batch.Manifest.InputManifestLength);
    ASSERT_EQ(Digest(evidence), batch.Manifest.InputManifestHash);
    EXPECT_EQ(cook.InputManifestHash.ToHex(), batch.Manifest.InputManifestHash);
    std::uint64_t productBytes{};
    std::uint64_t catalogBytes{};
    for (const auto& member : batch.Manifest.Members)
    {
        if (member.Category == MemberCategory::kProduct)
        {
            productBytes += member.Length;
        }
        else if (member.Category == MemberCategory::kCatalog)
        {
            catalogBytes += member.Length;
        }
    }
    auto encoded = Json::array();
    for (const auto& task : cook.Encoded)
    {
        encoded.push_back({{"source", task.SourceKey}, {"generator", task.Generator}});
    }
    const Json record{
        {"target", batch.Manifest.Identity.Target},
        {"inputManifestHash", batch.Manifest.InputManifestHash},
        {"inputManifestBytes", evidence.size()},
        {"converterStarts", cook.ConverterStarts},
        {"encoded", std::move(encoded)},
        {"productBytes", productBytes},
        {"catalogBytes", catalogBytes},
        {"elapsedNs", elapsed.count()},
    };
    testing::Test::RecordProperty(std::string(label), record.dump());
}

class StageForge : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto base = fs::current_path(error);
        ASSERT_FALSE(error) << error.message();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = pg::test::CreateTestWorkspace(base, "Forge-" + std::to_string(stamp));
        ASSERT_TRUE(directory) << directory.error().message();
        Root = *directory;

        const CookWorkspace workspace(Root);
        ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
        ASSERT_NO_FATAL_FAILURE(asset_tools::test::WriteOriginFixture(workspace.Assets()));
        const auto source = fs::path{PANGU_FORGE_FIXTURE_ROOT};
        const auto origin = source / "Projects/OriginGame/Assets";
        for (const auto* member :
             {"Textures/brick.png", "Textures/tile.png", "Meshes/wall.gltf", "Meshes/wall-data.bin"})
        {
            const auto data = ReadCookFile(origin / member);
            ASSERT_FALSE(data.empty()) << member;
            ASSERT_NO_FATAL_FAILURE(workspace.Write(member, data));
        }
        workspace.Write("license.txt", kRawText);
        WriteAssetFixture(Root / "Game/Project.toml",
                          "[project]\nname = 'Stage Forge'\nid = '" + std::string{kProject} + "'\n");
        Patch = source / "Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch";
    }

    [[nodiscard]] Json Request(std::string_view layout, std::string_view strategy) const
    {
        const Json tools{
            {"assetTool", PANGU_RENDER_ASSET_TOOL},
            {"converter", PANGU_FORGE_CONVERTER},
            {"patch", plugin::PathToUtf8(Patch, true)},
        };
        const Json window{
            {"title", "Stage Forge"}, {"width", 640}, {"height", 480}, {"mode", "Windowed"}, {"resizable", true},
        };
        return {
            {"version", 1},
            {"projectId", kProject},
            {"target", kTarget},
            {"targetId", {{"platform", kTarget}, {"architecture", kArchitecture}, {"configuration", "Release"}}},
            {"layout", layout},
            {"strategy", strategy},
            {"workRoot", "Build/Stage"},
            {"engineRoot", "Engine"},
            {"projectRoot", "Game"},
            {"buildRoot", "Build"},
            {"destination", "Install"},
            {"mounts", Json::array({{{"virtualPrefix", "/Game"}, {"physicalRoot", "Game/Assets"}, {"owner", "game"}}})},
            {"owners", Json::array({{{"domain", "Project"}, {"id", "game"}, {"declarationKey", "/Project.toml"}}})},
            {"initialMappings", Json::array({{{"id", FormatAssetId(kMapping.Asset)}, {"priority", 5}}})},
            {"cook", {{"roots", {FormatAssetId(kWorld.Asset)}}}},
            {"cache", {{"mode", "readWrite"}}},
            {"tools", tools},
            {"exportedTags", Json::array()},
            {"raw", Json::array({{{"key", kRawKey}, {"ruleLocation", "/raw/0"}}})},
            {"supportFiles", Json::array()},
            {"window", window},
        };
    }

    [[nodiscard]] const fs::path& Workspace() const { return Root; }

    void RunRound(std::string_view label, std::string_view batchId, const Json& request, StageRun& result,
                  std::size_t extraProducts = 0) const
    {
        SCOPED_TRACE(label);
        const auto requestPath = Root / "Stage.json";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(requestPath, request.dump()));
        const auto start = std::chrono::steady_clock::now();
        const auto receipt = RunStageRequest(requestPath, batchId, {}, &result.Cook);
        ASSERT_TRUE(receipt) << Explain(receipt.error());
        const auto batch = OpenBatch(*receipt, receipt->Identity, batchId);
        ASSERT_TRUE(batch) << Explain(batch.error());

        auto output = receipt->DesktopRoot;
        if (batch->Manifest.Layout == deployment::Layout::kBundle)
        {
            output = Root / label;
            const auto materialized = MaterializeBundle(*batch, output);
            ASSERT_TRUE(materialized) << Explain(materialized.error());
            const auto verified = VerifyBundle(*batch, output);
            ASSERT_TRUE(verified) << Explain(verified.error());
        }
        else
        {
            ASSERT_TRUE(receipt->Revision.has_value());
            ASSERT_FALSE(output.empty());
            EXPECT_TRUE(receipt->StateWarning.empty());
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        result.Receipt = *receipt;
        result.Manifest = batch->Manifest;
        ASSERT_NO_FATAL_FAILURE(RecordRound(label, *batch, result.Cook, elapsed));
        ASSERT_NO_FATAL_FAILURE(ReadPublished(output, result.Manifest, result.Published, extraProducts));
    }

private:
    fs::path Root;
    fs::path Patch;
};

TEST_F(StageForge, RenderDefaults)
{
    const auto folder = Workspace() / "Engine/Assets/Defaults";
    std::error_code error;
    fs::copy(fs::path(PANGU_FORGE_FIXTURE_ROOT) / "Assets/Defaults", folder, fs::copy_options::recursive, error);
    ASSERT_FALSE(error) << error.message();
    auto request = Request("bundle", "shipping");
    request.at("mounts").push_back(
        {{"virtualPrefix", "/Engine"}, {"physicalRoot", "Engine/Assets"}, {"owner", "engine"}});
    request.at("owners").push_back({{"domain", "Engine"}, {"id", "engine"}});
    request.at("cook").emplace("defaults", Json::array({FormatAssetId(kBrick.Asset)}));
    request.emplace("renderDefaults", Json::object());
    request.at("renderDefaults") = {
        {"consumers", {"baseColor", "geometry", "errorMaterial"}},
        {"overrides", {{"baseColor", {{"asset", FormatAssetId(kTile.Asset)}, {"subId", 0U}}}}},
    };
    StageRun round;
    ASSERT_NO_FATAL_FAILURE(RunRound("Defaults", "00000000000000000000000000000011", request, round, 4));
    const auto source = deployment::OpenFiles(round.Published.Root);
    ASSERT_TRUE(source);
    const auto view = deployment::OpenDeployment(*source, round.Manifest.Identity, deployment::Layout::kBundle);
    ASSERT_TRUE(view);
    EXPECT_TRUE(view->Index.Products.contains({.Asset = FormatAssetId(kBrick.Asset)}));
    if (!view->Entry.Startup.RenderDefaults)
    {
        FAIL() << "missing renderDefaults";
    }
    const auto& roles = view->Entry.Startup.RenderDefaults->Roles;
    EXPECT_EQ(roles.at("baseColor").Asset, FormatAssetId(kTile.Asset));
    EXPECT_FALSE(roles.contains("normal"));
    const auto& material = view->Index.Products.at(roles.at("errorMaterial")).Product;
    ASSERT_EQ(material.Dependencies.size(), 1U);
    const auto& checker = material.Dependencies.front().Id;
    EXPECT_NE(checker, roles.at("baseColor"));
    EXPECT_EQ(view->Index.Owners.at(view->Index.Products.at(checker).CatalogOrdinal), "Engine");
    EXPECT_EQ(view->Index.Products.at(roles.at("geometry")).Product.Kind, "Mesh");
    for (const auto& item : round.Manifest.Members)
    {
        std::cout << item.Owner << " " << item.Source << " " << item.Path << '\n';
        EXPECT_FALSE(item.Source.contains("flatnormal"));
        EXPECT_NE(item.Category, MemberCategory::kShader);
    }
    request.at("renderDefaults") = {{"consumers", {"normal"}}};
    StageRun normal;
    ASSERT_NO_FATAL_FAILURE(RunRound("Normal", "00000000000000000000000000000012", request, normal, 2));
    const auto normalSource = deployment::OpenFiles(normal.Published.Root);
    ASSERT_TRUE(normalSource);
    const auto normalView =
        deployment::OpenDeployment(*normalSource, normal.Manifest.Identity, deployment::Layout::kBundle);
    ASSERT_TRUE(normalView);
    if (!normalView->Entry.Startup.RenderDefaults)
    {
        FAIL() << "missing normal";
    }
    const auto& normalKey = normalView->Entry.Startup.RenderDefaults->Roles.at("normal");
    const auto bytes = deployment::ReadBlock(*normalView, {.Owner = normalKey, .Kind = deployment::BlockKind::kMain});
    ASSERT_TRUE(bytes);
    ASSERT_GE(bytes->size(), 4U);
    EXPECT_EQ(bytes->at(bytes->size() - 4U), std::byte{128});
    EXPECT_EQ(bytes->at(bytes->size() - 3U), std::byte{128});
    EXPECT_EQ(bytes->at(bytes->size() - 2U), std::byte{255});
    EXPECT_EQ(bytes->back(), std::byte{255});
    EXPECT_FALSE(normalView->Index.Products.contains(checker));

    const auto path = Workspace() / "Stage.json";
    request.at("renderDefaults") = {{"consumers", {"baseColor"}}, {"optionalTextures", {FormatAssetId(kTile.Asset)}}};
    WriteAssetFixture(path, request.dump());
    const auto hard = RunStageRequest(path, "00000000000000000000000000000013", {});
    ASSERT_FALSE(hard);
    EXPECT_EQ(hard.error().Key, "startup.renderDefaults") << Explain(hard.error());
    request.at("renderDefaults") = {{"consumers", {"errorMaterial"}}};
    fs::remove(folder / "Checker.png", error);
    ASSERT_FALSE(error);
    WriteAssetFixture(path, request.dump());
    EXPECT_FALSE(RunStageRequest(path, "00000000000000000000000000000014", {}));
}

TEST_F(StageForge, PublishedBytes)
{
    const auto request = Request("desktop", "shipping");
    StageRun cold;
    ASSERT_NO_FATAL_FAILURE(RunRound("cold", "00000000000000000000000000000001", request, cold));
    EXPECT_GE(cold.Cook.ConverterStarts, 2U);

    StageRun hot;
    ASSERT_NO_FATAL_FAILURE(RunRound("hot", "00000000000000000000000000000002", request, hot));
    EXPECT_EQ(hot.Cook.ConverterStarts, 0U);
    EXPECT_TRUE(hot.Cook.Encoded.empty());
    EXPECT_EQ(cold.Manifest.InputManifestHash, hot.Manifest.InputManifestHash);
    ASSERT_NO_FATAL_FAILURE(ExpectSamePublication(cold.Published, hot.Published));

    const CookWorkspace workspace(Workspace());
    ASSERT_NO_FATAL_FAILURE(workspace.Write("Textures/tile.png", {kEditedPng.data(), kEditedPng.size() - 1U}));
    StageRun edited;
    ASSERT_NO_FATAL_FAILURE(RunRound("edited", "00000000000000000000000000000003", request, edited));
    EXPECT_EQ(edited.Cook.ConverterStarts, 1U);
    const CookTaskId editedTexture{.SourceKey = std::string{kTileSource}, .Generator = std::string{kTextureGenerator}};
    EXPECT_EQ(edited.Cook.Encoded.size(), 1U);
    EXPECT_TRUE(edited.Cook.Encoded.contains(editedTexture));
    EXPECT_NE(edited.Manifest.InputManifestHash, hot.Manifest.InputManifestHash);
    EXPECT_NE(edited.Published.Catalogs, hot.Published.Catalogs);

    auto uncached = request;
    uncached.at("buildRoot") = "CleanBuild";
    uncached.at("workRoot") = "CleanBuild/Stage";
    uncached.at("destination") = "CleanInstall";
    uncached.at("cache").at("mode") = "disabled";
    StageRun clean;
    ASSERT_NO_FATAL_FAILURE(RunRound("clean", "00000000000000000000000000000004", uncached, clean));
    EXPECT_EQ(clean.Cook.ConverterStarts, cold.Cook.ConverterStarts);
    EXPECT_EQ(clean.Cook.TaskHits, 0U);
    ASSERT_NO_FATAL_FAILURE(ExpectSamePublication(clean.Published, edited.Published));

    // 搬走作者树、数据库、DDC 和批次根，把已提交的桌面交付移到独立目录后重新打开。
    std::error_code error;
    const auto offline = Workspace() / "Offline";
    ASSERT_TRUE(fs::create_directory(offline, error)) << error.message();
    for (const auto* member : {"Engine", "Game", "Build", "CleanBuild", "Stage.json"})
    {
        fs::rename(Workspace() / member, offline / member, error);
        ASSERT_FALSE(error) << member << " " << error.message();
    }
    const auto detached = Workspace() / "Detached";
    fs::rename(Workspace() / "Install", detached, error);
    ASSERT_FALSE(error) << error.message();
    PublishedFiles moved;
    ASSERT_NO_FATAL_FAILURE(ReadPublished(detached, edited.Manifest, moved));
    ASSERT_NO_FATAL_FAILURE(ExpectSamePublication(clean.Published, moved));
}

TEST_F(StageForge, PolicyParity)
{
    auto shippingRequest = Request("bundle", "shipping");
    shippingRequest.at("cache").at("mode") = "disabled";
    auto developmentRequest = shippingRequest;
    developmentRequest.at("strategy") = "development";
    StageRun development;
    StageRun shipping;
    ASSERT_NO_FATAL_FAILURE(
        RunRound("development", "00000000000000000000000000000001", developmentRequest, development));
    ASSERT_NO_FATAL_FAILURE(RunRound("shipping", "00000000000000000000000000000002", shippingRequest, shipping));
    EXPECT_EQ(development.Manifest.Strategy, CookMode::kDevelopment);
    EXPECT_EQ(shipping.Manifest.Strategy, CookMode::kShipping);
    EXPECT_GT(development.Cook.ConverterStarts, 0U);
    EXPECT_EQ(shipping.Cook.ConverterStarts, development.Cook.ConverterStarts);
    ASSERT_NO_FATAL_FAILURE(ExpectSamePublication(development.Published, shipping.Published));
    EXPECT_NE(development.Manifest.InputManifestHash, shipping.Manifest.InputManifestHash);

    const auto batch = OpenBatch(shipping.Receipt, shipping.Manifest.Identity, shipping.Manifest.Batch);
    ASSERT_TRUE(batch) << Explain(batch.error());
    const auto texture = std::ranges::find(shipping.Manifest.Members, kTileSource, &DeploymentMember::Source);
    ASSERT_NE(texture, shipping.Manifest.Members.end());
    const auto expectedBytes = ReadCookFile(development.Published.Root / texture->Path);
    ASSERT_FALSE(expectedBytes.empty());
    auto replacedBytes = expectedBytes;
    replacedBytes.front() = replacedBytes.front() == 'x' ? 'y' : 'x';
    const auto replacement = Workspace() / "Replacement";
    const auto substituted = shipping.Published.Root / texture->Path;
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(replacement, replacedBytes));
    std::error_code error;
    ASSERT_TRUE(fs::remove(substituted, error)) << error.message();
    fs::rename(replacement, substituted, error);
    ASSERT_FALSE(error) << error.message();
    const auto actualBytes = ReadCookFile(substituted);
    ASSERT_EQ(actualBytes.size(), expectedBytes.size());
    EXPECT_FALSE(SameBytes(development.Published.Root / texture->Path, expectedBytes, substituted, actualBytes));

    const auto acceptedSwappedFile = VerifyBundle(*batch, shipping.Published.Root);
    ASSERT_FALSE(acceptedSwappedFile);
    EXPECT_EQ(acceptedSwappedFile.error().Key, texture->Path);
    const auto source = deployment::OpenFiles(shipping.Published.Root);
    ASSERT_TRUE(source) << ExplainDeployment(source.error());
    const auto view = deployment::OpenDeployment(*source, shipping.Manifest.Identity, deployment::Layout::kBundle);
    ASSERT_TRUE(view) << ExplainDeployment(view.error());
    const deployment::BlockKey textureBlock{
        .Owner = deployment::ProductKey{.Asset = FormatAssetId(kTile.Asset)},
        .Kind = deployment::BlockKind::kMain,
    };
    const auto bytes = deployment::ReadBlock(*view, textureBlock);
    ASSERT_FALSE(bytes);
    EXPECT_EQ(bytes.error().Code, deployment::DeploymentErrorCode::kConflict);
    EXPECT_EQ(bytes.error().Field, "block.sha256");
    EXPECT_EQ(bytes.error().Member, texture->Path.substr(shipping.Manifest.Entry.Root.size() + 1U));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(substituted, expectedBytes));
    const auto repaired = VerifyBundle(*batch, shipping.Published.Root);
    EXPECT_TRUE(repaired) << Explain(repaired.error());
}

} // namespace
} // namespace pg::build::test
