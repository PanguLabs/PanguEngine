#pragma once

#include "BuiltinCookFixture.h"

#include <AssetIdentity.h>
#include <AuthorProject.h>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <system_error>

namespace pg::build::test
{
[[nodiscard]] inline std::string NewFixtureId()
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return FormatAssetId({.High = 1, .Low = static_cast<std::uint64_t>(stamp)});
}

inline void CopyFormalOrigin(const fs::path& destination, const std::string& projectId)
{
    const fs::path source{PANGU_FORMAL_ORIGIN};
    std::error_code error;
    ASSERT_TRUE(fs::create_directory(destination, error)) << destination << error.message();
    fs::copy(source / "Assets", destination / "Assets", fs::copy_options::recursive, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::copy_file(source / "AssetStage.json", destination / "AssetStage.json", error));
    // 预览工作区按项目身份持久化。每份副本使用独立身份，避免复用其他用例的批次。
    const auto author = ReadAuthorProject(source / "Project.toml", source / "AssetStage.json", "Windows");
    ASSERT_TRUE(author) << author.error().Reason;
    WriteAssetFixture(destination / "Project.toml", ReplaceFixtureValue(ReadCookFile(source / "Project.toml"),
                                                                        FormatAssetId(author->ProjectId()), projectId));
}
} // namespace pg::build::test
