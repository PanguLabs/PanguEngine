#include "NativeView.h"
#include <Error.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <sys/socket.h>
#include <vector>
#include <wayland-client-core.h>

#ifdef PG_WINDOW_WAYLAND_NATIVE_TEST
#include <algorithm>
#include <chrono>
#include <limits>
#include <memory>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client-protocol.h>
#else
#include "WindowState.h"
#include <array>
#include <cstdlib>
#include <optional>
// POSIX 的 setenv 和 unsetenv 由 stdlib.h 声明。
#include <stdlib.h> // NOLINT(modernize-deprecated-headers)
#include <unistd.h>
#include <wayland-client-protocol.h>
#endif

namespace pg::window
{
namespace
{
class RecordingSink final : public detail::NativeEventSink
{
public:
    [[nodiscard]] Status OnWindow(const WindowEvent& event) override
    {
        Events.push_back(event);
        return {};
    }

    [[nodiscard]] Status OnMessage(const detail::NativeMessage& message) override
    {
        Seats.push_back(message.Seat);
        return SeatResult;
    }

    std::vector<WindowEvent> Events;
    std::vector<std::uint32_t> Seats;
    Status SeatResult;
};

#ifdef PG_WINDOW_WAYLAND_NATIVE_TEST
constexpr std::chrono::milliseconds kPollBudget{16};

TEST(WaylandWindow, OpenClose)
{
    const Settings settings{.Title = "Wayland 生命周期", .Content = {.Width = 460, .Height = 310}};
    RecordingSink sink;
    Window window;
    ASSERT_TRUE(window.Open(settings, Role::kEditor, sink));
    const auto initial = window.Current();
    EXPECT_NE(initial.Id, 0U);
    EXPECT_EQ(initial.Framebuffer, Extent{});
    EXPECT_TRUE(sink.Events.empty());
    const auto view = detail::BorrowNative(window);
    ASSERT_NE(view.GetDisplay(), nullptr);
    EXPECT_NE(view.GetSurface(), nullptr);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    while ((window.Current().Framebuffer == Extent{} || sink.Seats.empty()) &&
           std::chrono::steady_clock::now() < deadline)
    {
        ASSERT_TRUE(window.Wait(kPollBudget));
    }
    EXPECT_EQ(window.Current().Content, settings.Content);
    EXPECT_NE(window.Current().Framebuffer, Extent{});
    EXPECT_FALSE(sink.Seats.empty());
    ASSERT_TRUE(window.Pump());
    const auto idle = std::chrono::steady_clock::now();
    ASSERT_TRUE(window.Wait(std::chrono::seconds{10}));
    EXPECT_LT(std::chrono::steady_clock::now() - idle, std::chrono::seconds{1});
    ASSERT_TRUE(window.Close());
    EXPECT_EQ(window.Current().Id, 0U);
    EXPECT_EQ(window.Current().Framebuffer, Extent{});
    EXPECT_EQ(detail::BorrowNative(window).GetDisplay(), nullptr);
    EXPECT_EQ(detail::BorrowNative(window).GetSurface(), nullptr);
    EXPECT_FALSE(window.Pump());
    EXPECT_TRUE(window.Close());

    ASSERT_TRUE(window.Open(settings, Role::kGame, sink));
    EXPECT_NE(window.Current().Id, initial.Id);
    ASSERT_TRUE(window.Close());
}

TEST(WaylandWindow, DisconnectedDisplay)
{
    RecordingSink sink;
    Window window;
    ASSERT_TRUE(window.Open(Settings{}, Role::kGame, sink));
    const auto view = detail::BorrowNative(window);
    ASSERT_NE(view.GetDisplay(), nullptr);
    ASSERT_EQ(shutdown(wl_display_get_fd(view.GetDisplay()), SHUT_RDWR), 0);

    const auto result = window.Wait(kPollBudget);
    ASSERT_FALSE(result);
    EXPECT_NE(result.error().Native().transform([](NativeErrorCode error) { return error.Value; }).value_or(0), 0);
    EXPECT_TRUE(window.Close());
}

void AttachTestBuffer(wl_shm& shared, const detail::NativeView& view, Extent pixels)
{
    constexpr int kBytesPerPixel = 4;
    const auto width = static_cast<int>(pixels.Width);
    const auto height = static_cast<int>(pixels.Height);
    const auto stride = width * kBytesPerPixel;
    const auto bytes = stride * height;
    const int fd = memfd_create("pangu-window-test", MFD_CLOEXEC);
    ASSERT_GE(fd, 0);
    const auto truncated = ftruncate(fd, bytes);
    const std::unique_ptr<wl_shm_pool, decltype(&wl_shm_pool_destroy)> pool{
        truncated == 0 ? wl_shm_create_pool(&shared, fd, bytes) : nullptr, wl_shm_pool_destroy};
    EXPECT_EQ(close(fd), 0);
    ASSERT_NE(pool, nullptr);
    const std::unique_ptr<wl_buffer, decltype(&wl_buffer_destroy)> buffer{
        wl_shm_pool_create_buffer(pool.get(), 0, width, height, stride, WL_SHM_FORMAT_XRGB8888), wl_buffer_destroy};
    ASSERT_NE(buffer, nullptr);
    struct Presentation
    {
        wl_surface* Surface;
        wl_buffer* Buffer;
    };
    Presentation presentation{.Surface = view.GetSurface(), .Buffer = buffer.get()};
    ASSERT_TRUE(view.Present(pixels, &presentation,
                             [](void* data)
                             {
                                 const auto& present = *static_cast<const Presentation*>(data);
                                 wl_surface_attach(present.Surface, present.Buffer, 0, 0);
                                 wl_surface_commit(present.Surface);
                                 return true;
                             }));
}

TEST(WaylandWindow, ApplyControls)
{
    RecordingSink sink;
    Window window;
    ASSERT_TRUE(window.Open(Settings{}, Role::kGame, sink));
    const auto expectAck = [&sink](std::uint64_t token, Outcome outcome)
    {
        const auto event = std::ranges::find_if(sink.Events, [token](const auto& candidate)
                                                { return candidate.Ack && candidate.Ack->Token == token; });
        ASSERT_NE(event, sink.Events.end());
        EXPECT_EQ(event->Ack.value_or(Confirmation{}).Outcome, outcome);
    };
    const auto waitFor = [&window](auto predicate) -> Status
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
        while (!predicate() && std::chrono::steady_clock::now() < deadline)
        {
            if (auto result = window.Wait(kPollBudget); !result)
            {
                return result;
            }
        }
        return {};
    };
    ASSERT_TRUE(waitFor([&window] { return window.Current().Content != Extent{}; }));
    ASSERT_NE(window.Current().Content, Extent{});
    constexpr Extent kWindowedSize{.Width = 510, .Height = 340};
    ASSERT_TRUE(window.Apply(11, std::string{"窗口控制测试"}));
    expectAck(11, Outcome::kSucceeded);
    ASSERT_TRUE(window.Apply(12, kWindowedSize));
    expectAck(12, Outcome::kSucceeded);
    EXPECT_EQ(window.Current().Content, kWindowedSize);
    constexpr auto kHuge = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
    ASSERT_TRUE(window.Apply(17, Extent{.Width = kHuge, .Height = kWindowedSize.Height}));
    expectAck(17, Outcome::kFailed);
    EXPECT_EQ(window.Current().Content, kWindowedSize);

