#pragma once

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pg::build
{
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
ReadRenderAssetInputs(const std::filesystem::path& root, const std::filesystem::path& key,
                      const std::filesystem::path& stagingDirectory = {},
                      std::optional<std::span<const std::filesystem::path>> declaredBuffers = std::nullopt);
[[nodiscard]] std::expected<void, std::string> StageRenderTexture(const std::filesystem::path& source,
                                                                  const std::filesystem::path& destination,
                                                                  std::uint32_t maxSize = 0);
// 最长边达上限，另一边按比例四舍五入，最小为一个像素。
[[nodiscard]] constexpr std::pair<std::uint32_t, std::uint32_t>
RenderTextureExtent(std::uint32_t width, std::uint32_t height, std::uint32_t maxSize)
{
    const auto longest = std::max(width, height);
    if (maxSize == 0 || longest <= maxSize)
    {
        return {width, height};
    }
    const auto scale = [=](std::uint32_t edge)
    { return std::max(1U, static_cast<std::uint32_t>(((std::uint64_t{edge} * maxSize) + (longest / 2U)) / longest)); };
    return {scale(width), scale(height)};
}
} // namespace pg::build
