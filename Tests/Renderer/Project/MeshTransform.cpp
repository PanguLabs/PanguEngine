#include "IndexedQuadFixture.h"

#include <PanguApplication.h>
#include <RendererTypes.h>
#include <Result.h>

#include <filesystem>
#include <system_error>

namespace pg::app
{
constexpr renderer::IndexedQuad kIndexedQuad = kFixtureQuad;

namespace
{
renderer::MeshTransform Translation(float x) noexcept
{
    return {.Elements = {0.4F, 0, 0, 0, 0, 0.4F, 0, 0, 0, 0, 1, 0, x, 0, 0, 1}};
}

renderer::MeshTransform CurrentTransform() noexcept
{
    constexpr renderer::MeshTransform kIdentity{.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    std::error_code error;
    if (std::filesystem::exists("reopen", error))
    {
        return kIdentity;
    }
    if (std::filesystem::exists("right", error))
    {
        return Translation(0.5F);
    }
    if (std::filesystem::exists("left", error))
    {
        return Translation(-0.5F);
    }
    if (std::filesystem::exists("perspective", error))
    {
        return {.Elements = {1, 0, 0, 0.5F, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    }
    if (std::filesystem::exists("rotate", error))
    {
        return {.Elements = {0, 0.5F, 0, 0, -0.25F, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    }
    return kIdentity;
}
} // namespace

Result<LoopControl> OnFrame(GraphicsContext& graphics) noexcept
{
    const auto transform = CurrentTransform();
    return RunIndexedQuad(graphics, [&transform](GraphicsContext& context)
                          { return context.PresentIndexedMesh({.A = 1.0F}, transform); });
}
} // namespace pg::app