    // 将真正的 buffer 提交给合成器，确保 xdg_toplevel 已映射并能完成全屏往返。
    const auto view = detail::BorrowNative(window);
    std::unique_ptr<wl_shm, decltype(&wl_shm_destroy)> shared{nullptr, wl_shm_destroy};
    std::unique_ptr<wl_registry, decltype(&wl_registry_destroy)> registry{wl_display_get_registry(view.GetDisplay()),
                                                                          wl_registry_destroy};
    static constexpr wl_registry_listener kSharedMemory{
        .global =
            [](void* data, wl_registry* source, std::uint32_t name, const char* interfaceName, std::uint32_t)
        {
            if (std::string_view{interfaceName} == wl_shm_interface.name)
            {
                auto& target = *static_cast<decltype(shared)*>(data);
                target.reset(static_cast<wl_shm*>(wl_registry_bind(source, name, &wl_shm_interface, 1)));
            }
        },
        .global_remove = [](void*, wl_registry*, std::uint32_t) {},
    };
    ASSERT_NE(registry, nullptr);
    ASSERT_EQ(wl_registry_add_listener(registry.get(), &kSharedMemory, &shared), 0);
    ASSERT_TRUE(waitFor([&shared] { return shared != nullptr; }));
    ASSERT_NE(shared, nullptr);
    EXPECT_FALSE(view.WaitingForFrame());
    ASSERT_NO_FATAL_FAILURE(AttachTestBuffer(*shared, view, window.Current().Framebuffer));
    ASSERT_TRUE(view.WaitingForFrame());
    ASSERT_TRUE(waitFor([&view] { return !view.WaitingForFrame(); }));
    ASSERT_FALSE(view.WaitingForFrame());

