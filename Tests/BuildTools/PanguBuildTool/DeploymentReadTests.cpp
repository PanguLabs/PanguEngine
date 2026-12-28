#include "BuiltinCookFixture.h"
#include "StageFixture.h"

#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <InputMapping.h>
#include <WindowTypes.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build::test
{
namespace
{
using namespace deployment;
using Json = nlohmann::ordered_json;

class DeploymentRead : public StageFixture
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(StageFixture::SetUp());
        // 用例会留下符号链接和同卷别名，重跑从本用例的空夹具开始。
        for (const auto* const name : {"Install", "Outside"})
        {
            std::error_code error;
            fs::remove_all(TestRoot() / name, error);
            ASSERT_FALSE(error) << error.message();
        }
    }
};

const Identity kIdentity{.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = "windows-x64-release"};
const ProductKey kId{.Asset = "00000000000000000000000000007000"};
const BlockKey kBlock{.Owner = kId, .Kind = BlockKind::kMain};
constexpr std::string_view kMember = "Products/palette.bin";
constexpr std::string_view kFirst = "Versions/first/CompiledAssets";
constexpr std::string_view kSecond = "Versions/second/CompiledAssets";
constexpr std::string_view kPayload = "palette";

[[nodiscard]] std::string Digest(std::string_view content) { return ddc::HashBytes(Bytes(content)).ToHex(); }

[[nodiscard]] std::string CatalogText(std::string_view owner = "Project", std::string_view id = kId.Asset,
                                      std::string_view payload = kPayload)
{
    return Json{
        {"version", 1},
        {"projectId", kIdentity.ProjectId},
        {"target", kIdentity.Target},
        {"owner", owner},
        {
            "products",
            Json::array({
                {
                    {"asset", id},
                    {"subId", 0},
                    {"kind", "example.palette/Palette"},
                    {"encoding", "PaletteRGB8"},
                    {"encodingVersion", 1},
                    {"member", kMember},
                    {"dependencies", Json::array()},
                },
            }),
        },
        {
            "members",
            Json::array(
                {{{"name", kMember}, {"size", payload.size()}, {"sha256", Digest(payload)}, {"storage", "file"}}}),
        },
    }
        .dump();
}

[[nodiscard]] std::string CatalogWithProducts(std::string_view owner, std::size_t first, std::size_t count)
{
    auto catalog = std::format(R"({{"version":1,"projectId":"{}","target":"{}","owner":"{}","products":[)",
                               kIdentity.ProjectId, kIdentity.Target, owner);
    for (std::size_t offset = 0; offset < count; ++offset)
    {
        if (offset != 0)
        {
            catalog += ',';
        }
        const auto id = first + offset;
        std::format_to(std::back_inserter(catalog),
                       R"({{"asset":"{:032x}","subId":0,"kind":"Scene","encoding":"x","encodingVersion":1,)"
                       R"("member":"{:06x}","dependencies":[]}})",
                       id, id);
    }
    catalog += R"(],"members":[)";
    const auto sha256 = Digest(kPayload);
    for (std::size_t offset = 0; offset < count; ++offset)
    {
        if (offset != 0)
        {
            catalog += ',';
        }
        std::format_to(std::back_inserter(catalog), R"({{"name":"{:06x}","size":{},"sha256":"{}","storage":"file"}})",
                       first + offset, kPayload.size(), sha256);
    }
    catalog += "]}";
    return catalog;
}

[[nodiscard]] Entry MakeEntry(std::string_view root, std::string_view catalog)
{
    Entry entry{
        .Identity = kIdentity,
        .Root = std::string{root},
        .Catalogs =
            {
                {
                    .Owner = "Project",
                    .Provider = "Project",
                    .Version = 1,
                    .Path = "catalog.json",
                    .Size = catalog.size(),
                    .Sha256 = Digest(catalog),
                },
            },
    };
    entry.Install.Owners.emplace("Project", OwnerBinding{.Provider = "Project"});
    if (root != kBundleRoot)
    {
        entry.Revision = 1;
        entry.InputManifestHash = Digest("input");
    }
    return entry;
}

