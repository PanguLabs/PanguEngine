#include "Clipboard.h"
#include "WindowState.h"
#include <PortableAssetPath.h>
#include <Result.h>
#include <Window.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <memory>
#include <optional>
// POSIX 信号接口不属于 C++ 的 <csignal>。
#include <signal.h> // NOLINT(modernize-deprecated-headers)
#include <span>
#include <string>
#include <string_view>
#include <sys/poll.h>
#include <sys/types.h> // IWYU pragma: keep
#include <time.h>      // NOLINT(modernize-deprecated-headers)
#include <unistd.h>
#include <utility>
#include <vector>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-util.h>

namespace pg::window::detail
{
namespace
{
constexpr const char* kUtf8Mime = "text/plain;charset=utf-8";
constexpr const char* kPlainMime = "text/plain";
constexpr const char* kUtf8StringMime = "UTF8_STRING";
constexpr std::size_t kMaxClipboardBytes = std::size_t{16} * 1024 * 1024;
constexpr std::chrono::milliseconds kReadTimeout{500};
constexpr std::chrono::seconds kWriteTimeout{5};
constexpr std::size_t kMaxPendingWrites = 16;

[[nodiscard]] bool ValidText(std::string_view value)
{
    return !value.contains('\0') && asset::detail::IsValidUtf8(value);
}

[[nodiscard]] bool NonBlocking(int fd)
{
    // fcntl 的 F_GETFL 与 F_SETFL 由 POSIX 定义为可变参数接口。
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, static_cast<unsigned int>(flags) | O_NONBLOCK) == 0;
    // NOLINTEND(cppcoreguidelines-pro-type-vararg)
}

// POSIX 类型由 <sys/types.h>、<signal.h> 提供，glibc 使用内部转发头。
// NOLINTBEGIN(misc-include-cleaner)
[[nodiscard]] ssize_t WritePipe(int fd, std::span<const char> bytes)
{
    sigset_t blocked{};
    // NOLINTEND(misc-include-cleaner)
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    sigset_t previous{};
    if (const int error = pthread_sigmask(SIG_BLOCK, &blocked, &previous); error != 0)
    {
        errno = error;
        return -1;
    }
    sigset_t pending{};
    sigpending(&pending);
    const auto count = write(fd, bytes.data(), bytes.size());
    const int error = errno;
    if (count < 0 && error == EPIPE && sigismember(&pending, SIGPIPE) == 0)
    {
        // 只消费本次写入产生的 SIGPIPE，保持宿主线程原有信号状态。
        const timespec timeout{};
        while (sigtimedwait(&blocked, nullptr, &timeout) < 0 && errno == EINTR)
        {
        }
    }
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    errno = error;
    return count;
}

[[nodiscard]] Status WaitFd(int fd, short events, ClipboardClock::time_point deadline)
{
    pollfd ready{.fd = fd, .events = events, .revents = 0};
    while (true)
    {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - ClipboardClock::now());
        if (remaining <= std::chrono::milliseconds::zero())
        {
            return FailErrno(Failure::kClipboard, ETIMEDOUT);
        }
        const int result = poll(&ready, 1, static_cast<int>(remaining.count()));
        if (result > 0)
        {
            return {};
        }
        if (result == 0 || errno != EINTR)
        {
            return FailErrno(Failure::kClipboard, result == 0 ? ETIMEDOUT : errno);
        }
    }
}

[[nodiscard]] Status Flush(wl_display* display, ClipboardClock::time_point deadline)
{
    while (wl_display_flush(display) < 0)
    {
        if (errno != EAGAIN)
        {
            return FailErrno(Failure::kClipboard, errno);
        }
        if (auto ready = WaitFd(wl_display_get_fd(display), POLLOUT, deadline); !ready)
        {
            return ready;
        }
    }
    return {};
}

constexpr wl_data_offer_listener kOfferEvents{
    .offer =
        [](void* data, wl_data_offer* proxy, const char* mime)
    {
        auto& clipboard = *static_cast<ClipboardState*>(data);
        const auto offer = clipboard.Offers.find(proxy);
        if (offer == clipboard.Offers.end())
        {
            return;
        }
        const std::string_view name{mime};
        auto& selected = offer->second.Mime;
        if (name == kUtf8Mime)
        {
            selected = kUtf8Mime;
        }
        else if (name == kUtf8StringMime && selected != kUtf8Mime)
        {
            selected = kUtf8StringMime;
        }
        else if (name == kPlainMime && selected == nullptr)
        {
            selected = kPlainMime;
        }
    },
    .source_actions = [](void*, wl_data_offer*, std::uint32_t) {},
    .action = [](void*, wl_data_offer*, std::uint32_t) {},
};

