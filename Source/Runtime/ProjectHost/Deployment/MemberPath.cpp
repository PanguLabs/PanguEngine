#include "MemberPath.h"

#include "Catalog.h"

#include <AssetNameFolding.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <iterator>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::deployment
{
namespace
{
[[nodiscard]] std::unexpected<DeploymentError> PathError(DeploymentErrorCode code, std::string_view name)
{
    return std::unexpected(DeploymentError{.Code = code, .Field = "name", .Member = std::string{name}});
}

[[nodiscard]] bool IsPathPrefix(std::string_view prefix, std::string_view path)
{
    return path.size() > prefix.size() && path.starts_with(prefix) && path.at(prefix.size()) == '/';
}

struct MemberSpelling
{
    std::string Key;
    std::string_view Name;
};

[[nodiscard]] bool Collide(const MemberSpelling& first, const MemberSpelling& second)
{
    if (first.Key == second.Key || (second.Key.starts_with(first.Key) && second.Key.at(first.Key.size()) == '\0'))
    {
        return true;
    }
    // 相邻规范键共享的目录，每一段也必须使用同一种原始拼写。
    const auto commonEnd = std::ranges::mismatch(first.Key, second.Key).in1;
    const auto common = std::string_view(first.Key).substr(0, static_cast<std::size_t>(commonEnd - first.Key.begin()));
    const auto lastDirectory = common.rfind('\0');
    if (lastDirectory == std::string_view::npos)
    {
        return false;
    }
    const auto directories = std::ranges::count(common.substr(0, lastDirectory + 1), '\0');
    return !std::ranges::equal(first.Name | std::views::split('/') | std::views::take(directories),
                               second.Name | std::views::split('/') | std::views::take(directories),
                               [](const auto& left, const auto& right) { return std::ranges::equal(left, right); });
}
} // namespace

Checked<std::string> MemberKey(std::string_view name)
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kStringBytes, name.size(), "name"); !bounded)
    {
        return std::unexpected(bounded.error());
    }
    if (name.empty() || name.starts_with('/') || name.ends_with('/') || name.contains("//") || name.contains('\\') ||
        name.contains('\0') || !asset::detail::IsValidUtf8(name))
    {
        return PathError(DeploymentErrorCode::kPath, name);
    }
    const std::filesystem::path path{std::u8string{name.begin(), name.end()}};
    if (path.has_root_path() || !std::ranges::all_of(path, asset::detail::IsPortableAssetComponent) ||
        !asset::IsCMakeFileListPath(path))
    {
        return PathError(DeploymentErrorCode::kPath, name);
    }
    const auto folded = asset::detail::FoldAssetName(path.generic_u32string());
    const auto spelling = std::filesystem::path{folded}.generic_u8string();
    std::string key{spelling.begin(), spelling.end()};
    constexpr std::string_view kFoldedCatalogName = "catalog.json";
    if (std::string_view{key}.substr(0, key.find('/')) == kFoldedCatalogName)
    {
        return PathError(DeploymentErrorCode::kPath, name);
    }
    return key;
}

Checked<void> ValidateMemberPaths(std::span<const std::string_view> names)
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, names.size(), "members"); !bounded)
    {
        return bounded;
    }
    std::vector<MemberSpelling> spellings;
    for (const auto name : names)
    {
        auto key = MemberKey(name);
        if (!key)
        {
            return std::unexpected(key.error());
        }
        constexpr std::string_view kFoldedInputIndex = "input/index.json";
        if ((*key == kFoldedInputIndex && name != kInputIndexName) || IsPathPrefix(kFoldedInputIndex, *key) ||
            IsPathPrefix(*key, kFoldedInputIndex))
        {
            return PathError(DeploymentErrorCode::kPath, name);
        }
        // 路径分隔符排在所有合法段字符之前，保证前缀文件与其目录相邻。
        std::ranges::replace(*key, '/', '\0');
        spellings.push_back({.Key = std::move(*key), .Name = name});
    }
    std::ranges::sort(spellings, {}, &MemberSpelling::Key);
    const auto conflict = std::ranges::adjacent_find(spellings, Collide);
    if (conflict != spellings.end())
    {
        return PathError(DeploymentErrorCode::kConflict, std::next(conflict)->Name);
    }
    return {};
}
} // namespace pg::deployment
