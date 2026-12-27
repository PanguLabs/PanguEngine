#pragma once

#include "TestWorkspace.h"
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::asset_tools::test
{
namespace fs = std::filesystem;

class AssetWorkspace : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto work = fs::current_path(error);
        ASSERT_FALSE(error) << error.message();
        const auto workspace = pg::test::CreateTestWorkspace(work, "SourceTree");
        ASSERT_TRUE(workspace);
        Root = *workspace;
        fs::remove_all(Root, error);
        ASSERT_FALSE(error) << error.message();
        fs::create_directory(Root, error);
        ASSERT_FALSE(error) << error.message();
    }

    [[nodiscard]] const fs::path& WorkspaceRoot() const { return Root; }

private:
    fs::path Root;
};

inline void WriteAssetFixture(const fs::path& path, std::string_view bytes)
{
    std::error_code error;
    if (!path.parent_path().empty())
    {
        fs::create_directories(path.parent_path(), error);
        ASSERT_FALSE(error) << error.message();
    }
    std::ofstream stream(path, std::ios::binary);
    ASSERT_TRUE(stream);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    ASSERT_TRUE(stream);
}

using AssetTree = std::map<fs::path, std::optional<std::string>>;

inline void CaptureAssetTree(const fs::path& root, AssetTree& tree)
{
    tree.clear();
    std::error_code error;
    for (fs::recursive_directory_iterator it(root, error), end; it != end && !error; it.increment(error))
    {
        const auto relative = it->path().lexically_relative(root);
        if (it->is_regular_file(error))
        {
            const std::ifstream stream(it->path(), std::ios::binary);
            ASSERT_TRUE(stream);
            std::ostringstream bytes;
            bytes << stream.rdbuf();
            ASSERT_FALSE(stream.bad());
            tree.emplace(relative, bytes.str());
        }
        else if (it->is_directory(error))
        {
            tree.emplace(relative, std::nullopt);
        }
        ASSERT_FALSE(error) << error.message();
    }
    ASSERT_FALSE(error) << error.message();
}
} // namespace pg::asset_tools::test
