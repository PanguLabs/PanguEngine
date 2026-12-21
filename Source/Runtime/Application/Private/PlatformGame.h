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
#ifndef _WIN32
[[nodiscard]] Status RunPlatformGame(const engine::EngineHost& host, GameEntry& entry,
                                     renderer::RendererOpenDesc desc) noexcept;
#endif
} // namespace detail
} // namespace pg::app
