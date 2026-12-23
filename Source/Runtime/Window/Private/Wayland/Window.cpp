#include "Configuration.h"
#include "NativeView.h"
#include "WindowState.h"
#include <Error.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <fractional-scale-v1-client-protocol.h>
#include <libdecor.h>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <viewporter-client-protocol.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <xdg-shell-client-protocol.h>

namespace pg::window::detail
{
namespace
{
[[nodiscard]] WindowState*& ActiveDecoration() noexcept
{
    static constinit thread_local WindowState* active{};
    return active;
}

[[nodiscard]] std::uint64_t NextWindowId() noexcept
{
    static constinit std::atomic<std::uint64_t> nextId{1};
    return nextId.fetch_add(1, std::memory_order_relaxed);
}

void DecorationError(libdecor* /*context*/, libdecor_error error, const char* /*message*/) noexcept
{
    constexpr NativeErrorSourceId kLibdecor{0x6c69626465636f72ULL};
    if (auto* state = ActiveDecoration())
    {
        state->RecordDecorationFailure(Fail(Failure::kDecoration, {.Source = kLibdecor, .Value = error}));
    }
}

// wl_seat_listener 的 C 回调签名使用可变 wl_seat 指针。
// NOLINTNEXTLINE(misc-const-correctness)
void SeatCapabilities(void* data, wl_seat* seat, std::uint32_t capabilities) noexcept
{
    auto& state = *static_cast<WindowState*>(data);
    if (state.Native.Seat.get() == seat && state.Events.SeatName)
    {
        state.UpdateSeatCapabilities(capabilities);
    }
}

[[nodiscard]] auto FindOutput(WindowState& state, const wl_output* proxy)
{
    return std::ranges::find_if(state.Outputs,
                                [proxy](const auto& entry) { return entry.second.Proxy.get() == proxy; });
}

void BindOutput(WindowState& state, wl_registry* registry, std::uint32_t name, std::uint32_t version)
{
    auto& output = state.Outputs.try_emplace(name).first->second;
    const auto supported = static_cast<std::uint32_t>(wl_output_interface.version);
    output.Proxy.reset(
        static_cast<wl_output*>(wl_registry_bind(registry, name, &wl_output_interface, std::min(version, supported))));
    static constexpr wl_output_listener kOutputEvents{
        .geometry = [](void*, wl_output*, int, int, int, int, int, const char*, const char*, int) {},
        .mode = [](void*, wl_output*, std::uint32_t, int, int, int) {},
        .done = [](void* data, wl_output*) { static_cast<WindowState*>(data)->UpdateScale(); },
        .scale =
            [](void* data, wl_output* proxy, int scale)
        {
            auto& window = *static_cast<WindowState*>(data);
            const auto item = FindOutput(window, proxy);
            if (item != window.Outputs.end())
            {
                item->second.Scale = std::max(1, scale);
            }
        },
        .name = [](void*, wl_output*, const char*) {},
        .description = [](void*, wl_output*, const char*) {},
    };
    if (!output.Proxy || wl_output_add_listener(output.Proxy.get(), &kOutputEvents, &state) < 0)
    {
        state.Outputs.erase(name);
        state.Events.Record(Fail(Failure::kRegistry));
    }
}

void BindGlobal(void* data, wl_registry* registry, std::uint32_t name, const char* interfaceName,
                std::uint32_t version) noexcept
{
    auto& state = *static_cast<WindowState*>(data);
    const std::string_view announced{interfaceName};
    if (!state.Native.Compositor && announced == wl_compositor_interface.name)
    {
        const auto supported = static_cast<std::uint32_t>(wl_compositor_interface.version);
        state.Native.Compositor.reset(static_cast<wl_compositor*>(
            wl_registry_bind(registry, name, &wl_compositor_interface, std::min(version, supported))));
    }
    else if (announced == xdg_wm_base_interface.name)
    {
        state.HasShell = true;
    }
    else if (announced == wl_output_interface.name)
    {
        BindOutput(state, registry, name, version);
    }
    else if (!state.Native.Viewporter && announced == wp_viewporter_interface.name)
    {
        state.Native.Viewporter = {
            static_cast<wp_viewporter*>(wl_registry_bind(registry, name, &wp_viewporter_interface, 1)),
            wp_viewporter_destroy};
    }
    else if (!state.Native.FractionalManager && announced == wp_fractional_scale_manager_v1_interface.name)
    {
        state.Native.FractionalManager = {static_cast<wp_fractional_scale_manager_v1*>(wl_registry_bind(
                                              registry, name, &wp_fractional_scale_manager_v1_interface, 1)),
                                          wp_fractional_scale_manager_v1_destroy};
    }
    else if (!state.Events.SeatName && announced == wl_seat_interface.name)
    {
        // 第 10 版可由 compositor 发送重复事件，本实现使用客户端定时。
        constexpr std::uint32_t kClientRepeatSeatVersion = 9;
        const auto supported =
            std::min(kClientRepeatSeatVersion, static_cast<std::uint32_t>(wl_seat_interface.version));
        state.Native.Seat.reset(
            static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, std::min(version, supported))));
        static constexpr wl_seat_listener kSeatEvents{
            .capabilities = SeatCapabilities,
            .name = [](void*, wl_seat*, const char*) {},
        };
        if (!state.Native.Seat || wl_seat_add_listener(state.Native.Seat.get(), &kSeatEvents, &state) < 0)
        {
            state.Events.Record(Fail(Failure::kRegistry));
            return;
        }
        state.Events.SeatName = name;
        state.AttachClipboard();
    }
    else
    {
        state.BindPointerGlobal(registry, name, announced);
    }
    state.BindTextGlobal(registry, name, announced);
    state.BindClipboardGlobal(registry, name, announced, version);
}

