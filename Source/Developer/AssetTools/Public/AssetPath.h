#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace pg::asset_tools
{
// 短名规则使用原始字符边界，逻辑键另做 Unicode 规范分解。
[[nodiscard]] std::u32string FoldAssetCase(std::u32string key);
[[nodiscard]] std::u32string FoldAssetPath(const std::filesystem::path& path);

[[nodiscard]] std::string AssetPathUtf8(const std::filesystem::path& path);
[[nodiscard]] std::optional<std::string> TryAssetPathUtf8(const std::filesystem::path& path);
[[nodiscard]] bool HasPortableAssetPath(const std::filesystem::path& path);

} // namespace pg::asset_tools
