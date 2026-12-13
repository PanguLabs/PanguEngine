#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace pg::scene
{
struct AffineTransform
{
    // 完整列主序矩阵，作用于列向量。
    static constexpr std::size_t kDimension = 4;
    std::array<double, kDimension * kDimension> Elements{
        1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0,
    };

    [[nodiscard]] bool IsValid() const noexcept
    {
        constexpr auto kLastRow = kDimension - 1;
        return Elements.at(kLastRow) == 0.0 && Elements.at(kDimension + kLastRow) == 0.0 &&
               Elements.at((2 * kDimension) + kLastRow) == 0.0 && Elements.back() == 1.0 &&
               std::ranges::all_of(Elements, [](double value) noexcept { return std::isfinite(value); });
    }

    bool operator==(const AffineTransform&) const = default;
};
} // namespace pg::scene
