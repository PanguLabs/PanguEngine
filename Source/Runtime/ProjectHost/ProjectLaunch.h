#pragma once

#include <filesystem>

namespace pg::project
{
[[nodiscard]] int Launch(const std::filesystem::path& manifest, const std::filesystem::path& scene);
}
