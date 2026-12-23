#include "NativeView.h"
#include "WindowState.h"

#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <pointer-constraints-unstable-v1-client-protocol.h>
#include <relative-pointer-unstable-v1-client-protocol.h>
#include <string_view>
#include <utility>
#include <variant>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-cursor.h>
#include <wayland-util.h>

namespace pg::window::detail
{
namespace
{
[[nodiscard]] const char* CursorName(CursorShape shape) noexcept
{
    using enum CursorShape;
    switch (shape)
    {
    case kArrow:
        return "left_ptr";
    case kText:
        return "xterm";
    case kHand:
        return "hand2";
    case kResizeHorizontal:
        return "sb_h_double_arrow";
    case kResizeVertical:
        return "sb_v_double_arrow";
    case kResizeNwSe:
        return "nwse-resize";
    case kResizeNeSw:
        return "nesw-resize";
    case kForbidden:
        return "not-allowed";
    }
    return nullptr;
}

[[nodiscard]] float Logical(wl_fixed_t value) noexcept { return static_cast<float>(wl_fixed_to_double(value)); }

[[nodiscard]] WindowState* EnteredPointer(void* data, const wl_pointer* pointer)
{
    auto& state = *static_cast<WindowState*>(data);
    return state.Native.Pointer.get() == pointer && state.Pointer.EnterSerial ? &state : nullptr;
}

constexpr wl_pointer_listener kPointerEvents{
    .enter =
        [](void* data, wl_pointer* pointer, std::uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y)
    {
        auto& state = *static_cast<WindowState*>(data);
        if (state.Native.Pointer.get() != pointer || state.Native.Surface.get() != surface)
        {
            return;
        }
        state.Pointer.EnterSerial = serial;
        state.Events.Record(state.UpdateCursor());
        state.DispatchPointer(PointerPosition{{.X = Logical(x), .Y = Logical(y)}});
    },
    .leave =
        [](void* data, wl_pointer* pointer, std::uint32_t, wl_surface* surface)
    {
        if (auto* state = EnteredPointer(data, pointer); state != nullptr && state->Native.Surface.get() == surface)
        {
            state->LeavePointer();
        }
    },
    .motion =
        [](void* data, wl_pointer* pointer, std::uint32_t, wl_fixed_t x, wl_fixed_t y)
    {
        if (auto* state = EnteredPointer(data, pointer); state != nullptr && !state->Events.Actual.Relative)
        {
            state->DispatchPointer(PointerPosition{{.X = Logical(x), .Y = Logical(y)}});
        }
    },
    .button =
        [](void* data, wl_pointer* pointer, std::uint32_t serial, std::uint32_t, std::uint32_t button,
           std::uint32_t action)
    {
        if (auto* state = EnteredPointer(data, pointer); state != nullptr)
        {
            state->Clipboard.Serial = serial;
            state->DispatchPointer(PointerButton{.Code = button, .Down = action == WL_POINTER_BUTTON_STATE_PRESSED});
        }
    },
    .axis =
        [](void* data, wl_pointer* pointer, std::uint32_t, std::uint32_t axis, wl_fixed_t distance)
    {
        auto* state = EnteredPointer(data, pointer);
        if (auto* scroll = state != nullptr ? state->ScrollAxis(axis) : nullptr)
        {
            scroll->Distance += Logical(distance);
            if (wl_pointer_get_version(pointer) < WL_POINTER_FRAME_SINCE_VERSION)
            {
                state->FlushPointerScroll();
            }
        }
    },
    .frame =
        [](void* data, wl_pointer* pointer)
    {
        if (auto* state = EnteredPointer(data, pointer))
        {
            state->FlushPointerScroll();
        }
    },
    .axis_source = [](void*, wl_pointer*, std::uint32_t) {},
    .axis_stop = [](void*, wl_pointer*, std::uint32_t, std::uint32_t) {},
    .axis_discrete =
        [](void* data, wl_pointer* pointer, std::uint32_t axis, std::int32_t steps)
    {
        auto* state = EnteredPointer(data, pointer);
        if (auto* scroll = state != nullptr ? state->ScrollAxis(axis) : nullptr)
        {
            scroll->Steps = scroll->Steps.value_or(0) + steps;
        }
    },
    .axis_value120 =
        [](void* data, wl_pointer* pointer, std::uint32_t axis, std::int32_t value)
    {
        auto* state = EnteredPointer(data, pointer);
        if (auto* scroll = state != nullptr ? state->ScrollAxis(axis) : nullptr)
        {
            scroll->Value120 = scroll->Value120.value_or(0) + value;
        }
    },
#ifdef WL_POINTER_AXIS_RELATIVE_DIRECTION_SINCE_VERSION
    .axis_relative_direction = [](void*, wl_pointer*, std::uint32_t, std::uint32_t) {},
#endif
};

template <typename Proxy>
[[nodiscard]] std::uint32_t ObjectId(Proxy* object) noexcept
{
    // Wayland 的 C API 要求将生成协议代理转回 wl_proxy。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return wl_proxy_get_id(reinterpret_cast<wl_proxy*>(object));
}

template <auto Member, bool Active>
void ConstraintEvent(void* data, auto* proxy)
{
    auto& state = *static_cast<WindowState*>(data);
    if ((state.Native.*Member).get() == proxy)
    {
        state.ObservePointerConstraint(ObjectId(proxy), Active);
    }
}

constexpr zwp_confined_pointer_v1_listener kConfinedEvents{
    .confined = ConstraintEvent<&WaylandObjects::Confined, true>,
    .unconfined = ConstraintEvent<&WaylandObjects::Confined, false>,
};

constexpr zwp_locked_pointer_v1_listener kLockedEvents{
    .locked = ConstraintEvent<&WaylandObjects::Locked, true>,
    .unlocked = ConstraintEvent<&WaylandObjects::Locked, false>,
};

constexpr zwp_relative_pointer_v1_listener kRelativeEvents{
    .relative_motion =
        [](void* data, zwp_relative_pointer_v1* proxy, std::uint32_t, std::uint32_t, wl_fixed_t, wl_fixed_t,
           wl_fixed_t rawX, wl_fixed_t rawY)
    {
        auto& state = *static_cast<WindowState*>(data);
        if (state.Native.Relative.get() == proxy && state.Events.Actual.Relative && (rawX != 0 || rawY != 0))
        {
            state.DispatchPointer(PointerRelative{{.X = Logical(rawX), .Y = Logical(rawY)}});
        }
    },
};
} // namespace

const wl_pointer_listener& PointerCallbacks() noexcept { return kPointerEvents; }

void WindowState::BindPointerGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface)
{
    if (!Native.Shm && interface == wl_shm_interface.name)
    {
        Native.Shm.reset(static_cast<wl_shm*>(wl_registry_bind(registry, name, &wl_shm_interface, 1)));
    }
    else if (!Native.Constraints && interface == zwp_pointer_constraints_v1_interface.name)
    {
        Native.Constraints = {static_cast<zwp_pointer_constraints_v1*>(
                                  wl_registry_bind(registry, name, &zwp_pointer_constraints_v1_interface, 1)),
                              zwp_pointer_constraints_v1_destroy};
    }
    else if (!Native.RelativeManager && interface == zwp_relative_pointer_manager_v1_interface.name)
    {
        Native.RelativeManager = {static_cast<zwp_relative_pointer_manager_v1*>(
                                      wl_registry_bind(registry, name, &zwp_relative_pointer_manager_v1_interface, 1)),
                                  zwp_relative_pointer_manager_v1_destroy};
    }
}

