#pragma once

#include <RendererTypes.h>
#include <Result.h>

namespace pg::engine
{
class EngineHost;
}

namespace pg::app
{
class GameEntry;

namespace detail
{
[[nodiscard]] Status RunPlatformGame(const engine::EngineHost& host, GameEntry& entry,
                                     renderer::RendererOpenDesc desc) noexcept;
} // namespace detail
} // namespace pg::app