    ASSERT_TRUE(window.Apply(13, Mode::kBorderless));
    EXPECT_EQ(window.Current().Display, Mode::kWindowed);
    ASSERT_TRUE(window.Apply(14, kWindowedSize));
    expectAck(14, Outcome::kFailed);
    ASSERT_TRUE(waitFor([&window] { return window.Current().Display == Mode::kBorderless; }));
    ASSERT_EQ(window.Current().Display, Mode::kBorderless);
    expectAck(13, Outcome::kSucceeded);
    EXPECT_NE(window.Current().Content, kWindowedSize);
    ASSERT_NO_FATAL_FAILURE(AttachTestBuffer(*shared, view, window.Current().Framebuffer));

    ASSERT_TRUE(window.Apply(15, Mode::kWindowed));
    ASSERT_TRUE(waitFor([&window] { return window.Current().Display == Mode::kWindowed; }));
    ASSERT_EQ(window.Current().Display, Mode::kWindowed);
    expectAck(15, Outcome::kSucceeded);
    EXPECT_EQ(window.Current().Content, kWindowedSize);

    ASSERT_TRUE(waitFor([&view] { return !view.WaitingForFrame(); }));
    ASSERT_FALSE(view.WaitingForFrame());
    ASSERT_NO_FATAL_FAILURE(AttachTestBuffer(*shared, view, window.Current().Framebuffer));
    ASSERT_TRUE(view.WaitingForFrame());
    ASSERT_TRUE(window.Apply(16, Mode::kBorderless));
    shared.reset();
    registry.reset();
    ASSERT_TRUE(window.Close());
    ASSERT_GE(sink.Events.size(), 2U);
    EXPECT_EQ(sink.Events.back().Kind, EventKind::kSurfaceInvalidated);
    sink.Events.pop_back();
    const auto canceled = sink.Events.back().Ack.value_or(Confirmation{});
    EXPECT_EQ(canceled.Token, 16U);
    EXPECT_EQ(canceled.Outcome, Outcome::kFailed);
    ASSERT_TRUE(window.Open(Settings{}, Role::kGame, sink));
    EXPECT_FALSE(detail::BorrowNative(window).WaitingForFrame());
    ASSERT_TRUE(window.Close());
}
#else
class SavedEnvironment final
{
public:
    explicit SavedEnvironment(const char* name)
        : Name(name)
    {
        // CTest 在单个测试进程中修改并恢复环境，期间没有并发访问。
        // NOLINTNEXTLINE(concurrency-mt-unsafe)
        if (const char* value = std::getenv(Name))
        {
            Value = value;
        }
    }

    ~SavedEnvironment()
    {
        if (Value)
        {
            // NOLINTNEXTLINE(concurrency-mt-unsafe)
            setenv(Name, Value->c_str(), 1);
        }
        else
        {
            // NOLINTNEXTLINE(concurrency-mt-unsafe)
            unsetenv(Name);
        }
    }

