#include "DerivedDataKey.h"

#include "DirectoryLink.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <span>
#include <string_view>
#include <system_error>

namespace pg::ddc
{
namespace
{
namespace fs = std::filesystem;

ContentHash HashText(std::string_view text) { return HashBytes(std::as_bytes(std::span{text})); }

TEST(DerivedDataKey, Workspaces)
{
    std::error_code error;
    const auto workspace = fs::current_path(error);
    ASSERT_FALSE(error) << error.message();
    const auto engine = workspace / "Engine";
    const auto project = workspace / "Project";
    const auto alternate = workspace / "SecondCheckout";
    const auto alias = workspace / "ProjectAlias";
    for (const auto& directory : {engine, project, alternate})
    {
        fs::create_directory(directory, error);
        ASSERT_FALSE(error) << error.message();
    }
    fs::remove(alias, error);
    ASSERT_FALSE(error) << error.message();
    error = pg::test::CreateDirectoryLink(project, alias);
    ASSERT_FALSE(error) << error.message();

    const auto buildRoot = workspace / "NativeBuild";
    const auto engineA = ResolveDomain({.Type = DomainType::kEngine, .BuildRoot = buildRoot, .Checkout = engine});
    const auto engineB =
        ResolveDomain({.Type = DomainType::kEngine, .BuildRoot = buildRoot, .Checkout = project / ".." / "Engine"});
    const auto projectA =
        ResolveDomain({.Type = DomainType::kNativeProject, .BuildRoot = buildRoot, .Checkout = project});
    const auto secondCheckout =
        ResolveDomain({.Type = DomainType::kNativeProject, .BuildRoot = buildRoot, .Checkout = alternate});
    const auto sameRootAlias =
        ResolveDomain({.Type = DomainType::kNativeProject, .BuildRoot = buildRoot, .Checkout = alias});

    ASSERT_TRUE(engineA);
    ASSERT_TRUE(engineB);
    ASSERT_TRUE(projectA);
    ASSERT_TRUE(secondCheckout);
    ASSERT_TRUE(sameRootAlias);
    EXPECT_EQ(engineA->Directory, engineB->Directory);
    EXPECT_NE(engineA->Directory, projectA->Directory);
    EXPECT_NE(projectA->Directory, secondCheckout->Directory);
    EXPECT_EQ(projectA->Directory, sameRootAlias->Directory);
    EXPECT_EQ(projectA->Root, sameRootAlias->Root);
    fs::create_directories(projectA->Directory, error);
    ASSERT_FALSE(error) << error.message();
    const auto existing =
        ResolveDomain({.Type = DomainType::kNativeProject, .BuildRoot = buildRoot, .Checkout = alias});
    ASSERT_TRUE(existing);
    EXPECT_EQ(existing->Directory, projectA->Directory);
}

TEST(DerivedDataKey, RejectsEscapingDirectoryLink)
{
    std::error_code error;
    const auto workspace = fs::current_path(error);
    ASSERT_FALSE(error) << error.message();
    const auto buildRoot = workspace / "NativeBuild";
    fs::create_directory(buildRoot, error);
    ASSERT_FALSE(error) << error.message();
    const auto layoutRoot = workspace / "Layout";
    const auto original = ResolveDomain({.Type = DomainType::kEngine, .BuildRoot = layoutRoot, .Checkout = workspace});
    ASSERT_TRUE(original);
    const auto link = buildRoot / original->Directory.lexically_relative(layoutRoot);
    fs::create_directories(link.parent_path(), error);
    ASSERT_FALSE(error) << error.message();
    const auto outside = workspace / "Outside";
    fs::create_directory(outside, error);
    ASSERT_FALSE(error) << error.message();
    fs::remove(link, error);
    ASSERT_FALSE(error) << error.message();
    error = pg::test::CreateDirectoryLink(outside, link);
    ASSERT_FALSE(error) << error.message();
    const auto escaped = ResolveDomain({.Type = DomainType::kEngine, .BuildRoot = buildRoot, .Checkout = workspace});
    ASSERT_FALSE(escaped);
    EXPECT_EQ(escaped.error().Stage, ErrorStage::kResolveDomain);
    EXPECT_EQ(escaped.error().Path, link);
}

TEST(DerivedDataKey, Canonical)
{
    const KeyInputs shaderInputs{
        .Generator = "Shader",
        .AlgorithmVersion = 7,
        .Parameters = {{.Name = "entry", .Value = "Vertex"}, {.Name = "optimization", .Value = "size"}},
        .Inputs = {{.Name = "source", .Hash = HashText("shader")}, {.Name = "include", .Hash = HashText("header")}},
        .TargetParameters = {{.Name = "backend", .Value = "SPIR-V"}, {.Name = "stage", .Value = "vertex"}},
        .Values =
            {
                {.Name = "bytecode", .Format = "SPIR-V", .Version = 1},
                {.Name = "reflection", .Format = "JSON", .Version = 2},
            },
    };
    const auto shader = MakeBuildKey(shaderInputs);
    ASSERT_TRUE(shader);
    EXPECT_EQ(shader->ToHex(), "fc5bd2c2c27aa8d0da08f15557023b33125886186d860d2d03452b17025fa6df");

    auto changed = shaderInputs;
    std::ranges::reverse(changed.Parameters);
    std::ranges::reverse(changed.Inputs);
    std::ranges::reverse(changed.TargetParameters);
    const auto reordered = MakeBuildKey(changed);
    ASSERT_TRUE(reordered);
    EXPECT_EQ(*shader, *reordered);

    const auto expectDifferent = [&](const KeyInputs& variant)
    {
        const auto result = MakeBuildKey(variant);
        ASSERT_TRUE(result);
        EXPECT_NE(*shader, *result);
    };
    changed = shaderInputs;
    ++changed.AlgorithmVersion;
    expectDifferent(changed);
    changed = shaderInputs;
    ++changed.KeyFormatVersion;
    expectDifferent(changed);
    changed = shaderInputs;
    std::ranges::reverse(changed.Values);
    expectDifferent(changed);
    changed = shaderInputs;
    changed.TargetParameters.front().Value = "DXIL";
    expectDifferent(changed);
    changed = shaderInputs;
    changed.Inputs.front().Hash = HashText("modified");
    expectDifferent(changed);
    changed = shaderInputs;
    ++changed.Values.front().Version;
    expectDifferent(changed);

    KeyInputs textureInputs{
        .Generator = "Texture",
        .AlgorithmVersion = 1,
        .Parameters = {{.Name = "ab", .Value = "c"}},
        .Inputs = {{.Name = "pixels", .Hash = HashText("pixels")}},
        .TargetParameters = {{.Name = "compression", .Value = "BC7"}},
        .Values = {{.Name = "texture", .Format = "DDS", .Version = 1}},
    };
    const auto splitAbC = MakeBuildKey(textureInputs);
    textureInputs.Parameters = {{.Name = "a", .Value = "bc"}};
    const auto splitABc = MakeBuildKey(textureInputs);
    ASSERT_TRUE(splitAbC);
    ASSERT_TRUE(splitABc);
    EXPECT_NE(*splitAbC, *splitABc);
}

TEST(DerivedDataKey, RejectsDuplicateNames)
{
    const auto inputs = KeyInputs{
        .Generator = "Shader",
        .AlgorithmVersion = 1,
        .Values = {{.Name = "bytecode", .Format = "SPIR-V", .Version = 1}},
    };
    auto invalid = inputs;
    invalid.Parameters = {{.Name = "entry", .Value = "Vertex"}, {.Name = "entry", .Value = "Pixel"}};
    EXPECT_FALSE(MakeBuildKey(invalid));
    invalid = inputs;
    invalid.Inputs = {{.Name = "source", .Hash = HashText("a")}, {.Name = "source", .Hash = HashText("b")}};
    EXPECT_FALSE(MakeBuildKey(invalid));
    invalid = inputs;
    invalid.TargetParameters = {{.Name = "stage", .Value = "vertex"}, {.Name = "stage", .Value = "pixel"}};
    EXPECT_FALSE(MakeBuildKey(invalid));
    invalid = inputs;
    invalid.Values.push_back({.Name = "bytecode", .Format = "SPIR-V", .Version = 2});
    const auto result = MakeBuildKey(invalid);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().Stage, ErrorStage::kMakeBuildKey);
    EXPECT_EQ(result.error().Key, "bytecode");
}

TEST(DerivedDataKey, Sha256Vectors)
{
    EXPECT_EQ(HashBytes({}).ToHex(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(HashText("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq").ToHex(),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT_EQ(HashText("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
                       "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu")
                  .ToHex(),
              "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    EXPECT_EQ(HashText(std::string_view{"a\0b", 3}).ToHex(),
              "59b271ae1bbcb1d31d41929817f4b16fb439eb4f31520b5ad1d5ce98920a7138");
}
} // namespace
} // namespace pg::ddc
