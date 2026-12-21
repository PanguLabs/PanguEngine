#include "WindowSettings.h"
#include <WindowTypes.h>
#include <cstdint>
#include <expected>
#include <limits>
#include <string>
#include <toml++/toml.h> // IWYU pragma: keep

namespace pg::build::project
{
// toml++ 的聚合头提供 table 定义。
// NOLINTNEXTLINE(misc-include-cleaner)
std::expected<window::Settings, std::string> ParseWindowSettings(const toml::table& root)
{
    window::Settings settings;
    const auto* field = root.get("window");
    if (field == nullptr)
    {
        return settings;
    }
    const auto* table = field->as_table();
    if (table == nullptr)
    {
        return std::unexpected("window must be a table");
    }
    for (const auto& [key, value] : *table)
    {
        if (key == "title" && value.is_string())
        {
            settings.Title = value.as_string()->get();
        }
        else if (key == "resizable" && value.is_boolean())
        {
            settings.Resizable = value.as_boolean()->get();
        }
        else if ((key == "width" || key == "height") && value.is_integer())
        {
            const auto size = value.as_integer()->get();
            if (size < 1 || size > std::numeric_limits<std::int32_t>::max())
            {
                return std::unexpected("window." + std::string(key.str()) + " must be in 1..INT32_MAX");
            }
            (key == "width" ? settings.Content.Width : settings.Content.Height) = static_cast<std::uint32_t>(size);
        }
        else if (key == "mode" && value.is_string() &&
                 (value.as_string()->get() == "Windowed" || value.as_string()->get() == "Borderless"))
        {
            settings.Display =
                value.as_string()->get() == "Windowed" ? window::Mode::kWindowed : window::Mode::kBorderless;
        }
        else
        {
            return std::unexpected("Invalid window." + std::string(key.str()));
        }
    }
    return settings;
}
} // namespace pg::build::project