[[nodiscard]] Json EntryJson(const deployment::Bytes& bytes)
{
    std::string text;
    for (const auto byte : bytes)
    {
        text.push_back(static_cast<char>(byte));
    }
    return Json::parse(text, nullptr, false);
}

struct Bundle
{
    std::map<std::string, deployment::Bytes, std::less<>> Files;
    std::map<std::string, unsigned, std::less<>> Reads;

    [[nodiscard]] Source Open()
    {
        return Source{[this](std::string_view name, std::uint64_t limit) -> Checked<deployment::Bytes>
                      {
                          ++Reads[std::string{name}];
                          const auto file = Files.find(name);
                          if (file == Files.end() || file->second.size() > limit)
                          {
                              return std::unexpected(
                                  DeploymentError{.Code = DeploymentErrorCode::kLimit, .Member = std::string{name}});
                          }
                          return file->second;
                      }};
    }
};

void Write(const fs::path& file, std::string_view text)
{
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    ASSERT_FALSE(error);
    std::ofstream output{file, std::ios::binary};
    output << text;
    output.close();
    ASSERT_TRUE(output);
}

void WriteEntry(const fs::path& root, const Entry& entry)
{
    const auto bytes = EncodeEntry(entry);
    ASSERT_TRUE(bytes);
    Write(root / "current.json", EntryJson(*bytes).dump());
}

template <class T>
void ExpectPathError(const Checked<T>& result)
{
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().Code, DeploymentErrorCode::kPath);
    EXPECT_EQ(result.error().Field, "source");
}

TEST_F(DeploymentRead, CheckOrder)
{
    const auto catalog = CatalogText();
    const auto entry = EncodeEntry(MakeEntry(kBundleRoot, catalog));
    ASSERT_TRUE(entry);
    const auto good = EntryJson(*entry);
    ASSERT_FALSE(good.is_discarded());
    const std::string catalogPath = "CompiledAssets/catalog.json";
    const std::string memberPath = "CompiledAssets/" + std::string{kMember};
    Bundle bundle;
    bundle.Files[catalogPath] = Bytes(catalog);
    bundle.Files[memberPath] = Bytes(kPayload);
    for (const auto* const field : {"projectId", "target", "root"})
    {
        SCOPED_TRACE(field);
        auto bad = good;
        bad.at(field) = "../outside";
        bundle.Files["current.json"] = Bytes(bad.dump());
        EXPECT_FALSE(OpenDeployment(bundle.Open(), kIdentity, Layout::kBundle));
    }
    EXPECT_EQ(bundle.Reads.size(), 1U);
    EXPECT_EQ(bundle.Reads[catalogPath], 0U);

    auto bad = good;
    bad.at("catalogs").at(0).at("size") = kMaxDeploymentBytes + 1;
    bundle.Files["current.json"] = Bytes(bad.dump());
    EXPECT_FALSE(OpenDeployment(bundle.Open(), kIdentity, Layout::kBundle));
    EXPECT_EQ(bundle.Reads[catalogPath], 0U);

    // 等长且无法解析的字节应在摘要检查处失败。
    bundle.Files["current.json"] = *entry;
    bundle.Files[catalogPath] = Bytes(std::string(catalog.size(), '!'));
    const auto badHash = OpenDeployment(bundle.Open(), kIdentity, Layout::kBundle);
    ASSERT_FALSE(badHash);
    EXPECT_EQ(badHash.error().Field, "catalogs.sha256");

    bundle.Files[catalogPath] = Bytes(catalog);
    const auto opened = OpenDeployment(bundle.Open(), kIdentity, Layout::kBundle);
    ASSERT_TRUE(opened) << opened.error().Field << ' ' << opened.error().Member;
    EXPECT_EQ(bundle.Reads[memberPath], 0U);
    bundle.Files[memberPath] = Bytes("corrupt");
    EXPECT_FALSE(ReadBlock(*opened, kBlock));
    bundle.Files[memberPath] = Bytes("short");
    EXPECT_FALSE(ReadBlock(*opened, kBlock));
    bundle.Files[memberPath] = Bytes("palette+");
    EXPECT_FALSE(ReadBlock(*opened, kBlock));
    bundle.Files[memberPath] = Bytes(kPayload);
    EXPECT_EQ(ReadBlock(*opened, kBlock), Bytes(kPayload));
}