[[nodiscard]] Status DiscoverGlobals(WindowState& state)
{
    auto* display = state.Native.Connection.get();
    state.Native.Registry.reset(wl_display_get_registry(display));
    static constexpr auto kRegistryEvents = WindowState::RegistryCallbacks(BindGlobal);
    if (!state.Native.Registry || wl_registry_add_listener(state.Native.Registry.get(), &kRegistryEvents, &state) < 0)
    {
        return Fail(Failure::kRegistry);
    }
    bool synced = false;
    const std::unique_ptr<wl_callback, WaylandDeleter<wl_callback_destroy>> sync{wl_display_sync(display)};
    static constexpr wl_callback_listener kSynced{
        .done = [](void* data, wl_callback*, std::uint32_t) { *static_cast<bool*>(data) = true; },
    };
    if (!sync || wl_callback_add_listener(sync.get(), &kSynced, &synced) < 0)
    {
        return Fail(Failure::kRegistry);
    }
    constexpr std::chrono::seconds kDiscoveryBudget{2};
    const auto deadline = std::chrono::steady_clock::now() + kDiscoveryBudget;
    while (!synced)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            return FailErrno(Failure::kRegistry, ETIMEDOUT);
        }
        if (auto result = state.Dispatch(std::chrono::ceil<std::chrono::milliseconds>(deadline - now)); !result)
        {
            return result;
        }
    }
    return state.Native.Compositor && state.HasShell ? Status{} : Fail(Failure::kRegistry);
}

void SetOutputEntered(void* data, const wl_output* output, bool entered)
{
    auto& state = *static_cast<WindowState*>(data);
    const auto item = FindOutput(state, output);
    if (item != state.Outputs.end())
    {
        state.SetOutputEntered(item->second, entered);
    }
}

[[nodiscard]] Status ListenSurfaceScale(WindowState& state)
{
    auto* surface = state.Native.Surface.get();
    static constexpr wl_surface_listener kSurfaceEvents{
        .enter = [](void* data, wl_surface*, wl_output* output) { SetOutputEntered(data, output, true); },
        .leave = [](void* data, wl_surface*, wl_output* output) { SetOutputEntered(data, output, false); },
#ifdef WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION
        .preferred_buffer_scale = [](void*, wl_surface*, int) {},
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
#endif
    };
    if (wl_surface_add_listener(surface, &kSurfaceEvents, &state) < 0)
    {
        return Fail(Failure::kRegistry);
    }
    if (!state.Native.Viewporter || !state.Native.FractionalManager)
    {
        return {};
    }
    state.Native.Viewport = {wp_viewporter_get_viewport(state.Native.Viewporter.get(), surface), wp_viewport_destroy};
    state.Native.Fractional = {
        wp_fractional_scale_manager_v1_get_fractional_scale(state.Native.FractionalManager.get(), surface),
        wp_fractional_scale_v1_destroy};
    static constexpr wp_fractional_scale_v1_listener kFractionalEvents{
        .preferred_scale =
            [](void* data, wp_fractional_scale_v1*, std::uint32_t scale)
        {
            auto& window = *static_cast<WindowState*>(data);
            if (scale != 0)
            {
                window.FractionalScale = scale;
                window.UpdateScale();
            }
        },
    };
    if (!state.Native.Viewport || !state.Native.Fractional ||
        wp_fractional_scale_v1_add_listener(state.Native.Fractional.get(), &kFractionalEvents, &state) < 0)
    {
        return Fail(Failure::kRegistry);
    }
    return {};
}

