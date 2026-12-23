#pragma once

#include "Clipboard.h"
#include "Configuration.h"
#include "NativeView.h"
#include "TextInput.h"
#include <Error.h>
#include <PanguWindowExport.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <expected>
#include <libdecor.h>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;
struct wp_viewport;
struct wp_viewporter;
struct wl_cursor_theme;
struct zwp_pointer_constraints_v1;
struct zwp_confined_pointer_v1;
struct zwp_locked_pointer_v1;
struct zwp_relative_pointer_manager_v1;
struct zwp_relative_pointer_v1;
struct zwp_text_input_manager_v3;
struct zwp_text_input_v3;

namespace pg::window::detail
{
enum class Failure : std::uint8_t
{
    kWrongThread = 1,
    kBusy,
    kClosed,
    kInvalidArgument,
    kConnect,
    kRegistry,
    kDispatch,
    kDecoration,
    kScaleOverflow,
    kPointer,
    kUnsupported,
    kTextInputUnavailable,
    kClipboard,
    kDialog,
};

inline constexpr auto kWaylandErrorDomain = ErrorDomainId::Constant<0x70672e7761796cULL>();

[[nodiscard]] inline std::unexpected<Error> Fail(Failure code)
{
    return std::unexpected(Error{kWaylandErrorDomain, static_cast<std::uint32_t>(code)});
}

[[nodiscard]] inline std::unexpected<Error> Fail(Failure code, NativeErrorCode native)
{
    return std::unexpected(Error{kWaylandErrorDomain, static_cast<std::uint32_t>(code), native});
}

[[nodiscard]] inline std::unexpected<Error> FailErrno(Failure code, int native)
{
    constexpr NativeErrorSourceId kErrno{0x6572726e6fULL};
    return native == 0 ? Fail(code) : Fail(code, {.Source = kErrno, .Value = native});
}

struct WindowEvents
{
    EventSink* Sink{};
    NativeEventSink* NativeSink{};
    Metrics Actual;
    std::optional<std::uint32_t> SeatName;
    Status DispatchResult;

    void Record(Status result)
    {
        if (DispatchResult && !result)
        {
            DispatchResult = result;
        }
    }

    void Notify(EventKind kind, std::optional<Confirmation> ack = std::nullopt)
    {
        if (Sink != nullptr)
        {
            Record(Sink->OnWindow({
                .NativeGeneration = Actual.Id,
                .Actual = Actual,
                .Kind = kind,
                .Timestamp = std::chrono::steady_clock::now(),
                .Ack = ack,
            }));
        }
    }

    void Confirm(std::uint64_t token, Outcome outcome)
    {
        if (token != 0)
        {
            Notify(EventKind::kConfirmation, Confirmation{.Token = token, .Actual = Actual, .Outcome = outcome});
        }
    }

    [[nodiscard]] bool RemoveSeat(std::uint32_t name)
    {
        if (SeatName != name)
        {
            return false;
        }
        SeatName.reset();
        return true;
    }

    void DispatchSeat(const NativeMessage& message)
    {
        if (SeatName == message.Seat && NativeSink != nullptr)
        {
            Record(NativeSink->OnMessage(message));
        }
    }

