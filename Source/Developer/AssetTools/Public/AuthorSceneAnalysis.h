#pragma once

#include <AssetAnalysisTypes.h>
#include <SceneContentTypes.h>
#include <expected>
#include <string_view>

namespace pg::asset_tools
{
// 在副本上分析原生字段。Scene 保留普通作者值，资源改用可供旧合成器识别的字符串。
// 无效字段返回作者位置。产品能否加载由后续消费者判断。
[[nodiscard]] std::expected<SourceAnalysis, scene::ContentIssue>
AnalyzeAuthorScene(scene::SceneDocument document, std::string_view key, const AnalysisContext& context);
} // namespace pg::asset_tools
