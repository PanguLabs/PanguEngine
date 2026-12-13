#pragma once

#include "SceneContentIdentity.h"
#include "SceneContentUtf8.h"

#include <SceneContentTypes.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::scene::detail
{
using Json = nlohmann::json;

struct JsonContainer
{
    bool IsArray{};
    std::size_t Index{};
    std::string Key;
    std::set<std::string> Keys;
};

// 用 SAX 检查同名成员，避免 DOM 回调在关闭对象时反复扫描父容器。
class JsonKeyCheck final : public nlohmann::json_sax<Json>
{
public:
    bool null() override { return EndValue(); }
    bool boolean(bool /*value*/) override { return EndValue(); }
    bool number_integer(number_integer_t /*value*/) override { return EndValue(); }
    bool number_unsigned(number_unsigned_t /*value*/) override { return EndValue(); }
    bool number_float(number_float_t /*value*/, const string_t& /*token*/) override { return EndValue(); }
    bool string(string_t& /*value*/) override { return EndValue(); }
    bool binary(binary_t& /*value*/) override { return EndValue(); }

    explicit JsonKeyCheck(std::size_t maxDepth, bool uniqueKeys = true,
                          std::size_t maxValues = std::numeric_limits<std::size_t>::max())
        : MaxDepth(maxDepth)
        , ValuesRemaining(maxValues)
        , UniqueKeys(uniqueKeys)
    {
    }

    bool start_object(std::size_t /*elements*/) override { return StartContainer(false); }

    bool start_array(std::size_t /*elements*/) override { return StartContainer(true); }

    bool end_object() override { return EndContainer(); }
    bool end_array() override { return EndContainer(); }

    bool key(string_t& key) override
    {
        if (!CountValue())
        {
            return false;
        }
        if (!UniqueKeys)
        {
            return true;
        }
        auto& current = Containers.back();
        current.Key = key;
        if (current.Keys.insert(key).second || Path.has_value())
        {
            return true;
        }

        Json::json_pointer pointer;
        for (const auto& container : Containers)
        {
            if (container.IsArray)
            {
                pointer /= container.Index;
            }
            else
            {
                pointer /= container.Key;
            }
        }
        Path = pointer.to_string();
        return true;
    }

    bool parse_error(std::size_t /*position*/, const std::string& /*token*/, const Json::exception& /*error*/) override
    {
        return false;
    }

    [[nodiscard]] const std::optional<std::string>& DuplicatePath() const noexcept { return Path; }

private:
    bool CountValue()
    {
        if (ValuesRemaining == 0)
        {
            return false;
        }
        --ValuesRemaining;
        return true;
    }

    bool StartContainer(bool isArray)
    {
        if (Containers.size() == MaxDepth)
        {
            return false;
        }
        Containers.emplace_back().IsArray = isArray;
        return CountValue();
    }

    bool EndValue()
    {
        if (!Containers.empty() && Containers.back().IsArray)
        {
            ++Containers.back().Index;
        }
        return CountValue();
    }

    bool EndContainer()
    {
        Containers.pop_back();
        return EndValue();
    }

    std::size_t MaxDepth;
    std::size_t ValuesRemaining;
    bool UniqueKeys;
    std::vector<JsonContainer> Containers;
    std::optional<std::string> Path;
};

class Reader
{
public:
    Reader(const Json* input, ContentIssue& failure, ContentIssue context = {})
        : Input(input)
        , Failure(&failure)
        , Location(std::move(context))
    {
    }

    [[nodiscard]] Reader At(std::string_view key) const
    {
        const Json* child = nullptr;
        if (Input != nullptr && Input->is_object())
        {
            const auto found = Input->find(key);
            if (found != Input->end())
            {
                child = &*found;
            }
        }
        auto location = Location;
        location.Path.append("/").append(key);
        return {child, *Failure, std::move(location)};
    }

    [[nodiscard]] Reader At(std::size_t index) const
    {
        auto location = Location;
        location.Path.append("/").append(std::to_string(index));
        const auto* child =
            Input != nullptr && Input->is_array() && index < Input->size() ? &Input->at(index) : nullptr;
        return {child, *Failure, std::move(location)};
    }

    [[nodiscard]] bool Fail(ContentIssueReason reason) const
    {
        *Failure = Location;
        Failure->Reason = reason;
        return false;
    }

    [[nodiscard]] ContentIssue& Context() noexcept { return Location; }

    [[nodiscard]] bool ReadVersion(unsigned version) const
    {
        if (Input == nullptr || !Input->is_number_unsigned())
        {
            return Fail(ContentIssueReason::kInvalidStructure);
        }
        return *Input == version || Fail(ContentIssueReason::kUnsupportedVersion);
    }

    [[nodiscard]] bool ReadString(std::string& value) const
    {
        const auto* text = Input == nullptr ? nullptr : Input->get_ptr<const std::string*>();
        if (text == nullptr)
        {
            return Fail(ContentIssueReason::kInvalidStructure);
        }
        value = *text;
        return true;
    }

    template <typename Enum, std::size_t Count>
    [[nodiscard]] bool ReadKind(Enum& kind, const std::array<std::string_view, Count>& names) const
    {
        const auto* text = Input == nullptr ? nullptr : Input->get_ptr<const std::string*>();
        for (std::size_t index = 0; text != nullptr && index < names.size(); ++index)
        {
            if (*text == names.at(index))
            {
                kind = static_cast<Enum>(index);
                return true;
            }
        }
        return Fail(ContentIssueReason::kInvalidKind);
    }

    template <typename Tag>
    [[nodiscard]] bool ReadId(PersistentId<Tag>& id) const
    {
        const auto* text = Input == nullptr ? nullptr : Input->get_ptr<const std::string*>();
        return (text != nullptr && ParseSceneId(*text, id)) || Fail(ContentIssueReason::kInvalidIdentity);
    }

    template <typename Value, typename Read>
    [[nodiscard]] bool ReadOptional(std::optional<Value>& value, Read read) const
    {
        if (Input == nullptr)
        {
            return Fail(ContentIssueReason::kInvalidStructure);
        }
        return Input->is_null() || read(*this, value.emplace());
    }

    template <typename Value, typename Read>
    [[nodiscard]] bool ReadArray(std::vector<Value>& values, Read read,
                                 std::size_t limit = std::numeric_limits<std::size_t>::max()) const
    {
        if (Input == nullptr || !Input->is_array() || Input->size() > limit)
        {
            return Fail(ContentIssueReason::kInvalidStructure);
        }
        values.reserve(Input->size());
        for (std::size_t index = 0; index < Input->size(); ++index)
        {
            if (!read(At(index), values.emplace_back()))
            {
                return false;
            }
        }
        return true;
    }

    template <typename Id>
    [[nodiscard]] bool ReadOptionalId(std::optional<Id>& id) const
    {
        return ReadOptional(id, [](const Reader& reader, Id& value) { return reader.ReadId(value); });
    }

    template <typename Id>
    [[nodiscard]] bool ReadIds(std::vector<Id>& ids, std::size_t limit = std::numeric_limits<std::size_t>::max()) const
    {
        return ReadArray(ids, [](const Reader& reader, Id& value) { return reader.ReadId(value); }, limit);
    }

    [[nodiscard]] bool ReadIndex(std::size_t limit, std::size_t& index) const
    {
        if (Input == nullptr || !Input->is_number_unsigned() || Input->get<std::uint64_t>() >= limit)
        {
            return Fail(ContentIssueReason::kUnresolvedReference);
        }
        index = Input->get<std::size_t>();
        return true;
    }
    [[nodiscard]] bool ReadBool(bool& value) const
    {
        if (Input == nullptr || !Input->is_boolean())
        {
            return Fail(ContentIssueReason::kInvalidStructure);
        }
        value = Input->get<bool>();
        return true;
    }
    [[nodiscard]] bool RequireArraySize(std::size_t size) const
    {
        return (Input != nullptr && Input->is_array() && Input->size() == size) ||
               Fail(ContentIssueReason::kInvalidStructure);
    }

    [[nodiscard]] bool IsNull() const { return Input != nullptr && Input->is_null(); }

    // 编码会走同一校验路径，拒绝无法无损序列化的 UTF-8 字符串。
    [[nodiscard]] bool ReadUtf8(std::string& value) const
    {
        if (!ReadString(value))
        {
            return false;
        }
        return IsValidUtf8(value) || Fail(ContentIssueReason::kInvalidValue);
    }

    [[nodiscard]] bool RequireObject() const
    {
        return (Input != nullptr && Input->is_object()) || Fail(ContentIssueReason::kInvalidStructure);
    }

private:
    const Json* Input;
    ContentIssue* Failure;
    ContentIssue Location;
};

template <typename Value, typename Write>
Json WriteOptional(const std::optional<Value>& value, Write write)
{
    return value ? Json(write(*value)) : Json(nullptr);
}

template <typename Value, typename Write>
Json WriteArray(const std::vector<Value>& values, Write write)
{
    auto array = Json::array();
    for (const auto& value : values)
    {
        array.push_back(write(value));
    }
    return array;
}

[[nodiscard]] inline std::expected<Json, ContentIssue>
ParseSceneJson(std::string_view bytes, std::size_t maxDepth = std::numeric_limits<std::size_t>::max(),
               std::size_t maxValues = std::numeric_limits<std::size_t>::max())
{
    JsonKeyCheck check(maxDepth, true, maxValues);
    ContentIssue failure{};
    if (bytes.contains('\0') || !Json::sax_parse(bytes, &check))
    {
        failure.Reason = ContentIssueReason::kInvalidSyntax;
        return std::unexpected(std::move(failure));
    }
    if (const auto& path = check.DuplicatePath(); path.has_value())
    {
        failure.Reason = ContentIssueReason::kDuplicateKey;
        failure.Path = *path;
        return std::unexpected(std::move(failure));
    }
    return Json::parse(bytes, nullptr, false);
}
} // namespace pg::scene::detail
