#pragma once

#include <PanguApplicationExport.h>
#include <Result.h>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>

namespace pg::app
{
struct SetTitle
{
    std::string Title;
};
struct SetContentSize
{
    std::uint32_t Width{};
    std::uint32_t Height{};
};
struct SetDisplayMode
{
    bool Borderless{};
};
struct SetMouseCapture
{
    bool Enabled{};
};
struct SetRelativeMouse
{
    bool Enabled{};
};
struct ExitGame
{
};
using WindowCommand =
    std::variant<SetTitle, SetContentSize, SetDisplayMode, SetMouseCapture, SetRelativeMouse, ExitGame>;

enum class RequestState : std::uint8_t
{
    kPending,
    kSucceeded,
    kRejected,
    kUnsupported,
    kFailed,
    kCanceled,
};

enum class WindowSubmitError : std::uint8_t
{
    kUnbound = 1,
    kIdExhausted,
};
inline constexpr auto kWindowSubmitDomain = ErrorDomainId::Constant<0x70672e77696e7271ULL>();

namespace detail
{
class RequestQueue;
struct RequestQueueState;
struct RequestResult;
} // namespace detail

class PG_APPLICATION_API WindowRequest final
{
public:
    [[nodiscard]] std::uint64_t Id() const noexcept;
    [[nodiscard]] RequestState State() const noexcept;
    [[nodiscard]] std::string Diagnostic() const;

private:
    friend class WindowRequests;
    explicit WindowRequest(std::shared_ptr<detail::RequestResult> result);
    std::shared_ptr<detail::RequestResult> Result;
};

class PG_APPLICATION_API WindowRequests final
{
public:
    WindowRequests() = default;
    [[nodiscard]] Result<WindowRequest> Submit(WindowCommand command) const;

private:
    friend class detail::RequestQueue;
    WindowRequests(std::shared_ptr<detail::RequestQueueState> queue, std::uint64_t session);
    std::shared_ptr<detail::RequestQueueState> Queue;
    std::uint64_t Session{};
};
} // namespace pg::app
