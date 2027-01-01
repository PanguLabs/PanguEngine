#include "MobileInput.h"

#include <InputAssets.h>
#include <InputMapping.h>
#include <ModuleError.h>
#include <Result.h>
#include <algorithm>
#include <array>
#include <chrono>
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
#include <system_error>
#include <vector>

namespace pg::project::test
{
namespace
{
namespace fs = std::filesystem;
constexpr std::string_view kIndex = "Input/Index.json";
constexpr std::string_view kOriginRecipe = "Input/00000000000000000000000000003000.input.recipe";
constexpr std::string_view kInactiveRecipe = "Input/02000000000000000000000000000000.input.recipe";
constexpr std::string_view kActiveRecipe = "Input/01000000000000000000000000000000.input.recipe";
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

auto Load(PackageRead& package, std::span<const input::MappingId> selected = {},
          std::span<const input::MappingActivation> initial = {})
{
    return input::LoadCookedMappings(
        selected, initial, [&](std::string_view member) { return Read(package, member); }, package.Diagnostic);
}

TEST(MobileInput, EmptyManifestNeverReads)
{
    PackageRead package;
    const auto bundle = Load(package);
    ASSERT_TRUE(bundle);
    EXPECT_TRUE(bundle->Mappings.empty());
    EXPECT_TRUE(package.Reads.empty());
}

#ifdef PG_MOBILE_RECIPES
auto LoadOrigin(PackageRead& package)
{
    package.Root = PG_MOBILE_RECIPES;
    constexpr input::MappingId kGameplay{{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}};
    constexpr std::array kSelected{kGameplay};
    constexpr std::array kInitial{input::MappingActivation{.Id = kGameplay}};
    return Load(package, kSelected, kInitial);
}

TEST(MobileInput, OriginRegistersGameplay)
{
    PackageRead package;
    const auto bundle = LoadOrigin(package);
    ASSERT_TRUE(bundle) << package.Diagnostic;
    ASSERT_EQ(bundle->InitialMappings.size(), 1U);
    EXPECT_EQ(bundle->InitialMappings.front().Priority, 0);
    ASSERT_EQ(package.Reads.size(), 2U);
    EXPECT_EQ(package.Reads.front(), "Input/Index.json");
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
    PackageRead intact;
    intact.Root = PG_MOBILE_PARITY_ASSETS;
    constexpr std::array kSelected{input::MappingId{{2}}, input::MappingId{{1}}};
    constexpr std::array kInitial{input::MappingActivation{.Id = {{1}}, .Priority = 0}};
    const auto fromStage = [&](PackageRead& package)
    {
        return input::LoadCookedMappings(
            kSelected, kInitial, [&](std::string_view member) { return Read(package, member); }, package.Diagnostic);
    };
    const auto bundle = fromStage(intact);
    ASSERT_TRUE(bundle) << intact.Diagnostic;
    ASSERT_EQ(bundle->Mappings.size(), 2U);
    ASSERT_EQ(bundle->InitialMappings.size(), 1U);

    PackageRead package;
    package.Root = PG_MOBILE_PARITY_ASSETS;
    package.Corrupted = kInactiveRecipe;
    const auto corrupt = fromStage(package);
    EXPECT_FALSE(corrupt);
    EXPECT_FALSE(package.Diagnostic.empty());
    EXPECT_TRUE(package.Diagnostic.contains(kInactiveRecipe));
    ASSERT_GE(package.Reads.size(), 2U);
    EXPECT_EQ(package.Reads.front(), kIndex);
    EXPECT_EQ(package.Reads.back(), kInactiveRecipe);
}

class BundleCopy final
{
public:
    BundleCopy() = default;
    BundleCopy(const BundleCopy&) = delete;
    BundleCopy& operator=(const BundleCopy&) = delete;
    BundleCopy(BundleCopy&&) = delete;
    BundleCopy& operator=(BundleCopy&&) = delete;
    ~BundleCopy()
    {
        if (!Directory.empty())
        {
            std::error_code error;
            fs::remove_all(Directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    void Prepare(bool copyInput = true)
    {
        const fs::path source{PG_MOBILE_PARITY_ASSETS};
        const auto* info = testing::UnitTest::GetInstance()->current_test_info();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = source.parent_path() / (std::string{info->name()} + "-" + std::to_string(stamp));
        std::error_code error;
        ASSERT_TRUE(fs::create_directory(directory, error)) << error.message();
        Directory = directory;
        Root = Directory / "CompiledAssets";
        if (copyInput)
        {
            ASSERT_TRUE(fs::create_directory(Root, error)) << error.message();
            fs::copy(source / "Input", Root / "Input", fs::copy_options::recursive, error);
            ASSERT_FALSE(error) << error.message();
        }
    }

    [[nodiscard]] Result<input::MappingBundle> Load(bool configured = true)
    {
        PackageRead package;
        package.Root = Root;
        constexpr std::array kSelected{input::MappingId{{2}}, input::MappingId{{1}}};
        constexpr std::array kInitial{input::MappingActivation{.Id = {{1}}}};
        auto bundle = configured ? test::Load(package, kSelected, kInitial) : test::Load(package);
        Diagnostic = package.Diagnostic;
        return bundle;
    }

    [[nodiscard]] const fs::path& GetRoot() const noexcept { return Root; }
    [[nodiscard]] const std::string& GetDiagnostic() const noexcept { return Diagnostic; }

private:
    fs::path Directory;
    fs::path Root;
    std::string Diagnostic;
};

TEST(MobileInput, BundleLoadsAll)
{
    BundleCopy copy;
    ASSERT_NO_FATAL_FAILURE(copy.Prepare());
    const auto bundle = copy.Load();
    ASSERT_TRUE(bundle) << copy.GetDiagnostic();
    ASSERT_EQ(bundle->Mappings.size(), 2U);
    ASSERT_EQ(bundle->InitialMappings.size(), 1U);
    EXPECT_EQ(bundle->InitialMappings.front().Priority, 0);
}

TEST(MobileInput, BundleRejectsMissingIndex)
{
    BundleCopy copy;
    ASSERT_NO_FATAL_FAILURE(copy.Prepare());
    std::error_code error;
    ASSERT_TRUE(fs::remove(copy.GetRoot() / kIndex, error)) << error.message();
    EXPECT_FALSE(copy.Load());
    EXPECT_TRUE(copy.GetDiagnostic().contains(kIndex));
}

TEST(MobileInput, BundleRejectsMissingRecipe)
{
    BundleCopy copy;
    ASSERT_NO_FATAL_FAILURE(copy.Prepare());
    std::error_code error;
    ASSERT_TRUE(fs::remove(copy.GetRoot() / kActiveRecipe, error)) << error.message();
    EXPECT_FALSE(copy.Load());
    EXPECT_TRUE(copy.GetDiagnostic().contains(kActiveRecipe));
}

TEST(MobileInput, BundleRejectsCorruptInactive)
{
    BundleCopy copy;
    ASSERT_NO_FATAL_FAILURE(copy.Prepare());
    const auto path = copy.GetRoot() / kInactiveRecipe;
    auto bytes = ReadText(path);
    ASSERT_FALSE(bytes.empty());
    const unsigned int first = static_cast<unsigned char>(bytes.front());
    bytes.front() = static_cast<char>(first ^ 1U);
    std::ofstream recipe(path, std::ios::binary);
    ASSERT_TRUE(recipe << bytes);
    recipe.close();
    ASSERT_TRUE(recipe);
    EXPECT_FALSE(copy.Load());
    EXPECT_TRUE(copy.GetDiagnostic().contains(kInactiveRecipe));
}

TEST(MobileInput, BundleWithoutMappings)
{
    BundleCopy copy;
    ASSERT_NO_FATAL_FAILURE(copy.Prepare(false));
    const auto bundle = copy.Load(false);
    ASSERT_TRUE(bundle) << copy.GetDiagnostic();
    EXPECT_TRUE(bundle->Mappings.empty());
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

TEST(MobileInput, PackageMemberChecksBoundsBeforeReading)
{
    int reads{};
    const auto read = [&](std::span<std::byte>)
    {
        ++reads;
        return 0;
    };
    EXPECT_FALSE(ReadMobilePackageMember(4, 3, read));
    EXPECT_FALSE(ReadMobilePackageMember(-1, 3, read));
    EXPECT_EQ(reads, 0);
}

TEST(MobileInput, PackageMemberReadsShortChunksAndRequiresExactEnd)
{
    int remaining{3};
    const auto read = [&](std::span<std::byte> destination)
    {
        if (remaining == 0)
        {
            return 0;
        }
        destination.front() = static_cast<std::byte>(remaining--);
        return 1;
    };
    const auto exact = ReadMobilePackageMember(3, 3, read);
    ASSERT_TRUE(exact);
    EXPECT_EQ(*exact, (std::vector{std::byte{3}, std::byte{2}, std::byte{1}}));
    remaining = 2;
    EXPECT_FALSE(ReadMobilePackageMember(3, 3, read));
    remaining = 4;
    EXPECT_FALSE(ReadMobilePackageMember(3, 3, read));
}
} // namespace
} // namespace pg::project::test
