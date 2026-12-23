#include "DesktopLaunch.h"
#include "MappingIdentity.h"
#include "ProjectArguments.h"
#include "ProjectSelection.h"
#include <Error.h>
#include <InputManifest.h>
#include <InputMapping.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <WindowTypes.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::project
{
namespace
{
using Json = nlohmann::json;
constexpr auto kMaxSize = std::numeric_limits<std::int32_t>::max();

std::unexpected<Error> Fail(std::string& error, std::string message)
{
    error = std::move(message);
    return std::unexpected(Error{ErrorDomainId::Constant<0x70672e6c61756e63ULL>(), 1});
}

bool IsFlag(GameArgument value, std::string_view flag) { return std::ranges::equal(value, flag); }

bool IsGameFlag(GameArgument value)
{
    constexpr std::array<std::string_view, 6> kFlags{
        "--width", "--height", "--project", "--scene", "--windowed", "--fullscreen",
    };
    return std::ranges::any_of(kFlags, [value](std::string_view flag) { return IsFlag(value, flag); });
}

std::optional<std::uint32_t> ParseSize(GameArgument value)
{
    std::uint32_t size{};
    for (const auto character : value)
    {
        if (character < '0' || character > '9')
        {
            return {};
        }
        const auto digit = static_cast<std::uint32_t>(character - '0');
        if (size > (kMaxSize - digit) / 10U)
        {
            return {};
        }
        size = (size * 10U) + digit;
    }
    return size == 0 ? std::nullopt : std::optional{size};
}

std::optional<std::int32_t> Integer(const Json& object, std::string_view key)
{
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number_integer())
    {
        return {};
    }
    if (it->is_number_unsigned() ? !std::in_range<std::int32_t>(it->get<std::uint64_t>())
                                 : !std::in_range<std::int32_t>(it->get<std::int64_t>()))
    {
        return {};
    }
    return it->get<std::int32_t>();
}

std::string_view StringField(const Json& object, std::string_view key)
{
    const auto it = object.find(key);
    return it == object.end() || !it->is_string() ? std::string_view{} : it->get_ref<const std::string&>();
}

Status ReadMappings(const Json& assets, const Json& input, input::InputManifest& result, std::string& error)
{
    if (!assets.is_object() || !assets.contains("inputMappings") || !assets.at("inputMappings").is_array() ||
        !input.is_object() || !input.contains("initialMappings") || !input.at("initialMappings").is_array())
    {
        return Fail(error, "Invalid desktop input mapping arrays");
    }
    std::set<input::MappingId> available;
    std::set<std::string> paths;
    for (const auto& entry : assets.at("inputMappings"))
    {
        const auto id = input::content::ParseMappingId(StringField(entry, "id"));
        const std::string path{StringField(entry, "path")};
        const auto normalized = asset::NormalizeAssetPath(path, ".input.json");
        if (!id || entry.size() != 2 || !normalized ||
            normalized->generic_u8string() != std::u8string(path.begin(), path.end()) ||
            !available.insert(*id).second || !paths.insert(asset::detail::FoldName(path)).second)
        {
            return Fail(error, "Invalid assets.inputMappings registration: " + path);
        }
        result.Mappings.push_back({.Id = *id, .Path = path});
    }
    for (const auto& entry : input.at("initialMappings"))
    {
        const auto id = input::content::ParseMappingId(StringField(entry, "id"));
        const auto priority = Integer(entry, "priority");
        if (!id || !priority || entry.size() != 2 || available.erase(*id) != 1)
        {
            return Fail(error, "Invalid input.initialMappings registration");
        }
        result.InitialMappings.push_back({.Id = *id, .Priority = *priority});
    }
    return {};
}
} // namespace

