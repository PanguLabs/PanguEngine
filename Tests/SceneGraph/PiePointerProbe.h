#pragma once

#include <InputContext.h>
#include <InputEvent.h>
#include <WindowRequests.h>
#include <WorldInput.h>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <print>
#include <system_error>
#include <utility>
#include <variant>

namespace pg::test
{
// 仅注入编辑器的测试项目副本。记录游戏实际收到的原始输入，不使用门的动作值推测点击归属。
class PiePointerProbe final
{
public:
    [[nodiscard]] static bool TryExit(const app::SimulationInput& step)
    {
        std::error_code error;
        if (!std::filesystem::exists("exit-pie", error))
        {
            return false;
        }
        if (!step.Requests.Submit(app::ExitGame{}))
        {
            std::puts("pie-exit=submit-failed");
            std::fflush(stdout);
        }
        return true;
    }

    void Observe(const app::SimulationInput& step)
    {
        if (step.Actions)
        {
            for (const auto& event : step.Actions->RawEvents())
            {
                const auto* button = std::get_if<input::MouseButtonEvent>(&event.Payload);
                if (button == nullptr)
                {
                    continue;
                }
                if (button->Button == input::MouseButton::kLeft)
                {
                    std::puts(button->Down ? "pie-left=down" : "pie-left=up");
                    std::fflush(stdout);
                }
                if (button->Button == input::MouseButton::kRight && button->Down)
                {
                    auto request = step.Requests.Submit(app::SetMouseCapture{true});
                    if (!request || Capture)
                    {
                        std::puts("pie-capture=submit-failed");
                        std::fflush(stdout);
                        continue;
                    }
                    Capture.emplace(std::move(*request));
                }
            }
        }
        if (Capture && Capture->State() != app::RequestState::kPending)
        {
            std::println("pie-capture={} diagnostic={}", std::to_underlying(Capture->State()), Capture->Diagnostic());
            std::fflush(stdout);
            Capture.reset();
        }
    }

private:
    std::optional<app::WindowRequest> Capture;
};
} // namespace pg::test