constexpr wl_data_device_listener kDeviceEvents{
    .data_offer =
        [](void* data, wl_data_device*, wl_data_offer* proxy)
    {
        auto& clipboard = *static_cast<ClipboardState*>(data);
        auto& offer = clipboard.Offers.try_emplace(proxy).first->second;
        offer.Proxy = {proxy, wl_data_offer_destroy};
        if (wl_data_offer_add_listener(proxy, &kOfferEvents, &clipboard) < 0)
        {
            clipboard.Offers.erase(proxy);
        }
    },
    .enter = [](void* data, wl_data_device*, std::uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t, wl_data_offer* proxy)
    { static_cast<ClipboardState*>(data)->Offers.erase(proxy); },
    .leave = [](void*, wl_data_device*) {},
    .motion = [](void*, wl_data_device*, std::uint32_t, wl_fixed_t, wl_fixed_t) {},
    .drop = [](void*, wl_data_device*) {},
    .selection =
        [](void* data, wl_data_device*, wl_data_offer* proxy)
    {
        auto& clipboard = *static_cast<ClipboardState*>(data);
        const auto offer = clipboard.Offers.find(proxy);
        if (offer != clipboard.Offers.end())
        {
            clipboard.Selection = std::move(offer->second);
            clipboard.Offers.erase(offer);
        }
        else
        {
            clipboard.Selection = {};
        }
    },
};

constexpr wl_data_source_listener kSourceEvents{
    .target = [](void*, wl_data_source*, const char*) {},
    .send =
        [](void* data, wl_data_source* source, const char* mime, int fd)
    {
        ClipboardFd owned{fd};
        auto& clipboard = *static_cast<ClipboardState*>(data);
        const std::string_view requested{mime};
        if (source == clipboard.Source.get() && (requested == kUtf8Mime || requested == kPlainMime))
        {
            clipboard.QueueWrite(std::move(owned), ClipboardClock::now());
        }
    },
    .cancelled =
        [](void* data, wl_data_source* source)
    {
        auto& clipboard = *static_cast<ClipboardState*>(data);
        if (source == clipboard.Source.get())
        {
            clipboard.Source.reset();
            clipboard.Owned.reset();
        }
    },
    .dnd_drop_performed = [](void*, wl_data_source*) {},
    .dnd_finished = [](void*, wl_data_source*) {},
    .action = [](void*, wl_data_source*, std::uint32_t) {},
};

void ReleaseDataDevice(wl_data_device* device)
{
    if (wl_data_device_get_version(device) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
    {
        wl_data_device_release(device);
    }
    else
    {
        wl_data_device_destroy(device);
    }
}
} // namespace

ClipboardFd::~ClipboardFd()
{
    if (Fd >= 0)
    {
        close(Fd);
    }
}

ClipboardFd::ClipboardFd(ClipboardFd&& other) noexcept
    : Fd(std::exchange(other.Fd, -1))
{
}

ClipboardFd& ClipboardFd::operator=(ClipboardFd&& other) noexcept
{
    ClipboardFd next{std::move(other)};
    std::swap(Fd, next.Fd);
    return *this;
}

bool ClipboardWrite::Poll(ClipboardClock::time_point now)
{
    if (Offset == Text->size())
    {
        return true;
    }
    const auto count = WritePipe(Fd.Get(), std::span(*Text).subspan(Offset));
    if (count < 0)
    {
        return (errno != EAGAIN && errno != EINTR) || now >= Deadline;
    }
    if (count == 0)
    {
        return now >= Deadline;
    }
    Offset += static_cast<std::size_t>(count);
    // 按连续未推进时间回收。低速读取只要持续接收，就可以完成整个载荷。
    Deadline = now + kWriteTimeout;
    return Offset == Text->size();
}

Result<std::string> ReceiveClipboard(int fd, ClipboardClock::time_point deadline)
{
    std::string text;
    std::array<char, 8192> buffer{};
    while (true)
    {
        if (const auto ready = WaitFd(fd, POLLIN, deadline); !ready)
        {
            return std::unexpected(ready.error());
        }
        const auto count = read(fd, buffer.data(), buffer.size());
        if (count == 0)
        {
            return ValidText(text) ? Result<std::string>{std::move(text)} : Fail(Failure::kInvalidArgument);
        }
        if (count < 0)
        {
            if (errno == EAGAIN || errno == EINTR)
            {
                continue;
            }
            return FailErrno(Failure::kClipboard, errno);
        }
        if (static_cast<std::size_t>(count) > kMaxClipboardBytes - text.size())
        {
            return FailErrno(Failure::kClipboard, EFBIG);
        }
        text.append(buffer.data(), static_cast<std::size_t>(count));
    }
}

void ClipboardState::Detach()
{
    Serial.reset();
    Writes.clear();
    Owned.reset();
    Source.reset();
    Selection = {};
    Offers.clear();
    Device.reset();
}