void WindowState::UpdatePointerCapability(bool available)
{
    if (!available)
    {
        const bool removed = Native.Pointer != nullptr;
        FlushPointerScroll();
        Pointer.EnterSerial.reset();
        RevokePointer(true);
        Native.Pointer.reset();
        if (removed)
        {
            DispatchPointer(PointerRemoved{});
        }
    }
    else if (!Native.Pointer && Native.Seat && Events.Sink != nullptr)
    {
        Native.Pointer.reset(wl_seat_get_pointer(Native.Seat.get()));
        if (!Native.Pointer || wl_pointer_add_listener(Native.Pointer.get(), &PointerCallbacks(), this) < 0)
        {
            Native.Pointer.reset();
            Events.Record(Fail(Failure::kRegistry));
            return;
        }
        DispatchPointer(PointerAdded{});
    }
}

void WindowState::DispatchPointer(PointerSample sample)
{
    const auto* button = std::get_if<PointerButton>(&sample);
    // 暂停时仍交付真实释放，清理 Input 中已有的设备状态。
    const bool cleanup = (button != nullptr && !button->Down) || std::holds_alternative<PointerRemoved>(sample) ||
                         std::holds_alternative<PointerAdded>(sample) || std::holds_alternative<PointerScroll>(sample);
    if (Events.SeatName && (!Events.Actual.Minimized || cleanup))
    {
        Events.DispatchSeat({
            .Seat = *Events.SeatName,
            .Capabilities = SeatCapabilities,
            .Pointer = sample,
            .Actual = Events.Actual,
            .Time = KeyboardClock::now(),
        });
    }
}

