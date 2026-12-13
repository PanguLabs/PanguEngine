#pragma once

#include <SceneTransform.h>
#include <cstddef>
#include <nlohmann/json.hpp>
#include <optional>
#include <string_view>

namespace pg::scene::detail
{
[[nodiscard]] inline std::optional<AffineTransform> ReadSceneAffine(std::string_view value) noexcept
{
    const auto json = nlohmann::json::parse(value, nullptr, false);
    AffineTransform affine;
    if (!json.is_array() || json.size() != affine.Elements.size())
    {
        return std::nullopt;
    }
    std::size_t index{};
    for (const auto& entry : json)
    {
        if (!entry.is_number())
        {
            return std::nullopt;
        }
        affine.Elements.at(index++) = entry.get<double>();
    }
    if (!affine.IsValid())
    {
        return std::nullopt;
    }
    return affine;
}
} // namespace pg::scene::detail
