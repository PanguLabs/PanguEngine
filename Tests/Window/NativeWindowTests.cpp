#include "NativeView.h"
#include <Error.h>
#include <Result.h>
#include <Window.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <thread>
#include <vector>
#include <winuser.h>

namespace pg::window
{
namespace
{
enum class Observation : std::uint8_t
{
    kClose,
    kBlur,
    kKey,
};
class RecordingSink final : public detail::NativeEventSink
{
public:
    Status OnWindow(const WindowEvent& event) override
    {
        CallbackThread = std::this_thread::get_id();
        if (event.Kind == EventKind::kCloseRequested)
        {
            Seen.push_back(Observation::kClose);
        }
        if (event.Kind == EventKind::kFocusLost)
        {
            Seen.push_back(Observation::kBlur);
        }
        return {};
    }
    Status OnMessage(const detail::NativeMessage& message) override
    {
        if (message.Id == WM_APP)
        {
            return std::unexpected(Error(ErrorDomainId::Constant<1>(), static_cast<std::uint32_t>(message.WParam)));
        }
        if (message.Id == WM_KEYDOWN)
        {
            Seen.push_back(Observation::kKey);
            CallbackThread = std::this_thread::get_id();
        }
        return {};
    }
    std::vector<Observation> Seen;
    std::thread::id CallbackThread;
};

TEST(NativeWindow, CloseIsAdvisory)
{
    RecordingSink sink;
    Window window;
    ASSERT_TRUE(window.Open({}, Role::kGame, sink));
    auto* const handle = detail::BorrowNative(window).Handle;
    sink.Seen.clear();
    SendMessageW(handle, WM_CLOSE, 0, 0);
    EXPECT_TRUE(IsWindow(handle));
    EXPECT_EQ(sink.Seen, (std::vector{Observation::kClose}));
    ASSERT_TRUE(PostMessageW(handle, WM_KEYDOWN, 'A', 0));
    ASSERT_TRUE(window.Pump());
    EXPECT_EQ(sink.Seen, (std::vector{Observation::kClose, Observation::kKey}));
    SendMessageW(handle, WM_APP, 1, 0);
    SendMessageW(handle, WM_APP, 2, 0);
    const Status dispatched = window.Pump();
    ASSERT_FALSE(dispatched);
    EXPECT_EQ(dispatched.error().Code(), 1U);
    EXPECT_TRUE(window.Pump());
}

TEST(NativeWindow, OrderAndThread)
{
    RecordingSink sink;
    Window window;
    ASSERT_TRUE(window.Open({}, Role::kGame, sink));
    const auto generation = window.Current().Id;
    Window next;
    EXPECT_FALSE(next.Open({}, Role::kEditor, sink));
    auto* const handle = detail::BorrowNative(window).Handle;
    bool rejected = false;
    std::thread worker([&] { rejected = !window.Pump(); });
    worker.join();
    EXPECT_TRUE(rejected);
    sink.Seen.clear();
    ASSERT_TRUE(PostMessageW(handle, WM_KILLFOCUS, 0, 0));
    ASSERT_TRUE(PostMessageW(handle, WM_KEYDOWN, 'B', 0));
    ASSERT_TRUE(window.Pump());
    EXPECT_EQ(sink.Seen, (std::vector{Observation::kBlur, Observation::kKey}));
    EXPECT_EQ(sink.CallbackThread, std::this_thread::get_id());
    ASSERT_TRUE(window.Close());
    EXPECT_FALSE(IsWindow(handle));
    ASSERT_TRUE(window.Close());
    ASSERT_TRUE(next.Open({}, Role::kEditor, sink));
    EXPECT_GT(next.Current().Id, generation);
    sink.Seen.clear();
    PostQuitMessage(0);
    ASSERT_TRUE(next.Wait(std::chrono::milliseconds{16}));
    EXPECT_EQ(sink.Seen, (std::vector{Observation::kClose}));
}

class RepostingSink final : public detail::NativeEventSink
{
public:
    Status OnWindow(const WindowEvent& /*event*/) override { return {}; }
    Status OnMessage(const detail::NativeMessage& message) override
    {
        if (message.Id == WM_APP)
        {
            Received.push_back(static_cast<int>(message.WParam));
            if (message.WParam < 3)
            {
                EXPECT_TRUE(PostMessageW(message.Handle, WM_APP, message.WParam + 1, 0));
                // 第一个回调占满本轮预算；下一条已在队列中，旧实现会把三条全部分派。
                if (message.WParam == 1)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{20});
                }
            }
        }
        return {};
    }
    std::vector<int> Received;
};

TEST(NativeWindow, WaitYieldsWithMessagesPending)
{
    RepostingSink sink;
    Window window;
    ASSERT_TRUE(window.Open({}, Role::kGame, sink));
    ASSERT_TRUE(window.Pump());
    auto* const handle = detail::BorrowNative(window).Handle;
    ASSERT_TRUE(PostMessageW(handle, WM_APP, 1, 0));
    ASSERT_TRUE(window.Wait(std::chrono::seconds{1}));
    EXPECT_LT(sink.Received.size(), 3U);
    MSG pending{};
    EXPECT_TRUE(PeekMessageW(&pending, handle, WM_APP, WM_APP, PM_NOREMOVE));
    ASSERT_TRUE(window.Pump());
    EXPECT_EQ(sink.Received, (std::vector{1, 2, 3}));
}
} // namespace
} // namespace pg::window