PointerAxis* WindowState::ScrollAxis(std::uint32_t axis)
{
    if (Events.Actual.Minimized ||
        (axis != WL_POINTER_AXIS_HORIZONTAL_SCROLL && axis != WL_POINTER_AXIS_VERTICAL_SCROLL))
    {
        return nullptr;
    }
    if (!Pointer.Scroll)
    {
        Pointer.Scroll.emplace();
        DispatchPointer(PointerScrollBegin{});
    }
    return axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL ? &Pointer.Scroll->Horizontal : &Pointer.Scroll->Vertical;
}

void WindowState::FlushPointerScroll()
{
    if (const auto scroll = std::exchange(Pointer.Scroll, std::nullopt))
    {
        DispatchPointer(*scroll);
    }
}

void WindowState::LeavePointer()
{
    FlushPointerScroll();
    Pointer.EnterSerial.reset();
    RevokePointer(true);
}

Capabilities WindowState::PointerSupported() const noexcept
{
    return {
        .Capture = Native.Constraints != nullptr,
        .Relative = Native.Constraints != nullptr && Native.RelativeManager != nullptr,
        .Cursor = Native.Shm != nullptr,
    };
}

Status WindowState::UpdateCursor()
{
    if (!Pointer.EnterSerial || !Native.Pointer)
    {
        return {};
    }
    auto* pointer = Native.Pointer.get();
    if (!Pointer.Visible || Events.Actual.Relative)
    {
        wl_pointer_set_cursor(pointer, *Pointer.EnterSerial, nullptr, 0, 0);
        return {};
    }
    if (!Native.Shm)
    {
        return {};
    }
    constexpr int kCursorSize = 24;
    constexpr float kMaxCursorScale = 8;
    const auto themeScale =
        wl_compositor_get_version(Native.Compositor.get()) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION
            ? static_cast<int>(std::ceil(std::clamp(Events.Actual.Scale, 1.0F, kMaxCursorScale)))
            : 1;
    auto entry = Native.CursorThemes.find(themeScale);
    if (entry == Native.CursorThemes.end())
    {
        // 切换输出时保留旧主题，合成器可能仍在读取之前附加的 buffer。
        entry = Native.CursorThemes
                    .try_emplace(themeScale, wl_cursor_theme_load(nullptr, kCursorSize * themeScale, Native.Shm.get()),
                                 wl_cursor_theme_destroy)
                    .first;
        if (!entry->second)
        {
            Native.CursorThemes.erase(entry);
            return Fail(Failure::kPointer);
        }
    }
    if (!Native.CursorSurface)
    {
        Native.CursorSurface.reset(wl_compositor_create_surface(Native.Compositor.get()));
    }
    const auto* cursor = wl_cursor_theme_get_cursor(entry->second.get(), CursorName(Pointer.Shape));
    if (cursor == nullptr)
    {
        cursor = wl_cursor_theme_get_cursor(entry->second.get(), "left_ptr");
    }
    if (!Native.CursorSurface || cursor == nullptr || cursor->image_count == 0)
    {
        return Fail(Failure::kPointer);
    }
    auto* image = *cursor->images;
    auto* buffer = wl_cursor_image_get_buffer(image);
    if (buffer == nullptr)
    {
        return Fail(Failure::kPointer);
    }
    auto* surface = Native.CursorSurface.get();
    // 某些主题返回与请求尺寸不同的图像。Wayland 要求 buffer 尺寸可被整数比例整除。
    const auto width = static_cast<int>(image->width);
    const auto height = static_cast<int>(image->height);
    const int scale = width % themeScale == 0 && height % themeScale == 0 ? themeScale : 1;
    wl_pointer_set_cursor(pointer, *Pointer.EnterSerial, surface, static_cast<int>(image->hotspot_x) / scale,
                          static_cast<int>(image->hotspot_y) / scale);
    if (wl_surface_get_version(surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
    {
        wl_surface_set_buffer_scale(surface, scale);
    }
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, width / scale, height / scale);
    wl_surface_commit(surface);
    return {};
}

bool WindowState::CreatePointerConstraint()
{
    auto* manager = Native.Constraints.get();
    auto* surface = Native.Surface.get();
    auto* pointer = Native.Pointer.get();
    constexpr auto kOneShot = ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT;
    if (Pointer.WantRelative)
    {
        Native.Locked = {zwp_pointer_constraints_v1_lock_pointer(manager, surface, pointer, nullptr, kOneShot),
                         zwp_locked_pointer_v1_destroy};
        Native.Relative = {zwp_relative_pointer_manager_v1_get_relative_pointer(Native.RelativeManager.get(), pointer),
                           zwp_relative_pointer_v1_destroy};
        if (!Native.Locked || !Native.Relative ||
            zwp_locked_pointer_v1_add_listener(Native.Locked.get(), &kLockedEvents, this) < 0 ||
            zwp_relative_pointer_v1_add_listener(Native.Relative.get(), &kRelativeEvents, this) < 0)
        {
            return false;
        }
        Pointer.ConstraintId = ObjectId(Native.Locked.get());
    }
    else
    {
        Native.Confined = {zwp_pointer_constraints_v1_confine_pointer(manager, surface, pointer, nullptr, kOneShot),
                           zwp_confined_pointer_v1_destroy};
        if (!Native.Confined || zwp_confined_pointer_v1_add_listener(Native.Confined.get(), &kConfinedEvents, this) < 0)
        {
            return false;
        }
        Pointer.ConstraintId = ObjectId(Native.Confined.get());
    }
    return true;
}

void WindowState::DropPointerConstraint()
{
    Pointer.ConstraintId = 0;
    Native.Relative.reset();
    Native.Locked.reset();
    Native.Confined.reset();
    Events.Actual.Relative = false;
    Events.Actual.Captured = false;
}

void WindowState::FinishPointerRequests()
{
    if (Events.Actual.Captured == Pointer.WantCapture)
    {
        Events.Confirm(std::exchange(Pointer.CaptureToken, 0), Outcome::kSucceeded);
    }
    if (Events.Actual.Relative == Pointer.WantRelative)
    {
        Events.Confirm(std::exchange(Pointer.RelativeToken, 0), Outcome::kSucceeded);
    }
}

void WindowState::RevokePointer(bool notify)
{
    const bool lost = Pointer.ConstraintId != 0;
    const bool restoreCursor = Events.Actual.Relative;
    DropPointerConstraint();
    Pointer.WantCapture = false;
    Pointer.WantRelative = false;
    if (notify && lost)
    {
        // 先撤销 Application 的授权，再交付仍在途的回执。
        Events.Notify(EventKind::kCaptureLost);
    }
    Events.Confirm(std::exchange(Pointer.CaptureToken, 0), Outcome::kFailed);
    Events.Confirm(std::exchange(Pointer.RelativeToken, 0), Outcome::kFailed);
    if (restoreCursor)
    {
        Pointer.Visible = true;
        Events.Record(UpdateCursor());
    }
}

void WindowState::ObservePointerConstraint(std::uint32_t id, bool active)
{
    if (id == 0 || Pointer.ConstraintId != id)
    {
        return;
    }
    if (!active)
    {
        RevokePointer(true);
        return;
    }
    Events.Actual.Captured = Pointer.WantCapture;
    Events.Actual.Relative = Pointer.WantRelative;
    Events.Record(UpdateCursor());
    FinishPointerRequests();
}

Status WindowState::ApplyPointer(std::uint64_t token, const Control& control)
{
    const auto* capture = std::get_if<Capture>(&control);
    const auto caps = PointerSupported();
    if (capture != nullptr ? !caps.Capture : !caps.Relative)
    {
        Events.Confirm(token, Outcome::kUnsupported);
        return token != 0 ? Events.TakeResult() : Fail(Failure::kUnsupported);
    }
    const bool enabled = capture != nullptr ? capture->Enabled : std::get<RelativeMouse>(control).Enabled;
    if (enabled && (!Events.Actual.Focused || Events.Actual.Minimized || !Pointer.EnterSerial || !Native.Pointer))
    {
        Events.Confirm(token, Outcome::kFailed);
        return token != 0 ? Events.TakeResult() : Fail(Failure::kPointer);
    }

    const bool hadLock = Pointer.WantRelative;
    const bool wasRelative = Events.Actual.Relative;
    auto& pending = capture != nullptr ? Pointer.CaptureToken : Pointer.RelativeToken;
    auto& wanted = capture != nullptr ? Pointer.WantCapture : Pointer.WantRelative;
    if (wanted != enabled || (pending != token && token != 0))
    {
        Events.Confirm(std::exchange(pending, 0), Outcome::kFailed);
    }
    if (token != 0)
    {
        pending = token;
    }
    wanted = enabled;
    if (!Pointer.WantCapture && !Pointer.WantRelative)
    {
        DropPointerConstraint();
    }
    else if (Pointer.ConstraintId == 0 || hadLock != Pointer.WantRelative)
    {
        // 同一 surface 与 pointer 上只能有一个约束，先销毁旧对象。
        DropPointerConstraint();
        if (!CreatePointerConstraint())
        {
            RevokePointer(false);
            if (wasRelative)
            {
                Pointer.Visible = true;
                Events.Record(UpdateCursor());
            }
            return token != 0 ? Events.TakeResult() : Fail(Failure::kPointer);
        }
    }
    else if (Events.Actual.Relative)
    {
        // 同一个已激活的锁也满足捕获。切换 Capture 无须重建锁。
        Events.Actual.Captured = Pointer.WantCapture;
    }
    if (wasRelative && !Events.Actual.Relative)
    {
        Pointer.Visible = true;
        Events.Record(UpdateCursor());
    }
    FinishPointerRequests();
    return Events.TakeResult();
}

Status NativeView::CancelPendingPointer(bool capture, bool relative) const
{
    if (State == nullptr)
    {
        return {};
    }
    if (auto ready = State->CheckIdle(); !ready)
    {
        return ready;
    }
    Status result;
    if (capture && State->Pointer.WantCapture)
    {
        result = State->ApplyPointer(0, Capture{false});
    }
    if (relative && State->Pointer.WantRelative)
    {
        const auto released = State->ApplyPointer(0, RelativeMouse{false});
        if (result)
        {
            result = released;
        }
    }
    if (relative && !State->Pointer.Visible)
    {
        State->Pointer.Visible = true;
        State->Events.Record(State->UpdateCursor());
    }
    const auto dispatched = State->Events.TakeResult();
    return result ? dispatched : result;
}
} // namespace pg::window::detail

namespace pg::window
{
Status Window::SetCursor(CursorShape shape, bool visible)
{
    if (auto ready = State->CheckIdle(); !ready)
    {
        return ready;
    }
    if (!State->Native.Connection)
    {
        return detail::Fail(detail::Failure::kClosed);
    }
    if (detail::CursorName(shape) == nullptr)
    {
        return detail::Fail(detail::Failure::kInvalidArgument);
    }
    if (!State->PointerSupported().Cursor)
    {
        return detail::Fail(detail::Failure::kUnsupported);
    }
    State->Pointer.Shape = shape;
    State->Pointer.Visible = visible;
    return State->UpdateCursor();
}
} // namespace pg::window
