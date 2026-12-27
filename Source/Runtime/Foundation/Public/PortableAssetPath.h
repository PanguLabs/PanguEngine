#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pg::asset
{
namespace detail
{
[[nodiscard]] inline bool IsContinuationByte(unsigned char byte) { return byte >= 0x80 && byte <= 0xbf; }

[[nodiscard]] inline bool IsValidUtf8(std::string_view text)
{
    while (!text.empty())
    {
        const auto lead = static_cast<unsigned char>(text.front());
        text.remove_prefix(1);
        if (lead < 0x80)
        {
            continue;
        }
        if (lead < 0xc2 || lead > 0xf4)
        {
            return false;
        }
        std::size_t remaining = lead < 0xe0 ? 1 : 2;
        if (lead >= 0xf0)
        {
            remaining = 3;
        }
        if (text.size() < remaining || !std::ranges::all_of(text.substr(0, remaining), IsContinuationByte))
        {
            return false;
        }
        const auto second = static_cast<unsigned char>(text.front());
        // 排除过长编码、代理码点和 U+10FFFF 以上的值。
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) || (lead == 0xf0 && second < 0x90) ||
            (lead == 0xf4 && second > 0x8f))
        {
            return false;
        }
        text.remove_prefix(remaining);
    }
    return true;
}

[[nodiscard]] inline std::string FoldName(std::string value)
{
    std::ranges::transform(
        value, value.begin(),
        [](char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + ('a' - 'A')) : letter; });
    return value;
}

[[nodiscard]] inline bool IsReservedDeviceName(std::string_view value)
{
    // 即使在区分大小写的文件系统上，也排除 Windows 设备名。
    const auto folded = FoldName(std::string(value));
    constexpr auto kReserved = std::to_array<std::string_view>({
        "con",  "prn",  "aux",  "nul",  "conin$", "conout$", "com1", "com2", "com3", "com4",
        "com5", "com6", "com7", "com8", "com9",   "lpt1",    "lpt2", "lpt3", "lpt4", "lpt5",
        "lpt6", "lpt7", "lpt8", "lpt9", "com¹",   "com²",    "com³", "lpt¹", "lpt²", "lpt³",
    });
    return std::ranges::contains(kReserved, folded);
}

[[nodiscard]] inline bool IsPortableAssetComponent(const std::filesystem::path& component)
{
    const auto encoded = component.u8string();
    const std::string name(encoded.begin(), encoded.end());
    auto stem = std::string_view(name).substr(0, name.find('.'));
    if (const auto end = stem.find_last_not_of(' '); end != std::string_view::npos)
    {
        stem = stem.substr(0, end + 1);
    }
    // 即使在 POSIX 宿主上，也按 Windows 路径组件规则验证部署键。
    return !name.empty() && !name.ends_with('.') && !name.ends_with(' ') &&
           name.find_first_of("<>:\"|?*") == std::string::npos &&
           std::ranges::none_of(name, [](unsigned char value) { return value < ' '; }) && !IsReservedDeviceName(stem);
}

} // namespace detail

enum class AssetPathError : std::uint8_t
{
    kNotPortable,
    kCMakeList,
    kExtension,
};

inline constexpr std::size_t kForgeHostBufferPathBytes = 512;

[[nodiscard]] inline bool IsForgeHostBufferPath(const std::filesystem::path& path)
{
    return path.generic_u8string().size() < kForgeHostBufferPathBytes;
}

// glTF 的外部缓冲路径先按 URI 解码，再交给宿主的路径边界检查。
[[nodiscard]] inline std::optional<std::string> DecodeGltfExternalUri(std::string_view uri)
{
    const auto hex = [](char digit)
    {
        constexpr std::string_view kDigits = "0123456789abcdefABCDEF";
        const auto pos = kDigits.find(digit);
        if (pos == std::string_view::npos)
        {
            return -1;
        }
        return static_cast<int>(pos >= 16 ? pos - 6 : pos);
    };
    std::string path;
    path.reserve(uri.size());
    while (!uri.empty())
    {
        char value = uri.front();
        uri.remove_prefix(1);
        if (value == '%')
        {
            if (uri.size() < 2)
            {
                return std::nullopt;
            }
            const int high = hex(uri.front());
            const int low = hex(uri.at(1));
            if (high < 0 || low < 0)
            {
                return std::nullopt;
            }
            value = static_cast<char>((high * 16) + low);
            uri.remove_prefix(2);
        }
        if (value == '\0')
        {
            return std::nullopt;
        }
        path.push_back(value == '\\' ? '/' : value);
    }
    return path;
}

[[nodiscard]] inline bool IsCMakeFileListPath(const std::filesystem::path& path)
{
    return std::ranges::all_of(path,
                               [](const auto& component)
                               {
                                   const auto text = component.u8string();
                                   return text.find_first_of(u8";\r\n") == std::u8string::npos &&
                                          std::ranges::count(text, u8'[') == std::ranges::count(text, u8']');
                               });
}

// 仅规范化逻辑键。宿主另行检查路径所在目录及链接目标。
[[nodiscard]] inline std::expected<std::filesystem::path, AssetPathError> NormalizeAssetPath(std::string key,
                                                                                             std::string_view extension)
{
    std::ranges::replace(key, '\\', '/');
    if (!detail::IsValidUtf8(key) || key.contains('\0'))
    {
        return std::unexpected(AssetPathError::kNotPortable);
    }
    const std::filesystem::path relative{std::u8string(key.begin(), key.end())};
    if (relative.has_root_path() ||
        !std::ranges::all_of(relative,
                             [](const auto& part) { return part == "." || detail::IsPortableAssetComponent(part); }))
    {
        return std::unexpected(AssetPathError::kNotPortable);
    }
    auto normalized = relative.lexically_normal();
    // Ninja 通过 CMake 文件列表传递输入和输出路径。
    if (!IsCMakeFileListPath(normalized))
    {
        return std::unexpected(AssetPathError::kCMakeList);
    }
    const auto encoded = normalized.filename().generic_u8string();
    const std::string filename(encoded.begin(), encoded.end());
    const bool compound = extension.find('.', 1) != std::string_view::npos;
    if (compound ? filename.size() <= extension.size() || !filename.ends_with(extension)
                 : normalized.extension() != extension)
    {
        return std::unexpected(AssetPathError::kExtension);
    }
    return normalized;
}
} // namespace pg::asset
