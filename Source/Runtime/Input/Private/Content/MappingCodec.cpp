#include "MappingCodec.h"

#include "BindingSchema.h"
#include "MappingIdentity.h"
#include "MappingJson.h"

#include <InputAction.h>
#include <InputEvent.h>
#include <InputMapping.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace pg::input::content
{
namespace
{
using Json = nlohmann::json;
using FieldResult = std::expected<void, std::string_view>;

template <class T>
struct Named
{
    std::string_view Name;
    T Value;
};
constexpr auto kTypes = std::to_array<Named<ValueKind>>({
    {.Name = "Digital", .Value = ValueKind::kBool},
    {.Name = "Axis1D", .Value = ValueKind::kFloat},
    {.Name = "Axis2D", .Value = ValueKind::kAxis2},
});
constexpr auto kBehaviors = std::to_array<Named<Behavior>>(
    {{.Name = "State", .Value = Behavior::kState}, {.Name = "Delta", .Value = Behavior::kDelta}});
constexpr auto kDevices = std::to_array<Named<DeviceKind>>({
    {.Name = "Keyboard", .Value = DeviceKind::kKeyboard},
    {.Name = "Mouse", .Value = DeviceKind::kMouse},
    {.Name = "Gamepad", .Value = DeviceKind::kGamepad},
    {.Name = "Touch", .Value = DeviceKind::kTouch},
});
constexpr auto kComponents =
    std::to_array<Named<Component>>({{.Name = "X", .Value = Component::kX}, {.Name = "Y", .Value = Component::kY}});
constexpr auto kConversions = std::to_array<Named<Conversion>>({
    {.Name = "DigitalToAxis", .Value = Conversion::kDigitalToAxis},
    {.Name = "AxisToDigital", .Value = Conversion::kAxisToDigital},
});

template <class Destination, class Enum, std::size_t N>
FieldResult ReadNamed(Destination& destination, const std::array<Named<Enum>, N>& names, std::string_view text)
{
    const auto found = std::ranges::find(names, text, &Named<Enum>::Name);
    if (found == names.end())
    {
        return std::unexpected("unknown or wrongly typed value");
    }
    destination = found->Value;
    return {};
}

FieldResult ReadNumber(std::optional<float>& destination, const Json& value, bool unitInterval = false)
{
    if (!value.is_number())
    {
        return std::unexpected("expected a number");
    }
    const double number = value.get<double>();
    if (!std::isfinite(number) || std::abs(number) > std::numeric_limits<float>::max())
    {
        return std::unexpected("expected a finite float");
    }
    // 边界外的 double 可能舍入为合法的 float 端点，缩窄前保留范围约束。
    if (unitInterval && (number < 0.0 || number > 1.0))
    {
        return std::unexpected("expected a value in [0,1]");
    }
    destination = static_cast<float>(number);
    return {};
}

FieldResult ReadField(Binding& binding, std::string_view name, const Json& value)
{
    const auto* string = value.get_ptr<const std::string*>();
    const std::string_view text = (string != nullptr) ? std::string_view(*string) : std::string_view{};
    if (name == "action")
    {
        if (string == nullptr)
        {
            return std::unexpected("expected an action key string");
        }
        binding.Action.Key = text;
    }
    else if (name == "type")
    {
        return ReadNamed(binding.Action.Type, kTypes, text);
    }
    else if (name == "behavior")
    {
        return ReadNamed(binding.Action.Mode, kBehaviors, text);
    }
    else if (name == "device")
    {
        return ReadNamed(binding.Device, kDevices, text);
    }
    else if (name == "control")
    {
        const auto control = FindControl(text);
        if (!control)
        {
            return std::unexpected("unknown control");
        }
        binding.Control = *control;
    }
    else if (name == "consume")
    {
        if (!value.is_boolean())
        {
            return std::unexpected("expected a boolean");
        }
        binding.Consume = value.get<bool>();
    }
    else if (name == "inputComponent")
    {
        return ReadNamed(binding.InputComponent, kComponents, text);
    }
    else if (name == "outputComponent")
    {
        return ReadNamed(binding.OutputComponent, kComponents, text);
    }
    else if (name == "convert")
    {
        return ReadNamed(binding.Convert, kConversions, text);
    }
    else if (name == "scale")
    {
        return ReadNumber(binding.Scale, value);
    }
    else if (name == "deadZone")
    {
        return ReadNumber(binding.DeadZone, value, true);
    }
    else if (name == "press")
    {
        return ReadNumber(binding.Press, value, true);
    }
    else if (name == "release")
    {
        return ReadNumber(binding.Release, value, true);
    }
    else
    {
        return std::unexpected("unknown binding field");
    }
    return {};
}

// DOM 会合并同名字段；在解析器交付键时检查，保留原始绑定下标。
struct SourceKeys
{
    explicit SourceKeys(MappingId id)
        : Id(id)
    {
    }

    MappingId Id;
    std::set<std::string> RootKeys;
    std::set<std::string> BindingKeys;
    std::string RootField;
    std::string BindingField;
    std::size_t NextBinding{};
    std::optional<std::size_t> Index;
    std::optional<MappingError> Error;

    bool OnEvent(int depth, Json::parse_event_t event, const Json& value)
    {
        if (depth == 2 && RootField == "bindings")
        {
            if (event == Json::parse_event_t::object_start)
            {
                Index = NextBinding++;
                BindingKeys.clear();
                BindingField.clear();
            }
            else if (event == Json::parse_event_t::object_end)
            {
                Index.reset();
            }
            else if (event == Json::parse_event_t::array_start || event == Json::parse_event_t::value)
            {
                ++NextBinding;
            }
        }
        if (event != Json::parse_event_t::key || Error)
        {
            return true;
        }
        const auto& key = value.get_ref<const std::string&>();
        if (depth == 1)
        {
            RootField = key;
            if (!RootKeys.insert(key).second)
            {
                Error = MakeMappingError(Id, {}, key, "duplicate field");
            }
        }
        else if (depth == 3 && Index)
        {
            BindingField = key;
            if (!BindingKeys.insert(key).second)
            {
                Error = MakeMappingError(Id, Index, key, "duplicate field");
            }
        }
        return true;
    }
};

std::expected<Binding, MappingError> ReadBinding(MappingId id, std::size_t index, const Json& object)
{
    if (!object.is_object())
    {
        return std::unexpected(MakeMappingError(id, index, "", "expected a binding object"));
    }
    for (const auto* key : {"action", "type", "behavior", "device", "control", "consume"})
    {
        if (!object.contains(key))
        {
            return std::unexpected(MakeMappingError(id, index, key, "missing required field"));
        }
    }
    Binding binding;
    for (const auto& [name, value] : object.items())
    {
        if (auto read = ReadField(binding, name, value); !read)
        {
            return std::unexpected(MakeMappingError(id, index, name, read.error()));
        }
    }
    return binding;
}
} // namespace

std::expected<MappingContext, MappingError> ReadSourceMapping(MappingId id, const Json& document)
{
    for (const auto& [key, value] : document.items())
    {
        if (key != "version" && key != "asset" && key != "tags" && key != "block" && key != "bindings")
        {
            return std::unexpected(MakeMappingError(id, {}, key, "unknown mapping field"));
        }
    }
    return ReadMapping(id, document);
}

Json WriteBinding(const Binding& binding)
{
    // 调用方已通过 Validate，使用与源解码相同的枚举词表。
    const auto name = [](const auto& names, auto value)
    { return std::ranges::find_if(names, [value](const auto& entry) { return entry.Value == value; })->Name; };
    Json object{
        {"action", binding.Action.Key},
        {"type", name(kTypes, binding.Action.Type)},
        {"behavior", name(kBehaviors, binding.Action.Mode)},
        {"device", name(kDevices, binding.Device)},
        {"control", ControlName(binding.Control)},
        {"consume", binding.Consume},
    };
    if (binding.InputComponent)
    {
        object.emplace("inputComponent", name(kComponents, *binding.InputComponent));
    }
    if (binding.OutputComponent)
    {
        object.emplace("outputComponent", name(kComponents, *binding.OutputComponent));
    }
    if (binding.Convert != Conversion::kNone)
    {
        object.emplace("convert", name(kConversions, binding.Convert));
    }
    for (const auto& [key, value] : {
             std::pair{"scale", binding.Scale},
             {"deadZone", binding.DeadZone},
             {"press", binding.Press},
             {"release", binding.Release},
         })
    {
        if (value)
        {
            object.emplace(key, *value);
        }
    }
    return object;
}

namespace
{
[[nodiscard]] std::expected<Json, MappingError> ParseSource(MappingId id, std::string_view json)
{
    // JSON 解析器可能将原始 NUL 视作输入结束，导致文件尾部未被检查。
    if (json.contains('\0'))
    {
        return std::unexpected(MakeMappingError(id, {}, "$", "raw NUL byte in JSON source"));
    }
    SourceKeys keys{id};
    auto document = Json::parse(
        json, [&keys](int depth, Json::parse_event_t event, const Json& value)
        { return keys.OnEvent(depth, event, value); }, false);
    if (keys.Error)
    {
        return std::unexpected(std::move(*keys.Error));
    }
    if (document.is_discarded())
    {
        const auto& field = keys.Index ? keys.BindingField : keys.RootField;
        return std::unexpected(MakeMappingError(id, keys.Index, field.empty() ? "$" : field, "invalid JSON or number"));
    }
    if (!document.is_object())
    {
        return std::unexpected(MakeMappingError(id, {}, "$", "expected a mapping object"));
    }
    return document;
}
} // namespace
std::expected<MappingContext, MappingError> DecodeSource(MappingId id, std::string_view json)
{
    const auto parsed = ParseSource(id, json);
    if (!parsed)
    {
        return std::unexpected(parsed.error());
    }
    const auto& document = *parsed;
    if (!document.contains("version") || !document.at("version").is_number_integer() || document.at("version") != 2)
    {
        return std::unexpected(MakeMappingError(id, {}, "version", "expected source version 2"));
    }
    if (!document.contains("asset") || !document.at("asset").is_string() ||
        ParseMappingId(document.at("asset").get_ref<const std::string&>()) != id)
    {
        return std::unexpected(MakeMappingError(id, {}, "asset", "source identity mismatch"));
    }
    if (document.contains("tags"))
    {
        const auto& tags = document.at("tags");
        if (!tags.is_array() || !std::ranges::all_of(tags, [](const Json& tag) { return tag.is_string(); }))
        {
            return std::unexpected(MakeMappingError(id, {}, "tags", "expected an array of tags"));
        }
    }
    return ReadSourceMapping(id, document);
}

std::expected<MappingContext, MappingError> ReadMapping(MappingId id, const Json& document)
{
    if (!document.contains("block") || !document.at("block").is_boolean())
    {
        return std::unexpected(MakeMappingError(id, {}, "block", "expected a boolean"));
    }
    if (!document.contains("bindings") || !document.at("bindings").is_array())
    {
        return std::unexpected(MakeMappingError(id, {}, "bindings", "expected an ordered binding array"));
    }
    MappingContext mapping{.Id = id, .Block = document.at("block").get<bool>(), .Bindings = {}};
    mapping.Bindings.reserve(document.at("bindings").size());
    for (const auto& object : document.at("bindings"))
    {
        auto binding = ReadBinding(id, mapping.Bindings.size(), object);
        if (!binding)
        {
            return std::unexpected(std::move(binding.error()));
        }
        mapping.Bindings.push_back(std::move(*binding));
    }
    if (auto valid = Validate(mapping); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    return mapping;
}
} // namespace pg::input::content
