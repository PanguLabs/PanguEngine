#pragma once

#include <AssetAnalysisTypes.h>
#include <span>
#include <string_view>

namespace pg::asset_tools
{
inline constexpr std::string_view kCompositionResource = R"("resource")";
inline constexpr std::string_view kCompositionValue = "null";
inline constexpr std::string_view kCompositionAffine = "[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]";

[[nodiscard]] std::span<const ResourceFieldSchema> BuiltinResourceFields() noexcept;
[[nodiscard]] SourceAnalysis AnalyzeSource(const FileRecord& file, const AnalysisContext& context);
// 发布前同轮比较扫描文件与按需辅助输入，标记冲突位置并撤销受影响的产品声明。
void ValidateAnalysisInputs(std::span<const FileRecord> files, std::span<SourceAnalysis> analyses);
} // namespace pg::asset_tools
