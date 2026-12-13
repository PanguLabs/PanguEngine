#pragma once

#include <filesystem>

namespace pg::project
{
// scene 由桌面宿主解释为场景的逻辑资产键。
[[nodiscard]] int Launch(const std::filesystem::path& manifest, const std::filesystem::path& scene);
} // namespace pg::project
