#include "AssetCaseFolding.h"
#include "AssetUnicodeNormalization.h"
#include <AssetPath.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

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

[[nodiscard]] unsigned int CombiningClass(char32_t codepoint)
{
    const auto range = std::ranges::lower_bound(kAssetCombiningClasses, codepoint, {}, &AssetCombiningClass::Last);
    return range != kAssetCombiningClasses.end() && range->First <= codepoint ? range->Class : 0;
}

void AppendCanonicalCharacter(std::u32string& output, char32_t codepoint)
{
    const auto combiningClass = CombiningClass(codepoint);
    auto position = output.end();
    while (combiningClass != 0 && position != output.begin() && CombiningClass(*(position - 1)) > combiningClass)
    {
        --position;
    }
    output.insert(position, codepoint);
}

void AppendDecomposed(std::u32string& output, char32_t codepoint)
{
    constexpr char32_t kHangulBase = 0xAC00;
    constexpr char32_t kLeadingBase = 0x1100;
    constexpr char32_t kVowelBase = 0x1161;
    constexpr char32_t kTrailingBase = 0x11A7;
    constexpr char32_t kVowelCount = 21;
    constexpr char32_t kTrailingCount = 28;
    constexpr char32_t kLeadingStride = kVowelCount * kTrailingCount;
    constexpr char32_t kSyllableCount = 19 * kLeadingStride;
    if (codepoint >= kHangulBase && codepoint < kHangulBase + kSyllableCount)
    {
        const auto index = codepoint - kHangulBase;
        output.push_back(kLeadingBase + (index / kLeadingStride));
        output.push_back(kVowelBase + ((index / kTrailingCount) % kVowelCount));
        if (const auto trailing = index % kTrailingCount; trailing != 0)
        {
            output.push_back(kTrailingBase + trailing);
        }
        return;
    }
    const auto mapping = std::ranges::lower_bound(kAssetDecompositions, codepoint, {}, &AssetDecomposition::Codepoint);
    if (mapping != kAssetDecompositions.end() && mapping->Codepoint == codepoint)
    {
        for (const auto character : mapping->Mapping)
        {
            AppendCanonicalCharacter(output, character);
        }
        return;
    }
    AppendCanonicalCharacter(output, codepoint);
}

[[nodiscard]] std::u32string DecomposeAssetName(std::u32string_view name)
{
    std::u32string decomposed;
    decomposed.reserve(name.size());
    for (const auto codepoint : name)
    {
        AppendDecomposed(decomposed, codepoint);
    }
    return decomposed;
}

} // namespace

std::u32string FoldAssetCase(std::u32string key)
{
    for (auto& codepoint : key)
    {
        const auto range = std::ranges::lower_bound(kAssetCaseFoldRanges, codepoint, {}, &AssetCaseFoldRange::Last);
        if (range != kAssetCaseFoldRanges.end() && range->First <= codepoint &&
            (codepoint - range->First) % range->Stride == 0)
        {
            codepoint = static_cast<char32_t>(static_cast<std::int32_t>(codepoint) + range->Delta);
        }
    }
    return key;
}

std::u32string FoldAssetPath(const std::filesystem::path& path)
{
    // 部署键需要兼顾大小写和规范等价，JSON 仍保留原始拼写。
    return DecomposeAssetName(FoldAssetCase(DecomposeAssetName(path.generic_u32string())));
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
