#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetScan.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pg::editor
{
namespace detail
{
// 仅作者路径保护使用，网格构建的输入闭包仍由 AssetTools 的缓冲分析决定。
[[nodiscard]] pg::Result<std::vector<asset_tools::AuxiliaryInput>> GltfImageInputs(const asset_tools::FileRecord& file,
                                                                                   std::string_view bytes);
} // namespace detail
class EditorAssetIndex;
class SceneWorkspace;

enum class AuthorUseReason : std::uint8_t
{
    kReference,
    kPlacement,
    kDefaultResource,
    kInitialMapping,
    kImportPreset,
    kCookRule,
    kAuxiliaryInput,
};

struct AuthorUse
{
    std::string Key;
    std::string Location;
    scene::FieldKey Field{};
    bool Memory{};
    AuthorUseReason Reason{};
};

// 编辑线程查询两个视图。任何视图无法确认完整性时不可据此允许删除。
[[nodiscard]] pg::Result<std::vector<AuthorUse>> FindAuthorUses(const EditorAssetIndex& index,
                                                                const SceneWorkspace& workspace, scene::AssetId id);
} // namespace pg::editor
