#pragma once

#include "ForgeOverlayUpload.h"

#include <OverlayDraw.h>
#include <RendererTypes.h>
#include <Result.h>

#include <cstdint>
#include <map>
#include <vector>

struct Buffer;
struct Cmd;
struct DescriptorSet;
struct Pipeline;
struct Renderer;
struct RenderTarget;
struct Shader;
struct Texture;
struct TextureDesc;

namespace pg::renderer::detail
{
class ForgeOverlay final
{
public:
    [[nodiscard]] bool HasPipeline() const noexcept { return ProgramPipeline != nullptr; }
    [[nodiscard]] Status OpenPipeline(Renderer& device, const RenderTarget& target) noexcept;
    // 等待上一帧命令完成后，更新映射缓冲并准备本次图集事务。
    [[nodiscard]] Status Prepare(Renderer& device, const RenderTarget& target, const OverlayDraw& draw) noexcept;
    void RecordUploads(Cmd& command) const noexcept;
    void RecordDraw(Cmd& command, RenderTarget& target, const OverlayDraw& draw) const noexcept;
    void Publish() noexcept;
    void RetireSurface(Renderer& device) noexcept;
    void Close(Renderer& device) noexcept;

private:
    friend class ForgeOverlayTestAccess;

    struct Atlas
    {
        Texture* Image{};
        DescriptorSet* Descriptors{};
    };

    struct AtlasChange
    {
        Atlas Replacement;
        PixelSize Size;
        std::vector<CopyRect> Copies;
    };

    [[nodiscard]] Status PrepareAtlas(Renderer& device, const OverlayDraw& draw) noexcept;
    [[nodiscard]] Status PrepareGeometry(Renderer& device, const RenderTarget& target,
                                         const OverlayDraw& draw) noexcept;
    [[nodiscard]] const Atlas* FindPublishedAtlas(OverlayTextureId id) const noexcept;
    [[nodiscard]] const Atlas& AtlasForDraw(OverlayTextureId id) const noexcept;
    void ClearTransient(Renderer& device) noexcept;
    static void ReleaseAtlas(Renderer& device, Atlas atlas) noexcept;
    [[nodiscard]] static bool HasNativePipeline(const Pipeline& pipeline) noexcept;
    [[nodiscard]] static OverlayUploadAlignment UploadAlignment() noexcept;
    [[nodiscard]] static bool CreateAtlasImage(Renderer& device, TextureDesc& desc, Texture*& image) noexcept;
    [[nodiscard]] static Status FlushBuffer(Renderer& device, Buffer& buffer, std::uint64_t size) noexcept;
    static void BeginAtlasUpload(Cmd& command, Texture& image) noexcept;
    static void CopyAtlasImage(Cmd& command, Texture& image, const Texture& previous) noexcept;
    static void OrderAtlasCopies(Cmd& command, const Texture& image) noexcept;
    static void CopyAtlasRect(Cmd& command, Texture& image, Buffer& upload, const CopyRect& copy) noexcept;

    std::map<OverlayTextureId, Atlas> Textures;
    std::map<OverlayTextureId, AtlasChange> Pending;
    std::vector<Atlas> Retired;
    Buffer* Vertices{};
    Buffer* Indices{};
    Buffer* Upload{};
    Shader* Program{};
    Pipeline* ProgramPipeline{};
};
} // namespace pg::renderer::detail