TEST_F(DeploymentRead, PinnedSource)
{
    const auto catalog = CatalogText();
    const auto root = TestRoot() / "Install";
    const auto firstRoot = root / kFirst;
    const auto secondRoot = root / kSecond;
    EXPECT_NE(firstRoot, secondRoot);
    for (const auto& version : {firstRoot, secondRoot})
    {
        ASSERT_NO_FATAL_FAILURE(Write(version / "catalog.json", catalog));
        ASSERT_NO_FATAL_FAILURE(Write(version / kMember, kPayload));
    }
    ASSERT_NO_FATAL_FAILURE(WriteEntry(root, MakeEntry(kFirst, catalog)));
    const auto source = OpenFiles(root);
    ASSERT_TRUE(source);
    const auto first = OpenDeployment(*source, kIdentity, Layout::kDesktop);
    ASSERT_TRUE(first) << first.error().Field << ' ' << first.error().Member;
    auto secondEntry = MakeEntry(kSecond, catalog);
    secondEntry.Revision = 2;
    ASSERT_NO_FATAL_FAILURE(WriteEntry(root, secondEntry));
    const auto second = OpenDeployment(*source, kIdentity, Layout::kDesktop);
    ASSERT_TRUE(second);
    ASSERT_NO_FATAL_FAILURE(Write(secondRoot / kMember, "corrupt"));
    EXPECT_EQ(ReadBlock(*first, kBlock), Bytes(kPayload));
    EXPECT_FALSE(ReadBlock(*second, kBlock));
    ASSERT_NO_FATAL_FAILURE(Write(firstRoot / kMember, "corrupt"));
    EXPECT_FALSE(ReadBlock(*first, kBlock));
}

TEST_F(DeploymentRead, StopsReadingAfterAggregateLimit)
{
    constexpr std::size_t kDomainCount = 4;
    constexpr auto kProductsPerCatalog = (kMaxDeploymentRecords / (kDomainCount - 1)) + 1;
    constexpr std::string_view kUnread = "CompiledAssets/Domains/3/catalog.json";
    const std::array<std::string_view, kDomainCount> owners{
        "Engine",
        "EnginePlugin/example.core",
        "Project",
        "ProjectPlugin/example.tail",
    };
    const std::array<std::string_view, kDomainCount> providers{"Engine", "example.core", "Project", "example.tail"};
    Entry entry{.Identity = kIdentity, .Root = std::string{kBundleRoot}};
    Bundle bundle;
    for (std::size_t ordinal = 0; ordinal < kDomainCount; ++ordinal)
    {
        const auto owner = owners.at(ordinal);
        const std::string provider{providers.at(ordinal)};
        const auto path = CatalogPath(ordinal, kDomainCount);
        const auto raw = ordinal + 1 == kDomainCount
                             ? CatalogText(owner)
                             : CatalogWithProducts(owner, (ordinal * kProductsPerCatalog) + 1, kProductsPerCatalog);
        entry.Install.Owners.emplace(owner, OwnerBinding{.Provider = provider});
        entry.Catalogs.push_back({
            .Owner = std::string{owner},
            .Provider = provider,
            .Path = path,
            .Size = raw.size(),
            .Sha256 = Digest(raw),
        });
        // 第四份在预算超限时不应打开。
        if (ordinal + 1 != kDomainCount)
        {
            bundle.Files.emplace(std::string{kBundleRoot} + '/' + path, Bytes(raw));
        }
    }
    const auto bytes = EncodeEntry(entry);
    ASSERT_TRUE(bytes);
    bundle.Files["current.json"] = *bytes;
    const auto opened = OpenDeployment(bundle.Open(), kIdentity, Layout::kBundle);
    ASSERT_FALSE(opened);
    EXPECT_EQ(opened.error().Code, DeploymentErrorCode::kLimit);
    EXPECT_EQ(opened.error().Field, "catalogs.records");
    EXPECT_EQ(opened.error().Member, "Project");
    const auto third = bundle.Reads.find("CompiledAssets/Domains/2/catalog.json");
    ASSERT_NE(third, bundle.Reads.end());
    EXPECT_EQ(third->second, 1U);
    EXPECT_FALSE(bundle.Reads.contains(kUnread));
}