    SavedEnvironment(const SavedEnvironment&) = delete;
    SavedEnvironment& operator=(const SavedEnvironment&) = delete;
    SavedEnvironment(SavedEnvironment&&) = delete;
    SavedEnvironment& operator=(SavedEnvironment&&) = delete;

private:
    const char* Name;
    std::optional<std::string> Value;
};

TEST(WaylandWindow, NoDisplay)
{
    const SavedEnvironment display("WAYLAND_DISPLAY");
    const SavedEnvironment socket("WAYLAND_SOCKET");
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    ASSERT_EQ(unsetenv("WAYLAND_SOCKET"), 0);
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    ASSERT_EQ(setenv("WAYLAND_DISPLAY", "/dev/null/pangu-wayland", 1), 0);
    RecordingSink sink;
    Window window;
    const Settings settings;
    const auto result = window.Open(settings, Role::kGame, sink);
    ASSERT_FALSE(result);
    EXPECT_NE(result.error().Native().transform([](NativeErrorCode error) { return error.Value; }).value_or(0), 0);
    EXPECT_EQ(detail::BorrowNative(window).GetDisplay(), nullptr);
    EXPECT_EQ(window.Current().Framebuffer, Extent{});
    EXPECT_TRUE(sink.Events.empty());
    EXPECT_TRUE(window.Close());
}

TEST(WaylandWindow, SeatRemoved)
{
    RecordingSink oldSink;
    RecordingSink newSink;
    detail::WindowState state;
    // 仅创建客户端 proxy，验证释放时无需运行合成器或分派连接。
    std::array<int, 2> sockets{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets.data()), 0);
    state.Native.Connection.reset(wl_display_connect_to_fd(sockets.front()));
    ASSERT_EQ(close(sockets.back()), 0);
    ASSERT_NE(state.Native.Connection, nullptr);
    state.Native.Registry.reset(wl_display_get_registry(state.Native.Connection.get()));
    ASSERT_NE(state.Native.Registry, nullptr);
    state.Native.Seat.reset(
        static_cast<wl_seat*>(wl_registry_bind(state.Native.Registry.get(), 12, &wl_seat_interface, 5)));
    ASSERT_NE(state.Native.Seat, nullptr);
    state.Events.Sink = &oldSink;
    state.Events.NativeSink = &oldSink;
    state.Events.SeatName = 12;
    state.PendingSeat = detail::NativeMessage{.Seat = 12, .Capabilities = 1};
    state.Events.DispatchSeat(*state.PendingSeat);
    ASSERT_EQ(oldSink.Seats, (std::vector<std::uint32_t>{12}));

    const auto registryEvents = detail::WindowState::RegistryCallbacks(nullptr);
    ASSERT_NE(registryEvents.global_remove, nullptr);
    registryEvents.global_remove(&state, state.Native.Registry.get(), 17);
    EXPECT_NE(state.Native.Seat, nullptr);
    EXPECT_TRUE(state.PendingSeat.has_value());
    registryEvents.global_remove(&state, state.Native.Registry.get(), 12);
    EXPECT_EQ(state.Native.Seat, nullptr);
    EXPECT_FALSE(state.PendingSeat.has_value());
    EXPECT_FALSE(state.Events.SeatName.has_value());
    state.Events.DispatchSeat({.Seat = 12, .Capabilities = 0});
    EXPECT_EQ(oldSink.Seats, (std::vector<std::uint32_t>{12, 12}));

    state.Events.NativeSink = &newSink;
    state.Events.SeatName = 19;
    state.Events.DispatchSeat({.Seat = 12, .Capabilities = 1});
    state.Events.DispatchSeat({.Seat = 19, .Capabilities = 1});
    EXPECT_EQ(newSink.Seats, (std::vector<std::uint32_t>{19}));
}

TEST(WaylandWindow, CloseRequested)
{
    RecordingSink sink;
    detail::WindowState state;
    state.Events.Sink = &sink;
    state.Events.Actual = {.Id = 3, .Framebuffer = {.Width = 460, .Height = 310}};

    // 宿主留下请求不执行 Close，即可保留当前窗口，并继续收到下一次关闭请求。
    const auto frameEvents = detail::WindowState::FrameCallbacks(nullptr);
    ASSERT_NE(frameEvents.close, nullptr);
    frameEvents.close(nullptr, &state);
    frameEvents.close(nullptr, &state);
    ASSERT_EQ(sink.Events.size(), 2U);
    EXPECT_EQ(sink.Events.front().Kind, EventKind::kCloseRequested);
    EXPECT_EQ(sink.Events.back().NativeGeneration, 3U);
    EXPECT_EQ(state.Events.Actual.Framebuffer, (Extent{.Width = 460, .Height = 310}));
}

