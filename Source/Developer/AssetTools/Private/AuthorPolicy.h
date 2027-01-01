#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetIdentity.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <filesystem>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string_view>
#include <vector>

namespace pg::asset_tools::author
{
using Json = nlohmann::json;

[[nodiscard]] Json ParseRequest(std::string_view text);
[[nodiscard]] const Json& Field(const Json& row, std::string_view key);
[[nodiscard]] std::string_view String(const Json& row);
[[nodiscard]] std::filesystem::path Utf8Path(std::string_view value);
[[nodiscard]] std::filesystem::path Path(const Json& row, std::string_view key, const std::filesystem::path& base);
[[nodiscard]] bool ReadBool(const Json& row, std::string_view key, bool& output);
[[nodiscard]] std::optional<AssetDomain> ReadDomain(std::string_view name);
[[nodiscard]] std::optional<AssetScope> ReadScope(const Json& row);
[[nodiscard]] Result<FileRecord> CaptureFile(const std::filesystem::path& path, std::string_view prefix);
[[nodiscard]] Result<AssetId> ReadManifest(const FileRecord& file);
[[nodiscard]] Result<AuthorRenderDefaults> ReadRenderDefaults(const Json& policy);

struct Decoder
{
    // 独立 cook-builtin 没有项目清单，沿用其原请求的根和身份契约。
    [[nodiscard]] static Result<AuthorProject> Decode(Json document, const std::filesystem::path& base,
                                                      std::string_view target, const std::filesystem::path& projectRoot,
                                                      AssetId projectId = AssetId(),
                                                      std::vector<FileRecord> inputs = {});
};
} // namespace pg::asset_tools::author
