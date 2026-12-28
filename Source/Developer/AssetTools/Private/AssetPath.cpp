#include <AssetNameFolding.h>
#include <AssetPath.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace pg::asset_tools
{
namespace
{
namespace fs = std::filesystem;

[[nodiscard]] bool HasValidEncoding(const fs::path& path)
{
#ifdef _WIN32
    auto codepoints = std::wstring_view(path.native());
    while (!codepoints.empty())
    {
        const auto first = codepoints.front();
        codepoints.remove_prefix(1);
        if (first >= 0xd800 && first <= 0xdbff)
        {
            if (codepoints.empty() || codepoints.front() < 0xdc00 || codepoints.front() > 0xdfff)
            {
                return false;
            }
            codepoints.remove_prefix(1);
        }
        else if (first >= 0xdc00 && first <= 0xdfff)
        {
            return false;
        }
    }
    return true;
#else
    return asset::detail::IsValidUtf8(path.native());
#endif
}

} // namespace

std::u32string FoldAssetCase(std::u32string key) { return asset::detail::FoldAssetCase(std::move(key)); }

std::u32string FoldAssetPath(const std::filesystem::path& path)
{
    return asset::detail::FoldAssetName(path.generic_u32string());
}

std::string AssetPathUtf8(const fs::path& path)
{
    const auto encoded = path.generic_u8string();
    return {encoded.begin(), encoded.end()};
}

std::optional<std::string> TryAssetPathUtf8(const fs::path& path)
{
    return HasValidEncoding(path) ? std::optional(AssetPathUtf8(path)) : std::nullopt;
}

bool HasPortableAssetPath(const fs::path& path)
{
    if (path.empty() || path.has_root_path())
    {
        return false;
    }
    const auto spelling = TryAssetPathUtf8(path);
    return spelling && !spelling->contains('\\') && !spelling->contains('\0') &&
           std::ranges::all_of(path, [](const auto& component)
                               { return component == "." || asset::detail::IsPortableAssetComponent(component); }) &&
           asset::IsCMakeFileListPath(path);
}

} // namespace pg::asset_tools
