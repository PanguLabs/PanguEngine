#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct wl_data_device;
struct wl_data_device_manager;
struct wl_data_offer;
struct wl_data_source;

namespace pg::window::detail
{
using ClipboardClock = std::chrono::steady_clock;

class PG_WINDOW_API ClipboardFd
{
public:
    ClipboardFd() noexcept = default;
    explicit ClipboardFd(int fd) noexcept
        : Fd(fd)
    {
    }
    ~ClipboardFd();
    ClipboardFd(const ClipboardFd&) = delete;
    ClipboardFd& operator=(const ClipboardFd&) = delete;
    ClipboardFd(ClipboardFd&& other) noexcept;
    ClipboardFd& operator=(ClipboardFd&& other) noexcept;
    [[nodiscard]] int Get() const noexcept { return Fd; }

private:
    int Fd{-1};
};

struct ClipboardWrite
{
    ClipboardFd Fd;
    std::shared_ptr<const std::string> Text;
    std::size_t Offset{};
    ClipboardClock::time_point Deadline;

    // 返回 true 时传输结束，由调用者关闭 fd。
    [[nodiscard]] PG_WINDOW_API bool Poll(ClipboardClock::time_point now);
};

[[nodiscard]] PG_WINDOW_API Result<std::string> ReceiveClipboard(int fd, ClipboardClock::time_point deadline);

struct ClipboardOffer
{
    std::unique_ptr<wl_data_offer, void (*)(wl_data_offer*)> Proxy{nullptr, nullptr};
    const char* Mime{};
};

struct ClipboardState
{
    std::unique_ptr<wl_data_device_manager, void (*)(wl_data_device_manager*)> Manager{nullptr, nullptr};
    std::unique_ptr<wl_data_device, void (*)(wl_data_device*)> Device{nullptr, nullptr};
    std::unique_ptr<wl_data_source, void (*)(wl_data_source*)> Source{nullptr, nullptr};
    std::shared_ptr<const std::string> Owned;
    std::map<wl_data_offer*, ClipboardOffer> Offers;
    ClipboardOffer Selection;
    std::vector<ClipboardWrite> Writes;
    std::optional<std::uint32_t> Serial;

    void Detach();
    PG_WINDOW_API void QueueWrite(ClipboardFd fd, ClipboardClock::time_point now);
    PG_WINDOW_API void Poll(ClipboardClock::time_point now = ClipboardClock::now());
    [[nodiscard]] PG_WINDOW_API std::optional<std::string> ReadOwned() const;
};
} // namespace pg::window::detail
