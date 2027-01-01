#pragma once

#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include "BuiltinCook.h"
#include "PathEncoding.h"

#include <AssetPath.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <vector>

namespace pg::build::test
{
namespace fs = std::filesystem;
using namespace asset_tools;
using asset_tools::test::AssetTree;
using asset_tools::test::CaptureAssetTree;
using asset_tools::test::ReplaceFixtureValue;
using asset_tools::test::WriteAssetFixture;
using Json = nlohmann::json;

inline constexpr ProductId kWorld{.Asset = {.Low = 0x1000}};
inline constexpr ProductId kMapping{.Asset = {.Low = 0x3000}};
inline constexpr ProductId kWall{.Asset = {.Low = 0x4000}};
inline constexpr ProductId kRight{.Asset = {.Low = 0x4001}};
inline constexpr ProductId kBrick{.Asset = {.Low = 0x5000}};
inline constexpr ProductId kTile{.Asset = {.Low = 0x5001}};
inline constexpr std::array kOwners{
    AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}},
    AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kEngine, .Id = "engine"}},
};
inline constexpr AssetDomainInputs kDomains{.Owners = kOwners};
inline constexpr std::array kWorldRoots{kWorld};
inline constexpr std::array kMappings{
    input::MappingActivation{.Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}}},
};

inline constexpr std::string_view kEmptyScene =
    R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[],"placements":[],"overrides":[]})";

[[nodiscard]] inline std::string ReadCookFile(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    EXPECT_TRUE(stream) << path;
    return {std::istreambuf_iterator<char>{stream}, {}};
}

[[nodiscard]] inline ddc::Bytes Bytes(std::string_view text)
{
    const auto bytes = std::as_bytes(std::span{text});
    return {bytes.begin(), bytes.end()};
}

struct CookReceipt
{
    using Identity = std::tuple<CookOwner, std::optional<ProductId>, std::string, std::string>;
    std::map<Identity, std::string> MemberBytes;
    std::string Evidence;
    std::size_t Accepts{};
};

class CookWorkspace
{
public:
    explicit CookWorkspace(const fs::path& root)
        : Root(root)
        , Mounts{
              AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root / "Game/Assets", .Owner = "game"},
              AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = root / "Engine/Assets", .Owner = "engine"},
          }
    {
    }

    void Prepare() const
    {
        Write("Scenes/origin.scene", kEmptyScene);
        Write("Input/Gameplay.input", asset_tools::test::kInputDocument);
        WriteAssetFixture(Root / "Game/Project.toml", "[project]\nname = \"CookFixture\"\n");
        std::error_code error;
        fs::create_directories(Mounts.back().PhysicalRoot, error);
        ASSERT_FALSE(error);
    }

    [[nodiscard]] BuiltinCookRequest Request(std::string_view target = "Windows") const
    {
        return {
            .Scan = {.Mounts = Mounts,
                     .Analysis = {.InitialMappings = kMappings, .Target = target, .Domains = &kDomains},
                     .Cache = {.Directory = Root / "Database", .Access = AssetCacheAccess::kBuildToolWrite}},
            .Selection = {.Roots = kWorldRoots, .Mode = CookMode::kShipping},
            .Settings = {.Target = std::string(target)},
            .EngineRoot = Root / "Engine",
            .ProjectRoot = Root / "Game",
            .BuildRoot = Root / "Build",
            .Destination = Root / "Candidates",
        };
    }

    void ReverseMounts() { std::ranges::reverse(Mounts); }

    [[nodiscard]] const fs::path& Work() const { return Root; }
    [[nodiscard]] fs::path Assets() const { return Root / "Game/Assets"; }

    void Write(const fs::path& relative, std::string_view bytes) const
    {
        WriteAssetFixture(Assets() / relative, bytes);
    }

private:
    fs::path Root;
    std::array<AssetMount, 2> Mounts;
};

[[nodiscard]] inline ddc::Result<CookReport> RunCook(const BuiltinCookRequest& request, CookReceipt& receipt,
                                                     const detail::GeneratedValueEdit& edit = {})
{
    const CandidateSink accept = [&](const Candidate& candidate) -> ddc::Result<void>
    {
        ++receipt.Accepts;
        receipt.MemberBytes.clear();
        for (const auto& [owner, members] : candidate.Members())
        {
            for (const auto& member : members)
            {
                const fs::path relative(std::u8string(member.Path.begin(), member.Path.end()));
                auto bytes = ReadCookFile(candidate.OwnerDirectory(owner) / relative);
                EXPECT_EQ(ddc::HashBytes(std::as_bytes(std::span(bytes))), member.Hash);
                EXPECT_EQ(bytes.size(), member.Length);
                receipt.MemberBytes.emplace(CookReceipt::Identity{owner, member.Id, member.Path, member.Purpose},
                                            std::move(bytes));
            }
        }
        receipt.Evidence = ReadCookFile(candidate.InputManifest());
        return candidate.Verify();
    };
    return edit ? detail::CookBuiltinWithGeneratedValueEdit(request, accept, edit) : CookBuiltin(request, accept);
}

inline void ExpectParity(const CookReport& clean, const CookReceipt& cleanFiles, const CookReport& cached,
                         const CookReceipt& cachedFiles)
{
    EXPECT_EQ(clean.TaskKeys, cached.TaskKeys);
    EXPECT_EQ(clean.ChunkHashes, cached.ChunkHashes);
    EXPECT_EQ(clean.ContentHash, cached.ContentHash);
    EXPECT_EQ(clean.InputManifestHash, cached.InputManifestHash);
    EXPECT_EQ(cleanFiles.MemberBytes, cachedFiles.MemberBytes);
    EXPECT_EQ(cleanFiles.Evidence, cachedFiles.Evidence);
}

[[nodiscard]] inline std::string Explain(const ddc::Error& error)
{
    return error.Key + " " + plugin::PathToUtf8(error.Path) + " " + error.Reason;
}
} // namespace pg::build::test
