#pragma once

#include "AssetAnalysis.h"
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace pg::asset_tools::detail
{
using Json = nlohmann::json;

void ReportAnalysisIssue(SourceAnalysis& result, AssetIssueCategory category, std::string_view key,
                         std::string_view location, std::string_view reason);
[[nodiscard]] std::optional<Json> ReadAnalysisJson(SourceAnalysis& result, std::string_view key, std::string_view bytes,
                                                   std::string_view rootLocation = {});
[[nodiscard]] const Json& Member(const Json& object, std::string_view field);
[[nodiscard]] std::optional<std::uint64_t> UnsignedInteger(const Json& value);
[[nodiscard]] bool ReadSourceHeader(SourceAnalysis& result, const FileRecord& file, const Json& root,
                                    std::uint32_t version);
void AnalyzeExternal(SourceAnalysis& result, const FileRecord& file, const AnalysisContext& context);
// 旧项目没有伴随文件，预演仍需遵守正式导入器的 URI 和读取边界。
void ReadGltfInputs(SourceAnalysis& result, const FileRecord& file, std::string_view bytes,
                    std::span<const FileRecord> scannedFiles);
void AnalyzeImportPreset(SourceAnalysis& result, const FileRecord& file, const Json& root,
                         const AnalysisContext& context);
} // namespace pg::asset_tools::detail
