#pragma once
#include "RequestQueue.h"
#include <Window.h>
#include <map>

namespace pg::app::detail
{
class WindowDriver
{
public:
    WindowDriver() = default;
    virtual ~WindowDriver() = default;
    WindowDriver(const WindowDriver&) = delete;
    WindowDriver& operator=(const WindowDriver&) = delete;
    WindowDriver(WindowDriver&&) = delete;
    WindowDriver& operator=(WindowDriver&&) = delete;
    [[nodiscard]] virtual Status Apply(std::uint64_t token, const window::Control& control) = 0;
    // 异步后端需要销毁尚未确认的原生约束，此时 Current 仍报告未捕获。
    [[nodiscard]] virtual Status CancelPendingPointer(bool /*capture*/, bool /*relative*/) { return {}; }
    // 同一原生窗口可能正由宿主拖拽，游戏不能接管或释放这次捕获。
    [[nodiscard]] virtual bool HostOwnsCapture() const noexcept { return false; }
    [[nodiscard]] virtual window::Metrics Current() const noexcept = 0;
    [[nodiscard]] virtual window::Capabilities Supported() const noexcept = 0;
};
class NativeWindowDriver : public WindowDriver
{
public:
    explicit NativeWindowDriver(window::Window& surface)
        : Surface(surface)
    {
    }
    Status Apply(std::uint64_t token, const window::Control& control) override { return Surface.Apply(token, control); }
#ifdef __linux__
    [[nodiscard]] Status CancelPendingPointer(bool capture, bool relative) override;
#endif
    [[nodiscard]] window::Metrics Current() const noexcept override { return Surface.Current(); }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return Surface.Supported(); }

private:
    window::Window& Surface;
};
class WindowController final
{
public:
    WindowController(RequestQueue& queue, WindowDriver& driver)
        : Queue(queue)
        , Driver(driver)
    {
    }
    [[nodiscard]] Status Drain();
    [[nodiscard]] Status OnConfirmation(const window::Confirmation& confirmation);
    [[nodiscard]] Status RevokePointer();
    [[nodiscard]] bool TakeExit() noexcept;
    ~WindowController() = default;
    WindowController(const WindowController&) = delete;
    WindowController& operator=(const WindowController&) = delete;
    WindowController(WindowController&&) = delete;
    WindowController& operator=(WindowController&&) = delete;

private:
    struct Authorization
    {
        WindowPolicy Owner;
        std::uint64_t NativeGeneration{};
        std::uint64_t Latest{};
        bool Enabled{};
    };
    [[nodiscard]] Status Reconcile();
    RequestQueue& Queue;
    WindowDriver& Driver;
    struct Dispatched
    {
        PendingCommand Pending;
        std::uint64_t NativeGeneration{};
    };
    std::map<std::uint64_t, Dispatched> InFlight;
    Authorization Capture;
    Authorization Relative;
    std::uint64_t Exit{};
};
} // namespace pg::app::detail
