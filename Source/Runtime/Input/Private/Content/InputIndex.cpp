#include "InputIndex.h"
#include "MappingIdentity.h"

#include <InputMapping.h>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::input::content
{
namespace
{
using Json = nlohmann::json;

std::string_view StringField(const Json& object, std::string_view name)
{
    const auto field = object.find(name);
    if (field == object.end() || !field->is_string())
    {
        return {};
    }
    return field->get_ref<const std::string&>();
}
} // namespace

std::uint64_t RecipeDigest(std::span<const std::byte> bytes) noexcept
{
    constexpr std::uint64_t kOffset = 14695981039346656037ULL;
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    auto digest = kOffset;
    for (const auto byte : bytes)
    {
        digest = (digest ^ std::to_integer<unsigned>(byte)) * kPrime;
    }
    return digest;
}

std::string RecipeMember(MappingId id) { return "Input/" + FormatMappingId(id) + ".input.recipe"; }

std::string EncodeInputIndex(const InputIndex& index)
{
    Json entries = Json::array();
    for (const auto& entry : index.Entries)
    {
        entries.push_back({
            {"id", FormatMappingId(entry.Id)},
            {"path", entry.Path},
            {"digest", std::format("{:016x}", entry.Digest)},
        });
    }
    Json initial = Json::array();
    for (const auto& activation : index.InitialMappings)
    {
        initial.push_back({{"id", FormatMappingId(activation.Id)}, {"priority", activation.Priority}});
    }
    return Json{{"version", 1}, {"entries", std::move(entries)}, {"initialMappings", std::move(initial)}}.dump(2) +
           "\n";
}

std::expected<InputIndex, std::string> DecodeInputIndex(std::string_view text)
{
    if (text.contains('\0'))
    {
        return std::unexpected("Invalid NUL in input index");
    }
    // DOM 会折叠重复字段；按 v1 的固定结构核对原始字段总数。
    std::size_t keys = 0;
    const auto countKeys = [&keys](int, Json::parse_event_t event, const Json&)
    {
        if (event == Json::parse_event_t::key)
        {
            ++keys;
        }
        return true;
    };
    const auto doc = Json::parse(text, countKeys, false);
    if (!doc.is_object() || doc.size() != 3 || !doc.contains("version") || !doc.at("version").is_number_integer() ||
        doc.at("version") != 1 || !doc.contains("entries") || !doc.at("entries").is_array() ||
        !doc.contains("initialMappings") || !doc.at("initialMappings").is_array())
    {
        return std::unexpected("Invalid input index structure or version; rebuild the input assets");
    }
    InputIndex result;
    std::set<MappingId> available;
    for (const auto& entry : doc.at("entries"))
    {
        const auto id = ParseMappingId(StringField(entry, "id"));
        const auto path = StringField(entry, "path");
        const auto digest = StringField(entry, "digest");
        if (entry.size() != 3 || !id || (!result.Entries.empty() && result.Entries.back().Id >= *id) ||
            path != RecipeMember(*id) || digest.size() != 16 ||
            digest.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        {
            return std::unexpected("Invalid input index entry");
        }
        std::uint64_t value{};
        std::from_chars(std::to_address(digest.begin()), std::to_address(digest.end()), value, 16);
        result.Entries.push_back({.Id = *id, .Path = std::string(path), .Digest = value});
        available.insert(*id);
    }
    for (const auto& entry : doc.at("initialMappings"))
    {
        const auto id = ParseMappingId(StringField(entry, "id"));
        const auto priority = entry.find("priority");
        if (entry.size() != 2 || !id || available.erase(*id) == 0 || priority == entry.end() ||
            !priority->is_number_integer() ||
            (priority->is_number_unsigned() ? !std::in_range<std::int32_t>(priority->get<std::uint64_t>())
                                            : !std::in_range<std::int32_t>(priority->get<std::int64_t>())))
        {
            return std::unexpected("Invalid input index initial mapping");
        }
        result.InitialMappings.push_back({.Id = *id, .Priority = priority->get<std::int32_t>()});
    }
    if (keys != 3 + (result.Entries.size() * 3) + (result.InitialMappings.size() * 2))
    {
        return std::unexpected("Duplicate input index field");
    }
    return result;
}
} // namespace pg::input::content
