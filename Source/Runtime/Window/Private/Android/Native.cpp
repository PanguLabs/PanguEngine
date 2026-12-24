#include <AndroidWindow.h>
#include <Result.h>
#include <algorithm>
#include <android/configuration.h>
#include <android/input.h>
#include <android/native_window.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

namespace pg::window::android
{
namespace
{
[[nodiscard]] constexpr std::optional<Action> DecodeAction(std::uint32_t action) noexcept
{
    switch (action & static_cast<std::uint32_t>(AMOTION_EVENT_ACTION_MASK))
    {
    case AMOTION_EVENT_ACTION_DOWN:
        return Action::kDown;
    case AMOTION_EVENT_ACTION_POINTER_DOWN:
        return Action::kPointerDown;
    case AMOTION_EVENT_ACTION_MOVE:
        return Action::kMove;
    case AMOTION_EVENT_ACTION_POINTER_UP:
        return Action::kPointerUp;
    case AMOTION_EVENT_ACTION_UP:
        return Action::kUp;
    case AMOTION_EVENT_ACTION_CANCEL:
        return Action::kCancel;
    default:
        return std::nullopt;
    }
}
} // namespace

Result<bool> ReadTouch(const AInputEvent& event, float scale, TouchStream& stream, std::vector<Contact>& out)
{
    if (AInputEvent_getType(&event) != AINPUT_EVENT_TYPE_MOTION ||
        AInputEvent_getSource(&event) != AINPUT_SOURCE_TOUCHSCREEN)
    {
        return false;
    }
    const auto action = static_cast<std::uint32_t>(AMotionEvent_getAction(&event));
    const auto kind = DecodeAction(action);
    if (!kind)
    {
        return false;
    }
    const auto index =
        static_cast<std::size_t>((action & static_cast<std::uint32_t>(AMOTION_EVENT_ACTION_POINTER_INDEX_MASK)) >>
                                 static_cast<std::uint32_t>(AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT));
    // NDK 未导出 MotionEvent.FLAG_CANCELED。该位仅用于单指抬起事件。
    constexpr std::uint32_t kCanceledFlag = 0x20;
    const bool canceled = (static_cast<std::uint32_t>(AMotionEvent_getFlags(&event)) & kCanceledFlag) != 0;
    const auto device = AInputEvent_getDeviceId(&event);
    const auto count = AMotionEvent_getPointerCount(&event);
    const auto history = *kind == Action::kMove ? AMotionEvent_getHistorySize(&event) : std::size_t{0};
    std::vector<Point> points(count);
    const auto acceptSample = [&](TouchStream& target, std::size_t sample)
    {
        for (std::size_t pointer = 0; auto& point : points)
        {
            point = {
                .Id = AMotionEvent_getPointerId(&event, pointer),
                .X = sample == history ? AMotionEvent_getX(&event, pointer)
                                       : AMotionEvent_getHistoricalX(&event, pointer, sample),
                .Y = sample == history ? AMotionEvent_getY(&event, pointer)
                                       : AMotionEvent_getHistoricalY(&event, pointer, sample),
            };
            ++pointer;
        }
        return target.Accept({.Device = device, .Kind = *kind, .Index = index, .Points = points, .Canceled = canceled},
                             scale, out);
    };
    if (history == 0)
    {
        if (const auto status = acceptSample(stream, 0); !status)
        {
            return std::unexpected(status.error());
        }
        return true;
    }

    // 多个历史样本属于同一原生事件，末尾样本非法时回滚整批。
    auto candidate = stream;
    const auto originalSize = out.size();
    for (std::size_t sample = 0; sample <= history; ++sample)
    {
        if (const auto status = acceptSample(candidate, sample); !status)
        {
            out.resize(originalSize);
            return std::unexpected(status.error());
        }
    }
    stream = std::move(candidate);
    return true;
}

Metrics ReadMetrics(ANativeWindow& window, const AConfiguration& config) noexcept
{
    const auto width = static_cast<std::uint32_t>(std::max(ANativeWindow_getWidth(&window), 0));
    const auto height = static_cast<std::uint32_t>(std::max(ANativeWindow_getHeight(&window), 0));
    // NDK 的只读查询仍接受可变指针。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    const auto density = AConfiguration_getDensity(const_cast<AConfiguration*>(&config));
    const float scale = density > ACONFIGURATION_DENSITY_DEFAULT && density < ACONFIGURATION_DENSITY_ANY
                            ? static_cast<float>(density) / static_cast<float>(ACONFIGURATION_DENSITY_MEDIUM)
                            : 1.F;
    return {
        .PixelWidth = width,
        .PixelHeight = height,
        .LogicalWidth = static_cast<float>(width) / scale,
        .LogicalHeight = static_cast<float>(height) / scale,
        .Scale = scale,
    };
}
} // namespace pg::window::android
