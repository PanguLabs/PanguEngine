#include "../GraphicsApplication.h"
#include "../MobileInputSession.h"
#include "../MobileObservation.h"
#include "AndroidActivity.h"
#include "AndroidJniThread.h"

#include <AndroidWindow.h>
#include <Check.h>
#include <Error.h>
#include <GameEntry.h>
#include <InputEvent.h>
#include <NativeSurface.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <android/input.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <jni.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::app::detail
{
namespace
{
constexpr const char* kLogTag = "PanguApplication";
constexpr input::WindowId kActivityWindow = 1;

[[nodiscard]] constexpr input::TouchPhase ToInputPhase(window::android::Phase phase) noexcept
{
    switch (phase)
    {
    case window::android::Phase::kStart:
        return input::TouchPhase::kStart;
    case window::android::Phase::kMove:
        return input::TouchPhase::kMove;
    case window::android::Phase::kEnd:
        return input::TouchPhase::kEnd;
    case window::android::Phase::kCancel:
        return input::TouchPhase::kCancel;
    }
    std::unreachable();
}

class AndroidApplication final : public DesktopWindow
{
public:
    explicit AndroidApplication(android_app& app) noexcept
        : App(&app)
    {
    }

    [[nodiscard]] Status RunActivity(AndroidActivityEntry& entry) noexcept
    {
        App->userData = this;
        App->onAppCmd = DispatchCommand;
        App->onInputEvent = DispatchInput;
        auto result = entry(*App->activity, *this);
        if (App->destroyRequested == 0)
        {
            // 图形会话已关闭，Glue 仍需处理暂停和窗口撤销，才能进入 Activity 销毁。
            WindowFailure.reset();
            ANativeActivity_finish(App->activity);
            const auto destroyed = WaitForDestroy();
            if (result)
            {
                result = destroyed;
            }
        }
        App->onInputEvent = nullptr;
        App->onAppCmd = nullptr;
        App->userData = nullptr;
        return result;
    }

    [[nodiscard]] Result<std::optional<Drawable>> Poll() noexcept override
    {
        while (App->destroyRequested == 0)
        {
            const auto polled = PollEvent(0);
            if (!polled)
            {
                return std::unexpected(polled.error());
            }
            if (!*polled)
            {
                break;
            }
        }
        if (App->destroyRequested != 0)
        {
            return std::nullopt;
        }

        SampleWindow();
        if (WindowFailure)
        {
            return std::unexpected(*WindowFailure);
        }
        auto* const window = WindowReady && Resumed ? App->window : nullptr;
        const auto size = Resumed ? renderer::PixelSize{.Width = Metrics.PixelWidth, .Height = Metrics.PixelHeight}
                                  : renderer::PixelSize{};
        PolledGeneration = Generation;
        return Drawable{.Surface = renderer::NativeSurface{renderer::AndroidSurface{.Window = window}}, .Size = size};
    }

    [[nodiscard]] std::uint64_t NativeGeneration() const noexcept override { return PolledGeneration; }

    [[nodiscard]] Status WaitForEvent() noexcept override
    {
        const auto polled = PollEvent(-1);
        return polled ? Status{} : std::unexpected(polled.error());
    }

    [[nodiscard]] Status Run(renderer::RendererSession& session, GameEntry& entry,
                             renderer::RendererOpenDesc desc) noexcept override
    {
        auto* const vm = App->activity->vm;
        const auto detachOnExit = AttachActivityThread(*vm);
        if (!detachOnExit)
        {
            return std::unexpected(detachOnExit.error());
        }
        desc.Activity = App->activity;
        const auto frames = RunGraphicsSession(session, *this, entry, std::move(desc));
        if (*detachOnExit)
        {
            vm->DetachCurrentThread();
        }
        return frames;
    }

private:
    [[nodiscard]] Status WaitForDestroy() noexcept
    {
        while (App->destroyRequested == 0)
        {
            if (const auto events = WaitForEvent(); !events)
            {
                return events;
            }
        }
        return {};
    }

    static void DispatchCommand(android_app* app, std::int32_t command) noexcept
    {
        auto& platform = *static_cast<AndroidApplication*>(app->userData);
        platform.ObserveCommand(command, "enter");
        platform.HandleCommand(command);
        platform.ObserveCommand(command, "exit");
    }

    void ObserveCommand(std::int32_t command, std::string_view edge) const noexcept
    {
        if (auto* const observer = GetMobileObservation())
        {
            observer->Record(std::format(
                "command cmd={} edge={} generation={} native={} resumed={:d} drawable={:d} focused={:d}", command, edge,
                Generation, static_cast<const void*>(App->window), Resumed, IsDrawable(), Focused));
        }
    }

    static std::int32_t DispatchInput(android_app* app, AInputEvent* event) noexcept
    {
        auto& platform = *static_cast<AndroidApplication*>(app->userData);
        if (auto* const observer = GetMobileObservation();
            observer != nullptr && AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION &&
            (static_cast<unsigned>(AMotionEvent_getAction(event)) & AMOTION_EVENT_ACTION_MASK) ==
                AMOTION_EVENT_ACTION_CANCEL)
        {
            // 即使失焦已清理触点，仍区分原生取消回调与输入会话自行撤回。
            observer->Record(std::format("native-cancel device={} generation={} receives={:d}",
                                         AInputEvent_getDeviceId(event), platform.Generation,
                                         platform.ReceivesInput()));
        }
        return platform.HandleInput(*event);
    }

    [[nodiscard]] std::int32_t HandleInput(const AInputEvent& event) noexcept
    {
        auto* const session = MobileInput();
        if (session == nullptr || !ReceivesInput() || WindowFailure)
        {
            return 0;
        }
        const auto received = std::chrono::steady_clock::now();
        std::vector<window::android::Contact> contacts;
        const auto handled = window::android::ReadTouch(event, Metrics.Scale, Touch, contacts);
        if (!handled)
        {
            WindowFailure = handled.error();
            return 0;
        }
        for (const auto& contact : contacts)
        {
            if (auto* const observer = GetMobileObservation())
            {
                observer->Record(std::format(
                    "touch device={} contact={} phase={} action={} flags={} x={} y={} generation={}", contact.Device,
                    contact.Id, std::to_underlying(ToInputPhase(contact.Kind)),
                    static_cast<unsigned>(AMotionEvent_getAction(&event)) & AMOTION_EVENT_ACTION_MASK,
                    static_cast<unsigned>(AMotionEvent_getFlags(&event)), contact.X, contact.Y, Generation));
            }
            if (const auto submitted = session->Submit({
                    .Timestamp = received,
                    .DeviceId = static_cast<std::uint32_t>(contact.Device),
                    .WindowId = kActivityWindow,
                    .Payload =
                        input::TouchEvent{
                            .Contact = static_cast<std::uint32_t>(contact.Id),
                            .Phase = ToInputPhase(contact.Kind),
                            .Position = {.X = contact.X, .Y = contact.Y},
                        },
                });
                !submitted)
            {
                WindowFailure = submitted.error();
                break;
            }
        }
        return *handled ? 1 : 0;
    }

    [[nodiscard]] bool IsDrawable() const noexcept { return Metrics.PixelWidth != 0 && Metrics.PixelHeight != 0; }

    [[nodiscard]] bool ReceivesInput() const noexcept { return Resumed && IsDrawable() && Focused; }

    void SampleWindow() noexcept
    {
        Metrics = WindowReady && App->window != nullptr ? window::android::ReadMetrics(*App->window, *App->config)
                                                        : window::android::Metrics{};
        if (!ReceivesInput())
        {
            Touch.Reset();
        }
        if (auto* const session = MobileInput())
        {
            if (const auto state = session->SetState(Resumed, IsDrawable(), Focused); !state && !WindowFailure)
            {
                WindowFailure = state.error();
            }
        }
    }

    void HandleCommand(std::int32_t command) noexcept
    {
        switch (command)
        {
        case APP_CMD_INIT_WINDOW:
            if (App->window != nullptr && !WindowReady)
            {
                PG_CHECK(Generation != std::numeric_limits<std::uint64_t>::max(), "Android window generation overflow");
                WindowReady = true;
                ++Generation;
                Touch.Reset();
                __android_log_write(ANDROID_LOG_INFO, kLogTag,
                                    std::format("window-ready generation={}", Generation).c_str());
            }
            break;
        case APP_CMD_TERM_WINDOW:
            RetireWindow();
            break;
        case APP_CMD_PAUSE:
            Resumed = false;
            __android_log_write(ANDROID_LOG_INFO, kLogTag, "activity-paused");
            break;
        case APP_CMD_RESUME:
            Resumed = true;
            __android_log_write(ANDROID_LOG_INFO, kLogTag, "activity-resumed");
            break;
        case APP_CMD_GAINED_FOCUS:
            Focused = true;
            break;
        case APP_CMD_LOST_FOCUS:
            Focused = false;
            break;
        case APP_CMD_WINDOW_RESIZED:
        case APP_CMD_CONTENT_RECT_CHANGED:
        case APP_CMD_CONFIG_CHANGED:
            break;
        case APP_CMD_DESTROY:
            RetireWindow();
            __android_log_write(ANDROID_LOG_INFO, kLogTag, "activity-destroyed");
            break;
        default:
            return;
        }
        SampleWindow();
    }

    void RetireWindow() noexcept
    {
        if (WindowReady)
        {
            WindowReady = false;
            SampleWindow();
            // NDK Glue 在命令返回后确认窗口撤销。
            const auto retired = RetireDrawable(Generation);
            if (auto* const observer = GetMobileObservation())
            {
                observer->Record(std::format("retired generation={} ok={:d}", Generation, retired.has_value()));
            }
            if (!retired)
            {
                if (!WindowFailure)
                {
                    WindowFailure = retired.error();
                }
                return;
            }
            __android_log_write(ANDROID_LOG_INFO, kLogTag,
                                std::format("window-retired generation={}", Generation).c_str());
        }
    }

    [[nodiscard]] Result<bool> PollEvent(int timeout) noexcept
    {
        if (WindowFailure)
        {
            return std::unexpected(*WindowFailure);
        }
        void* data{};
        const auto result = ALooper_pollOnce(timeout, nullptr, nullptr, &data);
        if (result == ALOOPER_POLL_ERROR)
        {
            return std::unexpected(Error{ErrorDomainId::Constant<0x70672e617070ULL>(), 1});
        }
        if (result >= 0 && data != nullptr)
        {
            auto* const source = static_cast<android_poll_source*>(data);
            source->process(App, source);
        }
        if (WindowFailure)
        {
            return std::unexpected(*WindowFailure);
        }
        return result >= 0;
    }

    android_app* App;
    std::uint64_t Generation{};
    std::uint64_t PolledGeneration{};
    bool WindowReady{};
    bool Resumed{};
    bool Focused{};
    window::android::Metrics Metrics;
    window::android::TouchStream Touch;
    std::optional<Error> WindowFailure;
};
} // namespace

void RunAndroidActivity(android_app& app, AndroidActivityEntry& entry) noexcept
{
    AndroidApplication platform(app);
#ifdef PG_ANDROID_DOOR_OBSERVER
    BindMobileObservation(&StartDoorObservation(app.activity));
#endif
    const auto result = platform.RunActivity(entry);
#ifdef PG_ANDROID_DOOR_OBSERVER
    BindMobileObservation(nullptr);
#endif
    if (result)
    {
        __android_log_write(ANDROID_LOG_INFO, kLogTag, "host-closed");
    }
    else
    {
        auto message = std::format("host-failed code={}", result.error().Code());
        if (const auto native = result.error().Native())
        {
            message += std::format(" native-source={:x} native-code={}", native->Source.Value, native->Value);
        }
        __android_log_write(ANDROID_LOG_ERROR, kLogTag, message.c_str());
    }
}
} // namespace pg::app::detail
