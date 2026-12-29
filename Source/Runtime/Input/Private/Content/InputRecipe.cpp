#include "InputRecipe.h"
#include "BindingSchema.h"
#include "MappingIdentity.h"
#include "MappingJson.h"

#include "MappingCodec.h"
#include <AssetRecipeEnvelope.h>
#include <InputMapping.h>
#include <PortableAssetPath.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <nlohmann/json.hpp>
#include <span>
#include <utility>
#include <vector>

namespace pg::input::content
{
namespace
{
using Json = nlohmann::json;

namespace cbor = deployment::recipe;
bool ConsumeScalar(cbor::Wire& wire)
{
    if (wire.empty())
    {
        return false;
    }
    const auto token = std::to_integer<unsigned>(wire.front());
    const auto type = token >> 5U;
    if (type == 3U)
    {
        return cbor::Text(wire).has_value();
    }
    if (type <= 1U)
    {
        const auto value = cbor::Argument(wire, type);
        return value && (type == 0U || *value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()));
    }
    if (type != 7U)
    {
        return false;
    }
    const auto info = token & 31U;
    wire = wire.subspan(1);
    if (info == 20U || info == 21U)
    {
        return true;
    }
    if (info < 25U || info > 27U)
    {
        return false;
    }
    const auto width = 1U << (info - 24U);
    if (width > wire.size())
    {
        return false;
    }
    wire = wire.subspan(width);
    return true;
}
} // namespace

std::expected<RecipeView, RecipeIssue> RecipeView::Inspect(std::span<const std::byte> bytes)
{
    // 根仅有五个字段，只有 bindings 能包含数组，其每项只允许一层标量字段。
    constexpr std::size_t kRootFields = 5;
    constexpr std::size_t kRequiredFields = 6;
    constexpr std::size_t kAllFields = 13;
    RecipeView result{bytes};
    if (cbor::Argument(bytes, 5) != kRootFields)
    {
        return std::unexpected(RecipeIssue{});
    }
    result.Fields = kRootFields;
    bool seenBindings{};
    for (std::size_t i = 0; i < kRootFields; ++i)
    {
        const auto key = cbor::Text(bytes);
        if (!key)
        {
            return std::unexpected(RecipeIssue{});
        }
        if (*key != "bindings")
        {
            if (!ConsumeScalar(bytes))
            {
                return std::unexpected(RecipeIssue{});
            }
            continue;
        }
        const auto count = cbor::Argument(bytes, 4);
        if (seenBindings || !count || *count > bytes.size())
        {
            return std::unexpected(RecipeIssue{});
        }
        seenBindings = true;
        result.Bindings = static_cast<std::size_t>(*count);
        for (std::size_t binding = 0; binding < result.Bindings; ++binding)
        {
            const auto fields = cbor::Argument(bytes, 5);
            if (!fields)
            {
                return std::unexpected(RecipeIssue{.Binding = binding, .Reason = "expected a binding object"});
            }
            if (*fields < kRequiredFields || *fields > kAllFields)
            {
                return std::unexpected(RecipeIssue{.Binding = binding});
            }
            for (std::size_t field = 0; field < *fields; ++field)
            {
                if (!cbor::Text(bytes) || !ConsumeScalar(bytes))
                {
                    return std::unexpected(RecipeIssue{.Binding = binding});
                }
                // 每个字段至少消费一个键和一个标量，累计数不会超过输入长度。
                ++result.Fields;
            }
        }
    }
    if (!seenBindings || !bytes.empty())
    {
        return std::unexpected(RecipeIssue{});
    }
    return result;
}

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
    const auto recipe = RecipeView::Inspect(bytes);
    if (!recipe)
    {
        const auto& issue = recipe.error();
        return std::unexpected(MakeMappingError(expected, issue.Binding, issue.Binding ? "" : "$", issue.Reason));
    }
    return DecodeRecipe(expected, *recipe);
}

std::expected<MappingContext, MappingError> DecodeRecipe(MappingId expected, const RecipeView& recipe)
{
    const auto document = Json::from_cbor(AsChars(recipe.Bytes()), true, false);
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
    if (uniqueFields != recipe.FieldCount())
    {
        return std::unexpected(MakeMappingError(expected, {}, "$", "duplicate recipe field"));
    }
    return mapping;
}
} // namespace pg::input::content