TEST_F(DeploymentRead, PreservesDomainAndStartupOrdering)
{
    constexpr std::string_view kEngineId = "00000000000000000000000000007001";
    constexpr std::string_view kEnginePayload = "engine!";
    const auto engineCatalog = CatalogText("Engine", kEngineId, kEnginePayload);
    const auto projectCatalog = CatalogText();
    auto entry = MakeEntry(kBundleRoot, projectCatalog);
    entry.Install.Owners.emplace("Engine", OwnerBinding{.Provider = "Engine"});
    entry.Catalogs.front().Path = "Domains/1/catalog.json";
    entry.Catalogs.insert(entry.Catalogs.begin(), {
                                                      .Owner = "Engine",
                                                      .Provider = "Engine",
                                                      .Path = "Domains/0/catalog.json",
                                                      .Size = engineCatalog.size(),
                                                      .Sha256 = Digest(engineCatalog),
                                                  });
    const input::MappingId first{.Bytes = {1}};
    const input::MappingId second{.Bytes = {2}};
    entry.Startup.Window = {
        .Title = "Palette",
        .Content = {.Width = 800, .Height = 600},
        .Display = window::Mode::kBorderless,
        .Resizable = false,
    };
    entry.Startup.Mappings = {first, second};
    entry.Startup.InitialMappings = {{.Id = second, .Priority = -8}, {.Id = first, .Priority = 2}};
    const auto bytes = EncodeEntry(entry);
    ASSERT_TRUE(bytes);
    Bundle bundle;
    bundle.Files = {
        {"current.json", *bytes},
        {"CompiledAssets/Domains/0/catalog.json", Bytes(engineCatalog)},
        {"CompiledAssets/Domains/1/catalog.json", Bytes(projectCatalog)},
        {"CompiledAssets/Domains/0/" + std::string{kMember}, Bytes(kEnginePayload)},
        {"CompiledAssets/Domains/1/" + std::string{kMember}, Bytes(kPayload)},
    };
    const auto opened = OpenDeployment(bundle.Open(), kIdentity, Layout::kBundle);
    ASSERT_TRUE(opened) << opened.error().Field << ' ' << opened.error().Member;
    EXPECT_EQ(opened->Entry.Startup.Window, entry.Startup.Window);
    EXPECT_EQ(opened->Entry.Startup.Mappings, entry.Startup.Mappings);
    ASSERT_EQ(opened->Entry.Startup.InitialMappings.size(), 2U);
    EXPECT_EQ(opened->Entry.Startup.InitialMappings.at(0).Id, second);
    EXPECT_EQ(opened->Entry.Startup.InitialMappings.at(0).Priority, -8);
    EXPECT_EQ(opened->Entry.Startup.InitialMappings.at(1).Id, first);
    EXPECT_EQ(opened->Entry.Startup.InitialMappings.at(1).Priority, 2);
    EXPECT_EQ(ReadBlock(*opened, {.Owner = ProductKey{.Asset = std::string{kEngineId}}, .Kind = BlockKind::kMain}),
              Bytes(kEnginePayload));
    EXPECT_EQ(ReadBlock(*opened, kBlock), Bytes(kPayload));
    std::swap(entry.Catalogs.at(0), entry.Catalogs.at(1));
    EXPECT_FALSE(EncodeEntry(entry));
}