void ClipboardState::QueueWrite(ClipboardFd fd, ClipboardClock::time_point now)
{
    if (!Owned || !NonBlocking(fd.Get()))
    {
        return;
    }
    if (Writes.size() == kMaxPendingWrites)
    {
        Poll(now);
    }
    if (Writes.size() < kMaxPendingWrites)
    {
        Writes.push_back({.Fd = std::move(fd), .Text = Owned, .Deadline = now + kWriteTimeout});
    }
}

void ClipboardState::Poll(ClipboardClock::time_point now)
{
    std::erase_if(Writes, [now](ClipboardWrite& write) { return write.Poll(now); });
}

std::optional<std::string> ClipboardState::ReadOwned() const { return Owned ? std::optional{*Owned} : std::nullopt; }

void WindowState::AttachClipboard()
{
    if (Clipboard.Manager && Native.Seat && !Clipboard.Device)
    {
        Clipboard.Device = {wl_data_device_manager_get_data_device(Clipboard.Manager.get(), Native.Seat.get()),
                            ReleaseDataDevice};
        if (Clipboard.Device && wl_data_device_add_listener(Clipboard.Device.get(), &kDeviceEvents, &Clipboard) < 0)
        {
            Clipboard.Device.reset();
        }
    }
}

void WindowState::BindClipboardGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface,
                                      std::uint32_t version)
{
    if (!Clipboard.Manager && interface == wl_data_device_manager_interface.name)
    {
        Clipboard.Manager = {static_cast<wl_data_device_manager*>(wl_registry_bind(
                                 registry, name, &wl_data_device_manager_interface, std::min(version, 2U))),
                             wl_data_device_manager_destroy};
        AttachClipboard();
    }
}
} // namespace pg::window::detail

namespace pg::window
{
Result<std::string> Window::ReadClipboard()
{
    using namespace detail;
    if (auto ready = State->CheckIdle(); !ready)
    {
        return std::unexpected(ready.error());
    }
    const auto& clipboard = State->Clipboard;
    if (!State->Native.Surface)
    {
        return Fail(Failure::kClosed);
    }
    if (!clipboard.Device)
    {
        return Fail(Failure::kUnsupported);
    }
    if (auto owned = clipboard.ReadOwned())
    {
        return std::move(*owned);
    }
    if (!clipboard.Selection.Proxy || clipboard.Selection.Mime == nullptr)
    {
        return Fail(Failure::kClipboard);
    }
    std::array<int, 2> fds{};
    if (pipe2(fds.data(), O_CLOEXEC) < 0)
    {
        return FailErrno(Failure::kClipboard, errno);
    }
    const ClipboardFd reader{fds.front()};
    if (const ClipboardFd writer{fds.back()}; NonBlocking(reader.Get()))
    {
        wl_data_offer_receive(clipboard.Selection.Proxy.get(), clipboard.Selection.Mime, writer.Get());
    }
    else
    {
        return FailErrno(Failure::kClipboard, errno);
    }
    const auto deadline = ClipboardClock::now() + kReadTimeout;
    if (auto sent = Flush(State->Native.Connection.get(), deadline); !sent)
    {
        return std::unexpected(sent.error());
    }
    // 只等对端写入管道，避免在 ImGui 读取回调内分派窗口事件。
    return ReceiveClipboard(reader.Get(), deadline);
}

Status Window::WriteClipboard(std::string_view text)
{
    using namespace detail;
    if (auto ready = State->CheckIdle(); !ready)
    {
        return ready;
    }
    auto& clipboard = State->Clipboard;
    if (!State->Native.Surface)
    {
        return Fail(Failure::kClosed);
    }
    if (!clipboard.Device)
    {
        return Fail(Failure::kUnsupported);
    }
    if (!clipboard.Serial || !State->KeyboardEntered)
    {
        return Fail(Failure::kClipboard);
    }
    if (text.size() > kMaxClipboardBytes || !ValidText(text))
    {
        return Fail(Failure::kInvalidArgument);
    }
    auto* source = wl_data_device_manager_create_data_source(clipboard.Manager.get());
    decltype(clipboard.Source) pending{source, wl_data_source_destroy};
    if (!pending || wl_data_source_add_listener(source, &kSourceEvents, &clipboard) < 0)
    {
        return Fail(Failure::kClipboard);
    }
    wl_data_source_offer(source, kUtf8Mime);
    wl_data_source_offer(source, kPlainMime);
    wl_data_device_set_selection(clipboard.Device.get(), source, *clipboard.Serial);
    clipboard.Owned = std::make_shared<const std::string>(text);
    clipboard.Source = std::move(pending);
    return {};
}
} // namespace pg::window
