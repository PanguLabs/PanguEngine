#pragma once

#include <filesystem>
#ifdef PG_PROJECT_DESKTOP_EDITOR
#include <optional>
#endif

namespace pg::project
{
struct GameArguments;
#if defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)
[[nodiscard]] int LaunchGame(const GameArguments& args);
#endif

// scene 由桌面宿主解释为场景的逻辑资产键。
[[nodiscard]] int Launch(const std::filesystem::path& manifest, const std::filesystem::path& scene);
#ifdef PG_PROJECT_DESKTOP_EDITOR
[[nodiscard]] int LaunchEditor(const std::filesystem::path& manifest,
                               std::optional<std::filesystem::path> initialScene);
#endif
} // namespace pg::project