void Configure(libdecor_frame* frame, libdecor_configuration* configuration, void* data) noexcept
{
    auto& state = *static_cast<WindowState*>(data);
    if (!state.WarnedSuspensionUnavailable)
    {
        auto* toplevel = libdecor_frame_get_xdg_toplevel(frame);
        if (toplevel == nullptr || xdg_toplevel_get_version(toplevel) < XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION)
        {
            std::fputs("Pangu Window (Wayland): 悬挂状态不可用，失焦不会暂停绘制。\n", stderr);
            state.WarnedSuspensionUnavailable = true;
        }
    }
    auto windowState = LIBDECOR_WINDOW_STATE_NONE;
    const auto flags = libdecor_configuration_get_window_state(configuration, &windowState) ? std::optional{windowState}
                                                                                            : std::nullopt;
    int width{};
    int height{};
    const bool hasSize = libdecor_configuration_get_content_size(configuration, frame, &width, &height);
    const auto content = state.ConfigurationContent(ContentSuggestion(hasSize, width, height), flags);
    if (!IsValidContentExtent(content))
    {
        state.Events.Record(Fail(Failure::kInvalidArgument));
        return;
    }
    const std::unique_ptr<libdecor_state, WaylandDeleter<libdecor_state_free>> size{
        libdecor_state_new(static_cast<int>(content.Width), static_cast<int>(content.Height))};
    if (!size)
    {
        state.Events.Record(Fail(Failure::kDecoration));
        return;
    }
    state.CommitConfiguration(content, flags, [&] { libdecor_frame_commit(frame, size.get(), configuration); });
}
} // namespace

NativeEventSink::~NativeEventSink() = default;

DecorationDispatch::DecorationDispatch(WindowState& state) noexcept { ActiveDecoration() = &state; }

DecorationDispatch::~DecorationDispatch() { ActiveDecoration() = nullptr; }

Status WindowState::CheckIdle() const
{
    if (Owner != std::this_thread::get_id())
    {
        return Fail(Failure::kWrongThread);
    }
    return ActiveDecoration() == nullptr ? Status{} : Fail(Failure::kBusy);
}

Status WindowState::Create(const Settings& settings, Role role)
{
    Native.Connection.reset(wl_display_connect(nullptr));
    if (!Native.Connection)
    {
        return FailErrno(Failure::kConnect, errno);
    }

    static constinit libdecor_interface kDecorationEvents = []
    {
        libdecor_interface events{};
        events.error = DecorationError;
        return events;
    }();
    Native.Decorations.reset(libdecor_new(Native.Connection.get(), &kDecorationEvents));
    if (auto result = Events.TakeResult(); !result)
    {
        return result;
    }
    if (!Native.Decorations)
    {
        return Fail(Failure::kDecoration);
    }
    if (auto result = DiscoverGlobals(*this); !result)
    {
        return result;
    }
    Native.Surface.reset(wl_compositor_create_surface(Native.Compositor.get()));
    if (!Native.Surface)
    {
        return Fail(Failure::kRegistry);
    }
    if (auto result = ListenSurfaceScale(*this); !result)
    {
        return result;
    }

    static constinit auto kFrameEvents = FrameCallbacks(Configure);
    auto* decor = Native.Decorations.get();
    auto* surface = Native.Surface.get();
    Native.Frame.reset(libdecor_decorate(decor, surface, &kFrameEvents, this));
    if (auto result = Events.TakeResult(); !result)
    {
        return result;
    }
    if (!Native.Frame)
    {
        return Fail(Failure::kDecoration);
    }
    WindowedContent = settings.Content;
    Resizable = settings.Resizable;
    auto* frame = Native.Frame.get();
    libdecor_frame_set_title(frame, settings.Title.c_str());
    libdecor_frame_set_app_id(frame, role == Role::kEditor ? "PanguEditor" : "PanguGame");
    if (!settings.Resizable)
    {
        libdecor_frame_unset_capabilities(frame, LIBDECOR_ACTION_RESIZE);
    }
    libdecor_frame_map(frame);
    if (settings.Display == Mode::kBorderless)
    {
        const auto change = BeginModeChange(0, settings.Display, std::chrono::steady_clock::now());
        if (!change)
        {
            return std::unexpected(change.error());
        }
        libdecor_frame_set_fullscreen(frame, nullptr);
    }
    return Events.TakeResult();
}

