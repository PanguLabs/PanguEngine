#pragma once

#include "RenderDefaults.h"
#include <DerivedDataCache.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace pg::asset_tools
{
enum class AssetDomain : std::uint8_t;
enum class AssetScope : std::uint8_t;
} // namespace pg::asset_tools

namespace pg::build
{
struct BuiltinCookRequest;

namespace cook_request
{
using Json = nlohmann::json;

[[nodiscard]] Json ParseRequest(std::string_view text);
[[nodiscard]] std::optional<std::string> ReadRequest(const std::filesystem::path& path);
[[nodiscard]] const Json& Field(const Json& row, std::string_view key);
[[nodiscard]] std::string_view String(const Json& row);
[[nodiscard]] std::filesystem::path Utf8Path(std::string_view value);
[[nodiscard]] std::filesystem::path Path(const Json& row, std::string_view key, const std::filesystem::path& base = {});
[[nodiscard]] bool ReadBool(const Json& row, std::string_view key, bool& output);
[[nodiscard]] std::optional<asset_tools::AssetDomain> ReadDomain(std::string_view name);
[[nodiscard]] std::optional<asset_tools::AssetScope> ReadScope(const Json& row);

// 解析对象和嵌套借用存储必须在同步接收方返回前保持有效。
using CookRequestSink = std::function<ddc::Result<void>(BuiltinCookRequest, std::optional<RenderDefaults>)>;
[[nodiscard]] ddc::Result<void> WithCookRequest(const Json& root, const std::filesystem::path& source,
                                                const CookRequestSink& accept);
} // namespace cook_request

int RunBuiltinCook(std::span<const std::string_view> args);
} // namespace pg::build
