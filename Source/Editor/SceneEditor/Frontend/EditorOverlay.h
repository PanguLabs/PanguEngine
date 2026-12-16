#pragma once

#include <OverlayDraw.h>
#include <RendererTypes.h>
#include <Result.h>
#include <cstdint>
#include <vector>

struct ImDrawData;
struct ImTextureData;

namespace pg::editor
{
class EditorOverlay
{
public:
    static void Configure();
    [[nodiscard]] Result<renderer::OverlayDraw> Prepare(const ImDrawData& draw, renderer::PixelSize framebuffer,
                                                        std::uint64_t generation);
    void ConfirmPresented();

private:
    struct TextureConfirmation
    {
        ImTextureData* Data;
        std::uint64_t Id;
    };

    [[nodiscard]] Status PrepareTextures(const ImDrawData& draw);

    std::uint64_t PublishedGeneration{};
    std::uint64_t PreparedGeneration{};
    std::uint64_t PublishedId{};
    std::uint64_t PreparedId{};
    std::vector<renderer::OverlayVertex> Vertices;
    std::vector<std::uint32_t> Indices;
    std::vector<renderer::OverlayRange> Ranges;
    std::vector<renderer::OverlayAtlasUpdate> Updates;
    std::vector<TextureConfirmation> Confirmations;
};
} // namespace pg::editor