Result<GameArguments> ParseGameArguments(std::span<const GameArgument> args, std::string& error)
{
    error.clear();
    GameArguments result;
    while (!args.empty())
    {
        const auto flag = args.front();
        args = args.subspan(1);
        const bool windowed = IsFlag(flag, "--windowed");
        if (windowed || IsFlag(flag, "--fullscreen"))
        {
            if (result.Display)
            {
                return Fail(error, "Repeated or conflicting display mode");
            }
            result.Display = windowed ? window::Mode::kWindowed : window::Mode::kBorderless;
            continue;
        }
        if (!IsGameFlag(flag))
        {
            return Fail(error, "Unknown Game argument");
        }
        const std::string name(flag.begin(), flag.end());
        if (args.empty() || args.front().empty() || IsGameFlag(args.front()))
        {
            return Fail(error, "Missing value for " + name);
        }
        const auto value = args.front();
        args = args.subspan(1);
        const bool width = IsFlag(flag, "--width");
        if (width || IsFlag(flag, "--height"))
        {
            auto& field = width ? result.Width : result.Height;
            const auto size = ParseSize(value);
            if (field || !size)
            {
                return Fail(error, "Invalid or repeated " + name);
            }
            field = size;
        }
        else
        {
            auto& field = IsFlag(flag, "--project") ? result.Project : result.Scene;
            if (!field.empty())
            {
                return Fail(error, "Repeated " + name);
            }
            field = value;
        }
    }
    return result;
}

Result<window::Settings> ResolveWindow(const window::Settings& project, const GameArguments& args,
                                       bool supportsBorderless, std::string& warning)
{
    warning.clear();
    const auto validSize = [](std::uint32_t value) { return value > 0 && value <= kMaxSize; };
    if (!validSize(project.Content.Width) || !validSize(project.Content.Height))
    {
        return Fail(warning, "Invalid project window width or height");
    }
    auto settings = project;
    settings.Content = {
        .Width = args.Width.value_or(project.Content.Width),
        .Height = args.Height.value_or(project.Content.Height),
    };
    settings.Display = args.Display.value_or(project.Display);
    if (!validSize(settings.Content.Width) || !validSize(settings.Content.Height))
    {
        return Fail(warning, "Invalid requested window width or height");
    }
    if (settings.Display == window::Mode::kBorderless && !supportsBorderless)
    {
        settings.Display = window::Mode::kWindowed;
        warning = "Borderless is unavailable, using Windowed";
    }
    return settings;
}

Status ReadDesktopSettings(std::string_view json, ProjectSelection& out, std::string& error)
{
    error.clear();
    const auto doc = Json::parse(json, nullptr, false);
    if (!doc.is_object() || json.contains('\0'))
    {
        return Fail(error, "Invalid desktop settings JSON");
    }
    window::Settings settings;
    if (const auto it = doc.find("window"); it != doc.end())
    {
        const auto width = Integer(*it, "width");
        const auto height = Integer(*it, "height");
        const auto mode = StringField(*it, "mode");
        if (!width || *width <= 0 || !height || *height <= 0 || it->size() != 5 || !it->contains("title") ||
            !it->at("title").is_string() || (mode != "Windowed" && mode != "Borderless") ||
            !it->contains("resizable") || !it->at("resizable").is_boolean())
        {
            return Fail(error, "Invalid normalized window settings");
        }
        settings = {
            .Title = std::string(StringField(*it, "title")),
            .Content = {.Width = static_cast<std::uint32_t>(*width), .Height = static_cast<std::uint32_t>(*height)},
            .Display = mode == "Windowed" ? window::Mode::kWindowed : window::Mode::kBorderless,
            .Resizable = it->at("resizable").get<bool>(),
        };
    }
    input::InputManifest mappings;
    if (doc.contains("assets") || doc.contains("input"))
    {
        if (!doc.contains("assets") || !doc.contains("input"))
        {
            return Fail(error, "Incomplete desktop input settings");
        }
        if (auto status = ReadMappings(doc.at("assets"), doc.at("input"), mappings, error); !status)
        {
            return status;
        }
    }
    out.Window = std::move(settings);
    out.Input = std::move(mappings);
    return {};
}
} // namespace pg::project
