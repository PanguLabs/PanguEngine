#include <AssetIdentity.h>

#include <charconv>
#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::asset_tools
{
namespace
{
constexpr std::size_t kIdHalfLength = 16;

[[nodiscard]] std::unexpected<AssetIssue> InvalidAssetId(std::string_view reason)
{
    return std::unexpected(AssetIssue{
        .Category = AssetIssueCategory::kInvalidIdentity,
        .Key = {},
        .Location = {},
        .RelatedIdentity = {},
        .Reason = std::string(reason),
    });
}
} // namespace

std::expected<AssetId, AssetIssue> ParseAssetId(std::string_view text)
{
    if (text.size() != kIdHalfLength * 2)
    {
        return InvalidAssetId("资产 ID 必须包含 32 个十六进制字符");
    }

    const auto* const begin = std::to_address(text.begin());
    const auto* const middle = std::to_address(text.substr(kIdHalfLength).begin());
    const auto* const end = std::to_address(text.end());
    AssetId id;
    const auto high = std::from_chars(begin, middle, id.High, 16);
    const auto low = std::from_chars(middle, end, id.Low, 16);
    if (high.ec != std::errc{} || high.ptr != middle || low.ec != std::errc{} || low.ptr != end)
    {
        return InvalidAssetId("资产 ID 含有非十六进制字符");
    }
    if (!id.IsValid())
    {
        return InvalidAssetId("资产 ID 不能为全零");
    }
    return id;
}

std::string FormatAssetId(AssetId id)
{
    return std::format("{:0{}x}{:0{}x}", id.High, kIdHalfLength, id.Low, kIdHalfLength);
}
} // namespace pg::asset_tools
