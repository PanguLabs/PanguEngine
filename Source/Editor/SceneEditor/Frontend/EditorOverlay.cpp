#include "EditorOverlay.h"
#include <Error.h>
#include <OverlayDraw.h>
#include <RendererTypes.h>
#include <Result.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <imgui.h>

namespace pg::editor
{
namespace
{
using namespace renderer;

[[nodiscard]] std::unexpected<Error> InvalidDraw()
{
    return std::unexpected(MakeRendererError(RendererStage::kSubmit, RendererError::kInvalidVertex));
}

// Overlay 绘制固定使用同一管线，重置标记不需要额外命令。
void ResetRenderState([[maybe_unused]] const ImDrawList* list, [[maybe_unused]] const ImDrawCmd* command) {}

[[nodiscard]] OverlayAtlasUpdate Upload(ImTextureData& texture, OverlayTextureId id, OverlayAtlasUpdateKind kind,
                                        OverlayRect rect)
{
    const auto* pixels =
        static_cast<const std::byte*>(texture.GetPixelsAt(static_cast<int>(rect.X), static_cast<int>(rect.Y)));
    const auto pitch = static_cast<std::size_t>(texture.GetPitch());
    const auto rowBytes = static_cast<std::size_t>(rect.Width) * sizeof(ImU32);
    const auto size = ((static_cast<std::size_t>(rect.Height) - 1U) * pitch) + rowBytes;
    return {.Kind = kind, .Texture = id, .Region = rect, .RowPitch = pitch, .Pixels = {pixels, size}};
}
} // namespace

OverlayRect EditorOverlay::ClipRect(const ImDrawData& draw, ImVec4 area, PixelSize framebuffer)
{
    const auto width = static_cast<float>(framebuffer.Width);
    const auto height = static_cast<float>(framebuffer.Height);
    const auto x0 = std::clamp(std::floor((area.x - draw.DisplayPos.x) * draw.FramebufferScale.x), 0.0F, width);
    const auto y0 = std::clamp(std::floor((area.y - draw.DisplayPos.y) * draw.FramebufferScale.y), 0.0F, height);
    const auto x1 = std::clamp(std::ceil((area.z - draw.DisplayPos.x) * draw.FramebufferScale.x), x0, width);
    const auto y1 = std::clamp(std::ceil((area.w - draw.DisplayPos.y) * draw.FramebufferScale.y), y0, height);
    return {
        .X = static_cast<std::uint32_t>(x0),
        .Y = static_cast<std::uint32_t>(y0),
        .Width = static_cast<std::uint32_t>(x1 - x0),
        .Height = static_cast<std::uint32_t>(y1 - y0),
    };
}

void EditorOverlay::Configure()
{
    auto& io = ImGui::GetIO();
    io.BackendRendererName = "Pangu RendererSession";
    // Dear ImGui 的后端标志使用有符号位掩码。
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    ImGui::GetPlatformIO().DrawCallback_ResetRenderState = ResetRenderState;
}

Status EditorOverlay::PrepareTextures(const ImDrawData& draw)
{
    if (draw.Textures == nullptr)
    {
        return {};
    }
    for (auto* texture : *draw.Textures)
    {
        const auto oldId = PublishedGeneration == PreparedGeneration ? texture->GetTexID() : ImTextureID_Invalid;
        if (texture->Status == ImTextureStatus_WantDestroy && texture->UnusedFrames > 0)
        {
            if (oldId != ImTextureID_Invalid)
            {
                OverlayAtlasUpdate destroy{};
                destroy.Kind = OverlayAtlasUpdateKind::kDestroy;
                destroy.Texture = {.DeviceGeneration = PreparedGeneration, .Value = oldId};
                Updates.push_back(destroy);
            }
            Confirmations.push_back({.Data = texture, .Id = ImTextureID_Invalid});
            continue;
        }
        if (texture->Status == ImTextureStatus_Destroyed || texture->Status == ImTextureStatus_WantDestroy)
        {
            continue;
        }
        if (texture->Format != ImTextureFormat_RGBA32 || texture->Width <= 0 || texture->Height <= 0)
        {
            return InvalidDraw();
        }
        if (oldId == ImTextureID_Invalid)
        {
            const auto id = ++PreparedId;
            const OverlayRect full{
                .Width = static_cast<std::uint32_t>(texture->Width),
                .Height = static_cast<std::uint32_t>(texture->Height),
            };
            Updates.push_back(Upload(*texture, {.DeviceGeneration = PreparedGeneration, .Value = id},
                                     OverlayAtlasUpdateKind::kCreate, full));
            Confirmations.push_back({.Data = texture, .Id = id});
        }
        else if (texture->Status == ImTextureStatus_WantUpdates)
        {
            const auto rect = texture->UpdateRect;
            if (rect.w != 0 && rect.h != 0)
            {
                Updates.push_back(Upload(*texture, {.DeviceGeneration = PreparedGeneration, .Value = oldId},
                                         OverlayAtlasUpdateKind::kUpdate,
                                         {.X = rect.x, .Y = rect.y, .Width = rect.w, .Height = rect.h}));
            }
            Confirmations.push_back({.Data = texture, .Id = oldId});
        }
    }
    return {};
}

Result<renderer::OverlayDraw> EditorOverlay::Prepare(const ImDrawData& draw, PixelSize framebuffer,
                                                     std::uint64_t generation)
{
    Vertices.clear();
    Indices.clear();
    Ranges.clear();
    Updates.clear();
    Confirmations.clear();
    PreparedGeneration = generation;
    PreparedId = PublishedGeneration == generation ? PublishedId : 0;
    if (const auto textures = PrepareTextures(draw); !textures)
    {
        return std::unexpected(textures.error());
    }
    Vertices.reserve(static_cast<std::size_t>(draw.TotalVtxCount));
    Indices.reserve(static_cast<std::size_t>(draw.TotalIdxCount));
    const auto reset = ImGui::GetPlatformIO().DrawCallback_ResetRenderState;
    for (const auto* list : draw.CmdLists)
    {
        const auto firstVertex = static_cast<std::uint32_t>(Vertices.size());
        const auto firstIndex = static_cast<std::uint32_t>(Indices.size());
        for (const auto& vertex : list->VtxBuffer)
        {
            Vertices.push_back({
                .X = (vertex.pos.x - draw.DisplayPos.x) * draw.FramebufferScale.x,
                .Y = (vertex.pos.y - draw.DisplayPos.y) * draw.FramebufferScale.y,
                .U = vertex.uv.x,
                .V = vertex.uv.y,
                .Color =
                    {
                        static_cast<std::uint8_t>(vertex.col >> IM_COL32_R_SHIFT),
                        static_cast<std::uint8_t>(vertex.col >> IM_COL32_G_SHIFT),
                        static_cast<std::uint8_t>(vertex.col >> IM_COL32_B_SHIFT),
                        static_cast<std::uint8_t>(vertex.col >> IM_COL32_A_SHIFT),
                    },
            });
        }
        Indices.insert(Indices.end(), list->IdxBuffer.begin(), list->IdxBuffer.end());
        for (const auto& command : list->CmdBuffer)
        {
            if (command.UserCallback != nullptr)
            {
                if (command.UserCallback != reset)
                {
                    return InvalidDraw();
                }
                continue;
            }
            const auto clip = ClipRect(draw, command.ClipRect, framebuffer);
            if (clip.Width == 0 || clip.Height == 0 || command.ElemCount == 0)
            {
                continue;
            }
            const auto* texture = command.TexRef._TexData;
            const auto prepared = std::ranges::find(Confirmations, texture, &TextureConfirmation::Data);
            auto id = PublishedGeneration == PreparedGeneration ? command.TexRef.GetTexID() : ImTextureID_Invalid;
            if (prepared != Confirmations.end())
            {
                id = prepared->Id;
            }
            if (id == ImTextureID_Invalid)
            {
                return InvalidDraw();
            }
            Ranges.push_back({
                .FirstIndex = firstIndex + command.IdxOffset,
                .IndexCount = command.ElemCount,
                .BaseVertex = firstVertex + command.VtxOffset,
                .Clip = clip,
                .Texture = {.DeviceGeneration = generation, .Value = id},
            });
        }
    }
    return OverlayDraw{.Vertices = Vertices, .Indices = Indices, .Ranges = Ranges, .AtlasUpdates = Updates};
}

void EditorOverlay::ConfirmPresented()
{
    for (const auto& [texture, id] : Confirmations)
    {
        texture->SetTexID(id);
        texture->SetStatus(id == ImTextureID_Invalid ? ImTextureStatus_Destroyed : ImTextureStatus_OK);
    }
    PublishedGeneration = PreparedGeneration;
    PublishedId = PreparedId;
}
} // namespace pg::editor
