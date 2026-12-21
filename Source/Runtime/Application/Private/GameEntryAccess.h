#pragma once
#include <GameEntry.h>
#include <functional>

namespace pg::app::detail
{
[[nodiscard]] PG_APPLICATION_API Status RunWithEntry(engine::EngineHost& host, module::ModuleId owner,
                                                     std::string_view project, std::string_view scene,
                                                     const scene::SceneRecipe* recipe,
                                                     const std::function<Status(GameEntry&)>& run);
} // namespace pg::app::detail
