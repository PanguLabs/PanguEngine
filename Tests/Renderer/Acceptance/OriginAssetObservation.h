#pragma once

#include <GameEntry.h>
#include <RendererTypes.h>
#include <Result.h>
#include <string_view>

namespace pg::project
{
struct StageSession;
struct ProjectSelection;

[[nodiscard]] Status ObserveOriginGame(engine::EngineHost& host, const ProjectSelection& selection,
                                       StageSession& startup, std::string_view scene, renderer::RendererOpenDesc desc);
[[nodiscard]] Result<app::GameEntry*> OriginDrawEntry(app::GameEntry& game);
[[nodiscard]] Status FinishOriginObservation();
} // namespace pg::project