    [[nodiscard]] Status TakeResult() { return std::exchange(DispatchResult, {}); }
};

template <auto Destroy>
struct WaylandDeleter
{
    void operator()(auto* object) const noexcept { Destroy(object); }
};

struct SeatDeleter
{
    void operator()(wl_seat* seat) const noexcept
    {
        if (wl_seat_get_version(seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
        {
            wl_seat_release(seat);
        }
        else
        {
            wl_seat_destroy(seat);
        }
    }
};

struct KeyboardDeleter
{
    void operator()(wl_keyboard* keyboard) const noexcept
    {
        if (wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
        {
            wl_keyboard_release(keyboard);
        }
        else
        {
            wl_keyboard_destroy(keyboard);
        }
    }
};

struct PointerDeleter
{
    void operator()(wl_pointer* pointer) const noexcept
    {
        if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
        {
            wl_pointer_release(pointer);
        }
        else
        {
            wl_pointer_destroy(pointer);
        }
    }
};

struct OutputDeleter
{
    void operator()(wl_output* output) const noexcept
    {
        if (wl_output_get_version(output) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
        {
            wl_output_release(output);
        }
        else
        {
            wl_output_destroy(output);
        }
    }
};

struct WindowOutput
{
    std::unique_ptr<wl_output, OutputDeleter> Proxy;
    std::int32_t Scale{1};
    bool Entered{};
};

template <typename T>
using ProtocolObject = std::unique_ptr<T, void (*)(T*)>;

struct WaylandObjects
{
    // 成员逆序释放，装饰 frame 和 surface 必须早于 libdecor context 销毁。
    std::unique_ptr<wl_display, WaylandDeleter<wl_display_disconnect>> Connection;
    std::unique_ptr<wl_registry, WaylandDeleter<wl_registry_destroy>> Registry;
    std::unique_ptr<wl_compositor, WaylandDeleter<wl_compositor_destroy>> Compositor;
    std::unique_ptr<wl_shm, WaylandDeleter<wl_shm_destroy>> Shm;
    std::unique_ptr<libdecor, WaylandDeleter<libdecor_unref>> Decorations;
    ProtocolObject<wp_viewporter> Viewporter{nullptr, nullptr};
    ProtocolObject<wp_fractional_scale_manager_v1> FractionalManager{nullptr, nullptr};
    std::unique_ptr<wl_surface, WaylandDeleter<wl_surface_destroy>> Surface;
    ProtocolObject<wp_viewport> Viewport{nullptr, nullptr};
    ProtocolObject<wp_fractional_scale_v1> Fractional{nullptr, nullptr};
    std::unique_ptr<libdecor_frame, WaylandDeleter<libdecor_frame_unref>> Frame;
    std::unique_ptr<wl_callback, WaylandDeleter<wl_callback_destroy>> FrameCallback;
    std::unique_ptr<wl_seat, SeatDeleter> Seat;
    std::unique_ptr<wl_keyboard, KeyboardDeleter> Keyboard;
    std::unique_ptr<wl_pointer, PointerDeleter> Pointer;
    std::map<std::int32_t, ProtocolObject<wl_cursor_theme>> CursorThemes;
    std::unique_ptr<wl_surface, WaylandDeleter<wl_surface_destroy>> CursorSurface;
    ProtocolObject<zwp_pointer_constraints_v1> Constraints{nullptr, nullptr};
    ProtocolObject<zwp_relative_pointer_manager_v1> RelativeManager{nullptr, nullptr};
    ProtocolObject<zwp_confined_pointer_v1> Confined{nullptr, nullptr};
    ProtocolObject<zwp_locked_pointer_v1> Locked{nullptr, nullptr};
    ProtocolObject<zwp_relative_pointer_v1> Relative{nullptr, nullptr};
    ProtocolObject<zwp_text_input_manager_v3> TextManager{nullptr, nullptr};
    ProtocolObject<zwp_text_input_v3> TextInput{nullptr, nullptr};
};

struct PointerState
{
    std::optional<std::uint32_t> EnterSerial;
    std::optional<PointerScroll> Scroll;
    CursorShape Shape{CursorShape::kArrow};
    bool Visible{true};
    std::uint32_t ConstraintId{};
    bool WantCapture{};
    bool WantRelative{};
    std::uint64_t CaptureToken{};
    std::uint64_t RelativeToken{};
};

struct WindowState
{
    std::thread::id Owner{std::this_thread::get_id()};
    WindowEvents Events;
    WaylandObjects Native;
    PointerState Pointer;
    TextInputState Text;
    ClipboardState Clipboard;
    std::map<std::uint32_t, WindowOutput> Outputs;
    Extent WindowedContent;
    std::optional<ModeRequest> PendingMode;
    std::optional<Mode> TimedOutNativeMode;
    std::unique_ptr<wl_callback, WaylandDeleter<wl_callback_destroy>> ModeReversalSync;
    std::optional<std::uint32_t> FractionalScale;
    SurfaceScale PublishedScale;
    Extent AppliedDestination;
    std::int32_t AppliedBufferScale{1};
    std::optional<NativeMessage> PendingSeat;
    std::uint32_t SeatCapabilities{};
    bool KeyboardEntered{};
    std::uint64_t DecorationFailures{};
    bool HasShell{};
    bool Resizable{true};
    bool FloatingConfiguration{true};
    bool OutsideOutputs{};
    bool WarnedSuspensionUnavailable{};

    [[nodiscard]] Status CheckIdle() const;
    [[nodiscard]] Status Dispatch(std::chrono::milliseconds budget);
    PG_WINDOW_API void SetOutputEntered(WindowOutput& output, bool entered);
    [[nodiscard]] Status Create(const Settings& settings, Role role);
    [[nodiscard]] Status Release();
    [[nodiscard]] PG_WINDOW_API Extent ConfigurationContent(std::optional<Extent> suggested,
                                                            std::optional<libdecor_window_state> flags) const noexcept;
    [[nodiscard]] PG_WINDOW_API Status ValidateResize(Extent content) const;
    [[nodiscard]] PG_WINDOW_API Result<bool> BeginModeChange(std::uint64_t token, Mode mode,
                                                             std::chrono::steady_clock::time_point now);
    void FailModeChange();
    void FinishModeChange(Outcome outcome);
    void ConfirmModeIfReady();
    void ObserveConfiguredMode();
    [[nodiscard]] Status StartModeReversalSync();
    PG_WINDOW_API void ModeReversalSynced();
    PG_WINDOW_API void CheckModeTimeout(std::chrono::steady_clock::time_point now);
    PG_WINDOW_API void PublishConfiguration(Extent content, std::optional<libdecor_window_state> flags);
    PG_WINDOW_API void UpdateScale();
    void UpdateFramebuffer();
    void UpdateSeatCapabilities(std::uint32_t capabilities);
    PG_WINDOW_API void RemoveSeat(std::uint32_t name);
    void DispatchKeyboard(KeyboardSample sample);
    void BindTextGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface);
    [[nodiscard]] PG_WINDOW_API Status ConfigureTextInput(bool enabled, Point caret, float lineHeight);
    void UpdateTextInput();
    void ResetTextInput();
    void BindClipboardGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface,
                             std::uint32_t version);
    void AttachClipboard();
    PG_WINDOW_API void SetKeyboardEntered(bool entered);
    void BindPointerGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface);
    void UpdatePointerCapability(bool available);
    void DispatchPointer(PointerSample sample);
    [[nodiscard]] PointerAxis* ScrollAxis(std::uint32_t axis);
    void FlushPointerScroll();
    void LeavePointer();
    [[nodiscard]] Status UpdateCursor();
    [[nodiscard]] PG_WINDOW_API Capabilities PointerSupported() const noexcept;
    [[nodiscard]] PG_WINDOW_API Status ApplyPointer(std::uint64_t token, const Control& control);
    [[nodiscard]] bool CreatePointerConstraint();
    void FinishPointerRequests();
    void DropPointerConstraint();
    PG_WINDOW_API void RevokePointer(bool notify);
    PG_WINDOW_API void ObservePointerConstraint(std::uint32_t id, bool active);
    void SetSurfaceScale(std::int32_t bufferScale, Extent destination) const noexcept;
    [[nodiscard]] PG_WINDOW_API Status Present(Extent pixels, void* data, bool (*submit)(void*));

    [[nodiscard]] static constexpr wl_registry_listener RegistryCallbacks(decltype(wl_registry_listener::global) bind)
    {
        return {
            .global = bind,
            .global_remove =
                [](void* data, wl_registry*, std::uint32_t name)
            {
                auto& state = *static_cast<WindowState*>(data);
                state.RemoveSeat(name);
                if (const auto item = state.Outputs.find(name); item != state.Outputs.end())
                {
                    state.SetOutputEntered(item->second, false);
                    state.Outputs.erase(item);
                }
            },
        };
    }

    [[nodiscard]] static constexpr libdecor_frame_interface
    FrameCallbacks(decltype(libdecor_frame_interface::configure) configure)
    {
        libdecor_frame_interface events{};
        events.configure = configure;
        events.close = [](libdecor_frame*, void* data)
        { static_cast<WindowState*>(data)->Events.Notify(EventKind::kCloseRequested); };
        events.commit = [](libdecor_frame*, void* data)
        {
            if (auto* surface = static_cast<WindowState*>(data)->Native.Surface.get())
            {
                wl_surface_commit(surface);
            }
        };
        return events;
    }

    void RecordDecorationFailure(std::unexpected<Error> failure)
    {
        ++DecorationFailures;
        Events.Record(failure);
    }

    template <typename Commit>
        requires std::invocable<Commit&>
    void CommitConfiguration(Extent content, std::optional<libdecor_window_state> windowState, Commit commit)
    {
        const auto decorationFailures = DecorationFailures;
        commit();
        // 输入错误由事件泵返回。尺寸发布取决于本次 libdecor 提交是否成功。
        if (DecorationFailures != decorationFailures)
        {
            return;
        }
        PublishConfiguration(content, windowState);
    }
};

[[nodiscard]] PG_WINDOW_API const wl_pointer_listener& PointerCallbacks() noexcept;

// libdecor 的错误回调没有用户参数，只在同步原生调用期间绑定接收错误的窗口。
class DecorationDispatch final
{
public:
    explicit DecorationDispatch(WindowState& state) noexcept;
    ~DecorationDispatch();
    DecorationDispatch(const DecorationDispatch&) = delete;
    DecorationDispatch& operator=(const DecorationDispatch&) = delete;
    DecorationDispatch(DecorationDispatch&&) = delete;
    DecorationDispatch& operator=(DecorationDispatch&&) = delete;
};
} // namespace pg::window::detail