Status WindowState::Release()
{
    FlushPointerScroll();
    ResetTextInput();
    Text = {};
    Clipboard = {};
    // 原生资源释放过程中不再转发输入，清除句柄后再通知宿主。
    Events.NativeSink = nullptr;
    Pointer.EnterSerial.reset();
    RevokePointer(false);
    Events.SeatName.reset();
    PendingSeat.reset();
    SeatCapabilities = 0;
    KeyboardEntered = false;
    FailModeChange();
    TimedOutNativeMode.reset();
    Outputs.clear();
    OutsideOutputs = false;
    {
        const auto objects = std::exchange(Native, {});
    }
    if (Events.Actual.Id != 0)
    {
        Events.Actual.Framebuffer = {};
        Events.Notify(EventKind::kSurfaceInvalidated);
    }
    const auto result = Events.TakeResult();
    Events = {};
    WindowedContent = {};
    FractionalScale.reset();
    PublishedScale = {};
    AppliedDestination = {};
    AppliedBufferScale = 1;
    Pointer = {};
    HasShell = false;
    Resizable = true;
    FloatingConfiguration = true;
    WarnedSuspensionUnavailable = false;
    return result;
}
} // namespace pg::window::detail

namespace pg::window
{
Window::Window()
    : State(std::make_unique<detail::WindowState>())
{
}

Window::~Window()
{
    if (State->Native.Connection && !Close() && State->Native.Connection)
    {
        // 活跃回调或错误线程仍可引用原生对象时，不能继续析构。
        std::terminate();
    }
}

Status Window::Open(const Settings& settings, Role role, EventSink& sink)
{
    if (auto result = State->CheckIdle(); !result)
    {
        return result;
    }
    if (State->Native.Connection)
    {
        return detail::Fail(detail::Failure::kBusy);
    }
    if (!detail::IsValidContentExtent(settings.Content) || settings.Title.contains('\0') ||
        (settings.Display != Mode::kWindowed && settings.Display != Mode::kBorderless))
    {
        return detail::Fail(detail::Failure::kInvalidArgument);
    }
    const detail::DecorationDispatch dispatch(*State);
    if (auto result = State->Create(settings, role); !result)
    {
        [[maybe_unused]] const auto released = State->Release();
        return result;
    }
    State->Events.Actual.Id = detail::NextWindowId();
    State->Events.Sink = &sink;
    State->Events.NativeSink = dynamic_cast<detail::NativeEventSink*>(&sink);
    return {};
}

Status Window::Close()
{
    if (auto result = State->CheckIdle(); !result)
    {
        return result;
    }
    const detail::DecorationDispatch dispatch(*State);
    return State->Release();
}

Metrics Window::Current() const noexcept { return State->Events.Actual; }

detail::NativeView detail::BorrowNative(const Window& window) noexcept
{
    auto& state = *window.State;
    if (state.Events.Actual.Id == 0)
    {
        return {};
    }
    return {state.Native.Connection.get(), state.Native.Surface.get(), state};
}

bool detail::NativeView::WaitingForFrame() const noexcept
{
    return State != nullptr && State->Native.FrameCallback != nullptr;
}

bool detail::NativeView::OutsideOutputs() const noexcept { return State != nullptr && State->OutsideOutputs; }

Status detail::NativeView::Present(Extent pixels, void* data, bool (*submit)(void*)) const
{
    return State == nullptr ? Fail(Failure::kClosed) : State->Present(pixels, data, submit);
}
} // namespace pg::window
