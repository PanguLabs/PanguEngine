#pragma once

#include "Detail/AssetCaseFolding.h"
#include "Detail/AssetUnicodeNormalization.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace pg::asset::detail
{
[[nodiscard]] inline unsigned int CombiningClass(char32_t codepoint)
{
    const auto range = std::ranges::lower_bound(kAssetCombiningClasses, codepoint, {}, &AssetCombiningClass::Last);
    return range != kAssetCombiningClasses.end() && range->First <= codepoint ? range->Class : 0;
}

inline void AppendCanonicalCharacter(std::u32string& output, char32_t codepoint)
{
    const auto combiningClass = CombiningClass(codepoint);
    auto position = output.end();
    while (combiningClass != 0 && position != output.begin() && CombiningClass(*(position - 1)) > combiningClass)
    {
        --position;
    }
    output.insert(position, codepoint);
}

inline void AppendDecomposed(std::u32string& output, char32_t codepoint)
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

[[nodiscard]] inline std::u32string DecomposeAssetName(std::u32string_view name)
{
    std::u32string decomposed;
    decomposed.reserve(name.size());
    for (const auto codepoint : name)
    {
        AppendDecomposed(decomposed, codepoint);
    }
    return decomposed;
}

[[nodiscard]] inline std::u32string FoldAssetCase(std::u32string key)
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

[[nodiscard]] inline std::u32string FoldAssetName(std::u32string_view name)
{
    // 部署键需要兼顾大小写和规范等价，JSON 仍保留原始拼写。
    return DecomposeAssetName(FoldAssetCase(DecomposeAssetName(name)));
}

} // namespace pg::asset::detail