TEST(WaylandWindow, DecorationCommitDoesNotApplyPendingScale)
{
    detail::WindowState state;
    std::array<int, 2> sockets{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets.data()), 0);
    state.Native.Connection.reset(wl_display_connect_to_fd(sockets.front()));
    ASSERT_EQ(close(sockets.back()), 0);
    ASSERT_NE(state.Native.Connection, nullptr);
    state.Native.Registry.reset(wl_display_get_registry(state.Native.Connection.get()));
    state.Native.Compositor.reset(
        static_cast<wl_compositor*>(wl_registry_bind(state.Native.Registry.get(), 1, &wl_compositor_interface, 4)));
    state.Native.Surface.reset(wl_compositor_create_surface(state.Native.Compositor.get()));
    ASSERT_NE(state.Native.Surface, nullptr);
    state.Events.Actual.Content = {.Width = 801, .Height = 479};
    state.Outputs.try_emplace(2, detail::WindowOutput{.Proxy = {}, .Scale = 2, .Entered = true});
    state.UpdateScale();
    EXPECT_EQ(state.Events.Actual.Framebuffer, (Extent{.Width = 1602, .Height = 958}));
    const auto frameEvents = detail::WindowState::FrameCallbacks(nullptr);
    ASSERT_NE(frameEvents.commit, nullptr);
    frameEvents.commit(nullptr, &state);
    EXPECT_EQ(state.AppliedBufferScale, 1);
    bool called = false;
    const auto rejected = [](void* data)
    {
        *static_cast<bool*>(data) = true;
        return false;
    };
    EXPECT_FALSE(state.Present(state.Events.Actual.Content, &called, rejected));
    EXPECT_FALSE(called);
    EXPECT_FALSE(state.Present(state.Events.Actual.Framebuffer, &called, rejected));
    EXPECT_TRUE(called);
    frameEvents.commit(nullptr, &state);
    EXPECT_EQ(state.AppliedBufferScale, 1);

    // 被拒的提交不能占用下一帧。已接受的提交在 frame 回调前不能再次进入 WSI。
    unsigned submissions{};
    const auto submit = [](void* data)
    {
        ++*static_cast<unsigned*>(data);
        return true;
    };
    ASSERT_TRUE(state.Present(state.Events.Actual.Framebuffer, &submissions, submit));
    frameEvents.commit(nullptr, &state);
    EXPECT_FALSE(state.Present(state.Events.Actual.Framebuffer, &submissions, submit));
    EXPECT_EQ(submissions, 1U);
}

TEST(WaylandWindow, ConfigurePublishesAfterSeatReceiverFailure)
{
    constexpr Extent kSize{.Width = 460, .Height = 310};
    RecordingSink sink;
    sink.SeatResult = detail::Fail(detail::Failure::kBusy);
    detail::WindowState state;
    state.Events.Sink = &sink;
    state.Events.NativeSink = &sink;
    state.Events.SeatName = 12;

    state.Events.DispatchSeat({.Seat = 12, .Capabilities = 1});
    bool committed = false;
    state.CommitConfiguration(kSize, std::nullopt, [&committed] { committed = true; });
    EXPECT_TRUE(committed);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kSize);
    ASSERT_EQ(sink.Events.size(), 1U);
    EXPECT_EQ(sink.Events.front().Kind, EventKind::kResized);
    EXPECT_EQ(state.Events.TakeResult(), sink.SeatResult);
}

TEST(WaylandWindow, ConfigureRetainsSizeAfterDecorationCommitFailure)
{
    constexpr Extent kPreviousSize{.Width = 460, .Height = 310};
    constexpr Extent kProposedSize{.Width = 600, .Height = 400};
    const auto failure = detail::Fail(detail::Failure::kDecoration);
    RecordingSink sink;
    detail::WindowState state;
    state.Events.Sink = &sink;
    state.Events.Actual = {.Content = kPreviousSize, .Framebuffer = kPreviousSize};

    state.CommitConfiguration(kProposedSize, std::nullopt, [&] { state.RecordDecorationFailure(failure); });
    EXPECT_EQ(state.Events.Actual.Content, kPreviousSize);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kPreviousSize);
    EXPECT_TRUE(sink.Events.empty());
    EXPECT_EQ(state.Events.TakeResult(), Status{failure});
}
#endif
} // namespace
} // namespace pg::window
