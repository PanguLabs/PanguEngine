#include <PanguApplication.h>

#include <array>
#include <expected>
#include <utility>

#include <cstdio>
#include <filesystem>
#include <print>
#include <system_error>

namespace pg::app
{
namespace
{
constexpr unsigned kMinimumPresentRequests = 120;
constexpr LinearColor kBackground{.A = 1.0F};
constexpr LinearColor kRed{.R = 1.0F, .A = 1.0F};
constexpr LinearColor kGreen{.G = 1.0F, .A = 1.0F};
constexpr LinearColor kBlue{.B = 1.0F, .A = 1.0F};
constexpr auto kInitial = std::to_array<TriangleVertex>({
    {.X = -0.875F, .Y = -0.5F, .Color = kRed},
    {.X = -0.125F, .Y = -0.5F, .Color = kGreen},
    {.X = -0.5F, .Y = 0.5F, .Color = kBlue},
});
constexpr auto kUpdated = []
{
    auto triangle = kInitial;
    for (auto& vertex : triangle)
    {
        vertex.X += 1.0F;
    }
    triangle.at(0).Color = kBlue;
    triangle.at(1).Color = kRed;
    triangle.at(2).Color = kGreen;
    return triangle;
}();
} // namespace

Result<LoopControl> OnFrame(GraphicsContext& graphics) noexcept
{
    static unsigned presentRequests{};
    static unsigned skipped{};
    static bool usingUpdatedVertices{};

    std::error_code error;
    if (!usingUpdatedVertices)
    {
        usingUpdatedVertices = std::filesystem::exists("second-triangle", error);
    }
    const auto& vertices = usingUpdatedVertices ? kUpdated : kInitial;
    const auto frame = graphics.PresentTriangle(kBackground, vertices);
    if (!frame)
    {
        const auto failure = frame.error();
        std::println(stderr, "first-triangle failure stage={} cause={}",
                     std::to_underlying(renderer::GetRendererStage(failure)),
                     std::to_underlying(renderer::GetRendererCause(failure)));
        return std::unexpected(failure);
    }
    if (*frame == FrameResult::kPresentRequested)
    {
        ++presentRequests;
        std::println("first-triangle present-request-progress={}", presentRequests);
        std::fflush(stdout);
    }
    else
    {
        ++skipped;
    }
    if (presentRequests >= kMinimumPresentRequests && std::filesystem::exists("stop", error))
    {
        std::println("first-triangle present-requests={} skipped={} failures=0", presentRequests, skipped);
        return LoopControl::kStop;
    }
    return LoopControl::kContinue;
}
} // namespace pg::app
