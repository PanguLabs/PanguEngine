#include "MobileInput.h"

#include <ModuleError.h>
#include <Result.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::project::test
{
namespace
{
namespace fs = std::filesystem;
constexpr std::string_view kIndex = "Input/index.json";
constexpr std::string_view kOriginRecipe = "Input/00000000000000000000000000003000.input.recipe";
constexpr std::string_view kInactiveRecipe = "Input/02000000000000000000000000000000.input.recipe";

std::string ReadText(const fs::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>{stream}, {}};
}

struct PackageRead
{
    fs::path Root;
    std::vector<std::string> Reads;
    std::string Diagnostic;
    std::string_view Missing;
    std::string_view Truncated;
    std::string_view Corrupted;
    bool WrongPath{};
};

Result<std::vector<std::byte>> Read(PackageRead& package, std::string_view member)
{
    package.Reads.emplace_back(member);
    auto data = ReadText(package.Root / member);
    if (data.empty() || member == package.Missing)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    if (member == package.Truncated)
    {
        data.resize(data.size() / 2);
    }
    if (member == kIndex && package.WrongPath)
    {
        const auto path = data.find(kOriginRecipe);
        EXPECT_NE(path, std::string::npos);
        if (path != std::string::npos)
        {
            data.replace(path, kOriginRecipe.size(), "../escape.input.recipe");
        }
    }
    std::vector<std::byte> bytes;
    bytes.reserve(data.size());
    std::ranges::transform(data, std::back_inserter(bytes), [](char value) { return static_cast<std::byte>(value); });
    if (member == package.Corrupted)
    {
        bytes.front() ^= std::byte{1};
    }
    return bytes;
}

auto Load(PackageRead& package, std::string_view settings)
{
    return ReadMobileInput(
        settings, [&](std::string_view member) { return Read(package, member); }, package.Diagnostic);
}

TEST(MobileInput, EmptyManifestNeverReads)
{
    PackageRead package;
    const auto bundle = Load(package, "{}");
    ASSERT_TRUE(bundle);
    EXPECT_TRUE(bundle->Mappings.empty());
    EXPECT_TRUE(package.Reads.empty());
}

#ifdef PG_MOBILE_RECIPES
auto LoadOrigin(PackageRead& package)
{
    package.Root = PG_MOBILE_RECIPES;
    return Load(package, ReadText(package.Root / "OriginGame.json"));
}

TEST(MobileInput, OriginRegistersGameplay)
{
    PackageRead package;
    const auto bundle = LoadOrigin(package);
    ASSERT_TRUE(bundle) << package.Diagnostic;
    ASSERT_EQ(bundle->InitialMappings.size(), 1U);
    EXPECT_EQ(bundle->InitialMappings.front().Priority, 0);
    ASSERT_EQ(package.Reads.size(), 2U);
    EXPECT_EQ(package.Reads.front(), "Input/index.json");
    EXPECT_EQ(package.Reads.back(), "Input/00000000000000000000000000003000.input.recipe");
    EXPECT_EQ(bundle->Mappings.size(), 1U);
}

TEST(MobileInput, InvalidPathNeverReachesReader)
{
    PackageRead package;
    package.WrongPath = true;
    EXPECT_FALSE(LoadOrigin(package));
    EXPECT_EQ(package.Reads, (std::vector<std::string>{std::string{kIndex}}));
    EXPECT_TRUE(package.Diagnostic.contains(kIndex));
}

TEST(MobileInput, MissingMemberFailsStartup)
{
    PackageRead package;
    package.Missing = kOriginRecipe;
    EXPECT_FALSE(LoadOrigin(package));
    EXPECT_TRUE(package.Diagnostic.contains(kOriginRecipe));
}

TEST(MobileInput, TruncatedIndexFailsStartup)
{
    PackageRead package;
    package.Truncated = kIndex;
    EXPECT_FALSE(LoadOrigin(package));
    EXPECT_TRUE(package.Diagnostic.contains(kIndex));
}

TEST(MobileInput, IncorrectDigestFailsStartup)
{
    PackageRead package;
    package.Corrupted = kOriginRecipe;
    EXPECT_FALSE(LoadOrigin(package));
    EXPECT_TRUE(package.Diagnostic.contains(kOriginRecipe));
    EXPECT_TRUE(package.Diagnostic.contains("digest"));
}
#endif

TEST(MobileInput, CorruptInactiveMemberFailsStartup)
{
    constexpr std::string_view kSettings = R"({
        "assets": {"inputMappings": [
            {"id": "02000000000000000000000000000000", "path": "overlay.input.json"},
            {"id": "01000000000000000000000000000000", "path": "game.input.json"}
        ]},
        "input": {"initialMappings": [{"id": "01000000000000000000000000000000", "priority": 0}]}
    })";
    PackageRead intact;
    intact.Root = PG_MOBILE_PARITY_ASSETS;
    const auto bundle = Load(intact, kSettings);
    ASSERT_TRUE(bundle) << intact.Diagnostic;
    ASSERT_EQ(bundle->Mappings.size(), 2U);
    ASSERT_EQ(bundle->InitialMappings.size(), 1U);

    PackageRead package;
    package.Root = PG_MOBILE_PARITY_ASSETS;
    package.Corrupted = kInactiveRecipe;
    const auto corrupt = Load(package, kSettings);
    EXPECT_FALSE(corrupt);
    EXPECT_FALSE(package.Diagnostic.empty());
    EXPECT_TRUE(package.Diagnostic.contains(kInactiveRecipe));
    ASSERT_GE(package.Reads.size(), 2U);
    EXPECT_EQ(package.Reads.front(), kIndex);
    EXPECT_EQ(package.Reads.back(), kInactiveRecipe);
}

TEST(MobileInput, PartialReadsFillTheEntireMember)
{
    std::array<std::byte, 3> bytes{};
    int reads{};
    const auto status = ReadMobileInputBytes(bytes,
                                             [&](std::span<std::byte> remaining)
                                             {
                                                 ++reads;
                                                 remaining.front() = static_cast<std::byte>(reads);
                                                 return 1;
                                             });
    ASSERT_TRUE(status);
    EXPECT_EQ(reads, 3);
    EXPECT_EQ(bytes, (std::array{std::byte{1}, std::byte{2}, std::byte{3}}));
}

TEST(MobileInput, PrematureEndOfMemberFails)
{
    std::array<std::byte, 3> bytes{};
    int reads{};
    const auto status = ReadMobileInputBytes(bytes, [&](std::span<std::byte>) { return reads++ == 0 ? 1 : 0; });
    EXPECT_FALSE(status);
    EXPECT_EQ(reads, 2);
}
} // namespace
} // namespace pg::project::test
