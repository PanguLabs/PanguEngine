#include "InputRecipe.h"
#include "BindingSchema.h"
#include "MappingIdentity.h"
#include "MappingJson.h"

#include "MappingCodec.h"
#include <InputMapping.h>
#include <PortableAssetPath.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace pg::input::content
{
namespace
{
using Json = nlohmann::json;

// v1 只写定长 CBOR。先从字节验证容器长度、深度及文本边界，避免 DOM 按损坏的长度分配。
// 记录所有 map 的原始字段总数，用于识别 DOM 合并的同名键。
std::optional<std::size_t> CountRecipeFields(std::span<const std::byte> wire)
{
    std::size_t fields = 0;
    // 根对象、绑定数组、绑定对象；首项表示整个文档只能有一个值。
    std::array<std::size_t, 4> remaining{1};
    std::size_t depth = 1;
    while (depth != 0)
    {
        auto& count = remaining.at(depth - 1);
        if (count == 0)
        {
            --depth;
            continue;
        }
        --count;
        if (wire.empty())
        {
            return {};
        }
        const auto token = std::to_integer<unsigned>(wire.front());
        wire = wire.subspan(1);
        const auto type = token >> 5U;
        const auto info = token & 31U;
        if (info > 27U)
        {
            return {};
        }
        std::uint64_t argument = info;
        if (info >= 24U)
        {
            const auto width = 1U << (info - 24U);
            if (width > wire.size())
            {
                return {};
            }
            argument = 0;
            for (const auto byte : wire.first(width))
            {
                argument = (argument << 8U) | std::to_integer<unsigned>(byte);
            }
            wire = wire.subspan(width);
        }
        if (type == 3U)
        {
            if (argument > wire.size())
            {
                return {};
            }
            wire = wire.subspan(static_cast<std::size_t>(argument));
        }
        else if (type == 4U || type == 5U)
        {
            const unsigned itemsPerEntry = type == 5U ? 2U : 1U;
            if (depth == remaining.size() || argument > wire.size() / itemsPerEntry)
            {
                return {};
            }
            const auto size = static_cast<std::size_t>(argument);
            remaining.at(depth++) = size * itemsPerEntry;
            if (type == 5U)
            {
                fields += size;
            }
        }
        else
        {
            const bool integer =
                type == 0U ||
                (type == 1U && argument <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()));
            const bool booleanOrFloat = type == 7U && (info == 20U || info == 21U || info >= 25U);
            if (!integer && !booleanOrFloat)
            {
                return {};
            }
        }
    }
    return wire.empty() ? std::optional(fields) : std::nullopt;
}
} // namespace

std::expected<std::vector<std::byte>, MappingError> EncodeRecipe(const MappingContext& mapping)
{
    if (auto valid = Validate(mapping); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    Json bindings = Json::array();
    for (const auto& binding : mapping.Bindings)
    {
        if (!asset::detail::IsValidUtf8(binding.Action.Key))
        {
            return std::unexpected(MakeMappingError(mapping.Id, bindings.size(), "action", "invalid UTF-8"));
        }
        bindings.push_back(WriteBinding(binding));
    }
    const auto wire = Json::to_cbor(Json{
        {"magic", "PGINPUT"},
        {"recipeVersion", 1},
        {"id", FormatMappingId(mapping.Id)},
        {"block", mapping.Block},
        {"bindings", std::move(bindings)},
    });
    const auto bytes = std::as_bytes(std::span(wire));
    return std::vector<std::byte>(bytes.begin(), bytes.end());
}

std::expected<MappingContext, MappingError> DecodeRecipe(MappingId expected, std::span<const std::byte> bytes)
{
    const auto fields = CountRecipeFields(bytes);
    if (!fields)
    {
        return std::unexpected(MakeMappingError(expected, {}, "$", "invalid or incomplete CBOR recipe"));
    }
    const auto document = Json::from_cbor(AsChars(bytes), true, false);
    if (!document.is_object() || document.size() != 5 || !document.contains("magic") ||
        document.at("magic") != "PGINPUT")
    {
        return std::unexpected(MakeMappingError(expected, {}, "$", "expected PGINPUT recipe envelope"));
    }
    if (!document.contains("recipeVersion") || !document.at("recipeVersion").is_number_unsigned() ||
        document.at("recipeVersion") != 1)
    {
        return std::unexpected(
            MakeMappingError(expected, {}, "recipeVersion", "unsupported recipe version; recook the mapping"));
    }
    if (!document.contains("id") || document.at("id") != FormatMappingId(expected))
    {
        return std::unexpected(MakeMappingError(expected, {}, "id", "recipe identity mismatch"));
    }
    auto mapping = ReadMapping(expected, document);
    if (!mapping)
    {
        return mapping;
    }
    auto uniqueFields = document.size();
    for (std::size_t index = 0; index < mapping->Bindings.size(); ++index)
    {
        uniqueFields += document.at("bindings").at(index).size();
        if (!asset::detail::IsValidUtf8(mapping->Bindings.at(index).Action.Key))
        {
            return std::unexpected(MakeMappingError(expected, index, "action", "invalid UTF-8"));
        }
    }
    if (uniqueFields != *fields)
    {
        return std::unexpected(MakeMappingError(expected, {}, "$", "duplicate recipe field"));
    }
    return mapping;
}
} // namespace pg::input::content
