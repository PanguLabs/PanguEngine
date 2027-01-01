#pragma once

#include "SceneSourceFile.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <SceneContentTypes.h>
#include <cstdint>
#include <optional>
#include <string>

namespace pg::editor
{
// 只保存值。索引刷新、场景切换、重新合成都可能销毁开始拖动时的行和节点。
struct AssetDrag
{
    asset_tools::ProductId Product;
    asset_tools::AssetKind Kind{};
    asset_tools::AssetDomain Domain{};
    std::uint64_t Epoch{};
    std::string Key;
    std::uint64_t Session{};
    std::uint64_t Revision{};
    detail::SceneVersion Version;
    std::optional<scene::ObjectKey> Selection;
};
} // namespace pg::editor
