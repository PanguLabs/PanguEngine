#pragma once

#include "AssetWorkspace.h"
#include "BuiltinCookFixture.h"

#include <filesystem>
#include <gtest/gtest.h>
#include <system_error>

namespace pg::build::test
{
class StageFixture : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto directory = pg::test::CreateTestWorkspace(cwd, "Stage");
        ASSERT_TRUE(directory);
        Root = *directory;
    }

    [[nodiscard]] const fs::path& TestRoot() const { return Root; }

private:
    fs::path Root;
};

[[nodiscard]] inline BuiltinCookRequest StageRequest(const CookWorkspace& workspace)
{
    auto request = workspace.Request();
    request.Destination = workspace.Work() / "Install";
    request.ScratchRoot = request.BuildRoot / "Stage";
    return request;
}
} // namespace pg::build::test