TEST_F(DeploymentRead, RejectsPhysicalAliases)
{
    const auto catalog = CatalogText();
    const auto root = TestRoot() / "Install";
    const auto version = root / kFirst;
    const auto outside = TestRoot() / "Outside";
    ASSERT_NO_FATAL_FAILURE(Write(version / "catalog.json", catalog));
    ASSERT_NO_FATAL_FAILURE(Write(outside / "palette.bin", kPayload));
    ASSERT_NO_FATAL_FAILURE(WriteEntry(root, MakeEntry(kFirst, catalog)));
    std::error_code error;
    fs::create_directory(version / "Products", error);
    ASSERT_FALSE(error);
    fs::create_hard_link(outside / "palette.bin", version / kMember, error);
    ASSERT_FALSE(error);
    const auto source = OpenFiles(root);
    ASSERT_TRUE(source);
    const auto opened = OpenDeployment(*source, kIdentity, Layout::kDesktop);
    ASSERT_TRUE(opened);
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(ReadBlock(*opened, kBlock)));
    fs::remove(version / kMember, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Write(version / "Products/Palette.bin", kPayload));
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(ReadBlock(*opened, kBlock)));
}

TEST_F(DeploymentRead, RejectsLinksToMatchingOutsideBytes)
{
    const auto catalog = CatalogText();
    const auto root = TestRoot() / "Install";
    const auto version = root / kFirst;
    const auto outside = TestRoot() / "Outside";
    ASSERT_NO_FATAL_FAILURE(Write(version / "catalog.json", catalog));
    ASSERT_NO_FATAL_FAILURE(Write(outside / "catalog.json", catalog));
    ASSERT_NO_FATAL_FAILURE(Write(outside / "Products/palette.bin", kPayload));
    ASSERT_NO_FATAL_FAILURE(WriteEntry(root, MakeEntry(kFirst, catalog)));

    const auto source = OpenFiles(root);
    ASSERT_TRUE(source);
    const auto opened = OpenDeployment(*source, kIdentity, Layout::kDesktop);
    ASSERT_TRUE(opened);
    std::error_code error;
    fs::create_directory_symlink(outside / "Products", version / "Products", error);
    ASSERT_FALSE(error) << "需要真实目录符号链接";
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(ReadBlock(*opened, kBlock)));
    ASSERT_TRUE(fs::remove(version / "Products", error)) << error.message();
    fs::create_directory(version / "Products", error);
    ASSERT_FALSE(error);
    fs::create_symlink(outside / kMember, version / kMember, error);
    ASSERT_FALSE(error) << "需要真实文件符号链接";
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(ReadBlock(*opened, kBlock)));
    ASSERT_TRUE(fs::remove(version / "catalog.json", error)) << error.message();
    fs::create_symlink(outside / "catalog.json", version / "catalog.json", error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(OpenDeployment(*source, kIdentity, Layout::kDesktop)));
    fs::create_directories((root / kSecond).parent_path(), error);
    ASSERT_FALSE(error);
    fs::create_directory_symlink(outside, root / kSecond, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(OpenFiles(root / kSecond / "")));
    ASSERT_NO_FATAL_FAILURE(WriteEntry(root, MakeEntry(kSecond, catalog)));
    ASSERT_NO_FATAL_FAILURE(ExpectPathError(OpenDeployment(*source, kIdentity, Layout::kDesktop)));
}
} // namespace
} // namespace pg::build::test
