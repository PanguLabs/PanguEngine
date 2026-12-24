#pragma once

#include "Desktop/GameInput.h"
#include <InputEvent.h>
#include <InputSystem.h>
#include <Result.h>

namespace pg::app
{
class GameEntry;
}

namespace pg::app::detail
{
class PG_APPLICATION_API MobileInputSession final
{
public:
    [[nodiscard]] Status Start(const engine::EngineHost& host, const input::MappingBundle& bundle);
    [[nodiscard]] Status SetState(bool resumed, bool drawable, bool focused);
    [[nodiscard]] Status Submit(input::Event event);
    [[nodiscard]] bool TakeClockReset() noexcept;
    [[nodiscard]] Result<bool> Advance(GameEntry& entry, double deltaSeconds);
    void BeginStop();
    void FinishStop();
    [[nodiscard]] input::InputSystem& System() noexcept { return Inputs; }
    [[nodiscard]] GameInput& Game() noexcept { return Session; }

private:
    [[nodiscard]] bool ProcessRequests();

    input::InputSystem Inputs;
    GameInput Session;
    bool Active{};
    bool Suspended{true};
    bool Focused{};
    bool ClockReset{};
};
} // namespace pg::app::detail
