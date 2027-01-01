#pragma once

#include <PanguApplication.h>
#include <PanguPlatform.h>
#include <chrono>
#include <cstdio>
#include <expected>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <thread>
#if PG_PLATFORM_WINDOWS
#include <process.h>
#else
#include <unistd.h>
#endif

namespace pg::test
{
// 仅在项目副本中编译。等待时继续返回宿主泵送原生窗口，不阻塞 PrintWindow 或 Wayland。
class EditorAssetGameCapture final
{
public:
    static void Start()
    {
        std::string token;
        std::ifstream("session") >> token;
#if PG_PLATFORM_WINDOWS
        const auto pid = _getpid();
#else
        const auto pid = getpid();
#endif
        std::println("game session={} pid={}", token, pid);
    }

    // 预热后以白帧切断旧画面。观察器确认白帧后，只允许再成功提交一次真实场景。
    [[nodiscard]] std::optional<Result<app::LoopControl>> BeforeFrame(app::GraphicsContext& graphics, unsigned requests,
                                                                      unsigned skipped)
    {
        if (requests < 120)
        {
            return {};
        }
        if (!Barrier)
        {
            const auto clear = graphics.Present({.R = 1, .G = 1, .B = 1, .A = 1});
            if (!clear)
            {
                return std::unexpected(clear.error());
            }
            if (*clear == app::FrameResult::kPresentRequested)
            {
                Barrier = true;
                std::println("game barrier after={}", requests);
                std::fflush(stdout);
            }
        }
        else if (!Holding)
        {
            if (Challenge.empty())
            {
                std::ifstream("advance") >> Challenge;
            }
            if (!Challenge.empty())
            {
                return {};
            }
        }
        else
        {
            std::string digest;
            if (std::ifstream("release") >> digest)
            {
                std::println("game released={} frame={} digest={}", Challenge, requests, digest);
                std::println("origin-scene present-requests={} skipped={} failures=0", requests, skipped);
                return app::LoopControl::kStop;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return app::LoopControl::kContinue;
    }

    void Presented(unsigned requests)
    {
        if (Barrier)
        {
            Holding = true;
            std::println("game held={} frame={}", Challenge, requests);
        }
    }

private:
    std::string Challenge;
    bool Barrier{};
    bool Holding{};
};
} // namespace pg::test
