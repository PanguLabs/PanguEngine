#pragma once
#include "RequestQueue.h"
#include <InputSession.h>
#include <functional>
#include <optional>

namespace pg::input
{
struct MappingBundle;
}
namespace pg::app::detail
{
// 宿主、系统及已绑定的桌面驱动必须活过会话。仅在 World 退休后调用 FinishStop。
class PG_APPLICATION_API GameInput final
{
public:
    GameInput() = default;
    ~GameInput();
    GameInput(const GameInput&) = delete;
    GameInput& operator=(const GameInput&) = delete;
    GameInput(GameInput&&) = delete;
    GameInput& operator=(GameInput&&) = delete;

    [[nodiscard]] Status Start(const engine::EngineHost& host, input::InputSystem& system,
                               const input::MappingBundle& bundle, bool pie);
    [[nodiscard]] input::ContextId Context() const noexcept;
    [[nodiscard]] WindowRequests Requests() const;
    [[nodiscard]] RequestQueue& Queue() noexcept { return Commands; }
    void BeginStop();
    void FinishStop();
    [[nodiscard]] const Status& StopStatus() const noexcept { return Stopped; }

private:
    friend class DesktopInput;
    RequestQueue Commands;
    WindowRequests Endpoint;
    std::optional<input::InputSession> Session;
    input::InputSystem* System{};
    std::function<Status()> Detach;
    Status Stopped;
};
} // namespace pg::app::detail
