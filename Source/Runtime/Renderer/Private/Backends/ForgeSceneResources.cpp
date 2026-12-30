#include "ForgeSceneResources.h"
#include "../FrameBackend.h"
#include "../SceneDrawData.h"
#include "../SceneTransfers.h"
#include "PanguForgeFileLoad.h"
#include "RenderScene.h"
#include "Result.h"

#include <Common_3/Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_base.h>
#include <PanguPlatform.h>
#include <RendererTypes.h>
#include <SceneResourceSource.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#ifdef DIRECT3D12
#include <Common_3/Graphics/ThirdParty/OpenSource/Direct3d12Agility/include/d3d12.h>
#elifdef VULKAN
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanMemoryAllocator/VulkanMemoryAllocator.h>
#endif
#include <Common_3/Resources/ResourceLoader/Interfaces/IResourceLoader.h>
#include <Common_3/Resources/ResourceLoader/TextureContainers.h>
#include <Common_3/Utilities/Interfaces/IFileSystem.h>
#include <string_view>
#include <utility>

#ifdef Status
#undef Status
#endif

#ifdef VULKAN
// v1.63 的 addResource 会把纹理初始转换排到传输队列。复用其后端分配入口，在图形队列记录首次转换。
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" void addTexture(Renderer* renderer, const TextureDesc* desc, Texture** texture);
#endif

namespace pg::renderer::detail
{
namespace
{
constexpr unsigned kPositionBytes = 3U * sizeof(float);
constexpr unsigned kUvBytes = 2U * sizeof(std::uint16_t);

[[nodiscard]] auto Failure(RendererError cause = RendererError::kAssetUploadFailed)
{
    return std::unexpected(MakeRendererError(RendererStage::kScene, cause));
}

struct CloseStream
{
    void operator()(FileStream* stream) const noexcept { fsCloseStream(stream); }
};

template <typename T>
bool Read(FileStream& stream, T& value)
{
    return fsReadFromStream(&stream, &value, sizeof(value)) == sizeof(value);
}

struct MeshFileLayout
{
    SceneMeshLayout Draw;
    std::array<std::int64_t, 3> Offsets;
    std::size_t IndexStride;
};

// GeometryTF 块中的指针只是序列化占位值，读取区段完全依据验证过的长度。
[[nodiscard]] Result<MeshFileLayout> ReadMeshLayout(FileStream& stream)
{
    std::array<char, sizeof(GEOMETRY_FILE_MAGIC_STR)> magic{};
    std::uint32_t geometrySize{};
    Geometry geometry{};
    if (!Read(stream, magic) || !std::ranges::equal(magic, GEOMETRY_FILE_MAGIC_STR) || !Read(stream, geometrySize) ||
        !Read(stream, geometry) || geometry.mDrawArgCount == 0 || geometry.mDrawArgCount > kSceneBatchCapacity ||
        geometrySize < sizeof(geometry) + (geometry.mDrawArgCount * sizeof(IndirectDrawIndexArguments)) ||
        geometry.meshlets.mMeshletCount != 0 || geometry.meshlets.mMeshlets != nullptr ||
        !std::ranges::all_of(geometry.mVertexStrides, [](auto stride) { return stride == 0; }))
    {
        return Failure(RendererError::kInvalidVertex);
    }
    SceneMeshLayout layout{.IndexCount = geometry.mIndexCount, .VertexCount = geometry.mVertexCount, .Ranges = {}};
    for (unsigned i = 0; i < geometry.mDrawArgCount; ++i)
    {
        IndirectDrawIndexArguments draw{};
        if (!Read(stream, draw) || draw.mInstanceCount != 1 || draw.mStartInstance != 0)
        {
            return Failure(RendererError::kInvalidVertex);
        }
        layout.Ranges.push_back(
            {.FirstIndex = draw.mStartIndex, .IndexCount = draw.mIndexCount, .VertexOffset = draw.mVertexOffset});
    }
    if (const auto valid = ValidateSceneMesh(layout); !valid)
    {
        return std::unexpected(valid.error());
    }
    const auto dataOffset = sizeof(magic) + sizeof(geometrySize) + static_cast<std::uint64_t>(geometrySize);
    std::uint32_t dataSize{};
    GeometryData data{};
    std::uint32_t shadowSize{};
    GeometryData::ShadowData shadow{};
    if (!fsSeekStream(&stream, SBO_START_OF_FILE, static_cast<std::int64_t>(dataOffset)) || !Read(stream, dataSize) ||
        dataSize < sizeof(data) || !Read(stream, data) ||
        !fsSeekStream(&stream, SBO_CURRENT_POSITION, static_cast<std::int64_t>(dataSize - sizeof(data))) ||
        !Read(stream, shadowSize) || !Read(stream, shadow))
    {
        return Failure(RendererError::kInvalidVertex);
    }
    const auto aligned = [](std::uint64_t bytes) { return (bytes + 15U) & ~std::uint64_t{15U}; };
    if (aligned(sizeof(data)) + aligned(std::uint64_t{data.mJointCount} * sizeof(*data.pInverseBindPoses)) +
            aligned(std::uint64_t{data.mJointCount} * sizeof(std::uint32_t)) + aligned(data.mUserDataSize) >
        dataSize)
    {
        return Failure(RendererError::kInvalidVertex);
    }
    const auto fileIndexStride =
        layout.VertexCount > std::numeric_limits<std::uint16_t>::max() ? sizeof(std::uint32_t) : sizeof(std::uint16_t);
    const auto payloadOffset = fsGetStreamSeekPosition(&stream);
    const auto fileSize = fsGetStreamFileSize(&stream);
    if (payloadOffset < 0 || fileSize < payloadOffset)
    {
        return Failure(RendererError::kInvalidVertex);
    }
    std::array<std::int64_t, 3> offsets{payloadOffset};
    std::uint64_t bytes = std::uint64_t{layout.IndexCount} * fileIndexStride;
    int semantic = 0;
    for (const auto [stride, count] : std::views::zip(shadow.mVertexStrides, shadow.mAttributeCount))
    {
        const auto attributeBytes = std::uint64_t{stride} * count;
        if (attributeBytes > shadowSize || bytes > shadowSize - attributeBytes)
        {
            return Failure(RendererError::kInvalidVertex);
        }
        if (semantic == SEMANTIC_POSITION || semantic == SEMANTIC_TEXCOORD0)
        {
            if (std::cmp_greater(bytes, fileSize - payloadOffset))
            {
                return Failure(RendererError::kInvalidVertex);
            }
            offsets.at(semantic == SEMANTIC_POSITION ? 1 : 2) = payloadOffset + static_cast<std::int64_t>(bytes);
        }
        bytes += attributeBytes;
        ++semantic;
    }
    if (shadowSize != sizeof(shadow) + bytes || fileSize - payloadOffset != static_cast<std::int64_t>(bytes) ||
        shadow.mVertexStrides[SEMANTIC_POSITION] != kPositionBytes ||
        shadow.mVertexStrides[SEMANTIC_TEXCOORD0] != kUvBytes ||
        shadow.mAttributeCount[SEMANTIC_POSITION] != layout.VertexCount ||
        shadow.mAttributeCount[SEMANTIC_TEXCOORD0] != layout.VertexCount)
    {
        return Failure(RendererError::kInvalidVertex);
    }
    return MeshFileLayout{.Draw = std::move(layout), .Offsets = offsets, .IndexStride = fileIndexStride};
}

template <typename Number>
Number ReadElement(const void* bytes, std::size_t index)
{
    Number value{};
    // 文件按字节紧密排列，奇数个 uint16 索引后的 float3 可能未对齐。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    std::memcpy(&value, static_cast<const std::byte*>(bytes) + (index * sizeof(Number)), sizeof(Number));
    return value;
}

void ExpandIndices(void* indices, std::uint32_t count, std::size_t stride)
{

    if (stride == sizeof(std::uint16_t))
    {
        // 从后向前扩宽索引，避免覆盖尚未读取的 uint16 数据。
        const auto expanded = std::span(static_cast<std::uint32_t*>(indices), count);
        for (std::size_t i = expanded.size(); i > 0; --i)
        {
            expanded.subspan(i - 1, 1).front() = ReadElement<std::uint16_t>(indices, i - 1);
        }
    }
}

bool ReadMeshPayload(FileStream& stream, const MeshFileLayout& file, const std::array<Buffer*, 3>& mapped)
{
    const auto& layout = file.Draw;
    const std::array sizes{
        layout.IndexCount * file.IndexStride,
        std::size_t{layout.VertexCount} * kPositionBytes,
        std::size_t{layout.VertexCount} * kUvBytes,
    };
    for (std::size_t i = 0; i < sizes.size(); ++i)
    {
        if (!fsSeekStream(&stream, SBO_START_OF_FILE, file.Offsets.at(i)) ||
            fsReadFromStream(&stream, mapped.at(i)->pCpuMappedAddress, sizes.at(i)) != sizes.at(i))
        {
            return false;
        }
    }

    auto* const indices = mapped.at(0)->pCpuMappedAddress;
    ExpandIndices(indices, layout.IndexCount, file.IndexStride);
    for (const auto& range : layout.Ranges)
    {
        for (auto i = range.FirstIndex; i < range.FirstIndex + range.IndexCount; ++i)
        {
            const auto index = ReadElement<std::uint32_t>(indices, i);
            const auto vertex = std::uint64_t{index} + range.VertexOffset;
            if (vertex >= layout.VertexCount)
            {
                return false;
            }
        }
    }
    for (std::size_t i = 0; i < std::size_t{layout.VertexCount} * 3U; ++i)
    {
        if (!std::isfinite(ReadElement<float>(mapped.at(1)->pCpuMappedAddress, i)))
        {
            return false;
        }
    }
    constexpr unsigned kHalfExponent = 0x7C00U;
    for (std::size_t i = 0; i < std::size_t{layout.VertexCount} * 2U; ++i)
    {
        if ((ReadElement<std::uint16_t>(mapped.at(2)->pCpuMappedAddress, i) & kHalfExponent) == kHalfExponent)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::uint32_t TextureDimensionLimit(const Renderer& device)
{
#ifdef DIRECT3D12
    (void)device;
    return D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
#elifdef VULKAN
    return device.pGpu->mVk.mGpuProperties.properties.limits.maxImageDimension2D;
#else
    // Metal 特性表按实际 GPU family 规定二维尺寸。旧 SDK 仍可查询稳定的 family 编号。
    constexpr auto kApple10 = static_cast<MTLGPUFamily>(1010);
    if ([device.pGpu->pGPU supportsFamily:kApple10])
    {
        return 32768;
    }
    if ([device.pGpu->pGPU supportsFamily:MTLGPUFamilyApple3] || [device.pGpu->pGPU supportsFamily:MTLGPUFamilyMac2])
    {
        return 16384;
    }
    return 8192;
#endif
}

bool Supported(const TextureDesc& desc, const Renderer& device)
{
    const auto& gpu = *device.pGpu;
    const forge::TextureUploadAlignment alignment{
        .Row = gpu.mUploadBufferTextureRowAlignment,
        .Texture = gpu.mUploadBufferTextureAlignment,
        .Upload = gpu.mUploadBufferAlignment,
    };
    return forge::ValidTextureExtent(desc.mWidth, desc.mHeight, TextureDimensionLimit(device)) &&
           forge::TextureUploadSize(desc.mWidth, desc.mHeight, alignment).has_value();
}

[[nodiscard]] Result<TextureDesc> ReadTextureDesc(FileStream& stream, const Renderer& device)
{
    // Forge 容器解析器填充采样数及其余输出字段。
    TextureDesc desc{}; // NOLINT(bugprone-invalid-enum-default-initialization)
#if PG_PLATFORM_IOS || PG_PLATFORM_ANDROID
    const bool read = loadKTXTextureDesc(&stream, &desc);
    desc.mHeight = std::max(1U, desc.mHeight);
#else
    const bool read = loadDDSTextureDesc(&stream, &desc);
#endif
    if (!read || desc.mWidth == 0 || desc.mHeight == 0 || desc.mDepth != 1 || desc.mArraySize != 1 ||
        desc.mMipLevels != 1 || desc.mFormat != TinyImageFormat_R8G8B8A8_SRGB)
    {
        return Failure(RendererError::kInvalidAsset);
    }
    if (!Supported(desc, device))
    {
        return Failure(RendererError::kTextureExtentUnsupported);
    }
    std::uint32_t size{};
    if (!util_get_surface_info(desc.mWidth, desc.mHeight, desc.mFormat, &size, nullptr, nullptr))
    {
        return Failure(RendererError::kInvalidAsset);
    }
#if PG_PLATFORM_IOS || PG_PLATFORM_ANDROID
    std::uint32_t mipBytes{};
    if (!Read(stream, mipBytes) || mipBytes != size)
    {
        return Failure(RendererError::kInvalidAsset);
    }
#endif
    if (size != fsGetStreamFileSize(&stream) - fsGetStreamSeekPosition(&stream))
    {
        return Failure(RendererError::kInvalidAsset);
    }
    return desc;
}

// Forge 的上传引擎使用图形队列。等待其信号量后提交纹理复制或完成缓冲上传。
class SceneUpload final
{
public:
    SceneUpload(Renderer& renderer, Queue* queue)
        : Device(renderer)
        , Graphics(queue)
    {
        const CmdPoolDesc pool{.pQueue = queue, .mTransient = true};
        initCmdPool(&Device, &pool, &Pool);
        if (Pool != nullptr)
        {
            CmdDesc desc{};
            desc.pPool = Pool;
            initCmd(&Device, &desc, &Command);
        }
    }
    SceneUpload(const SceneUpload&) = delete;
    SceneUpload& operator=(const SceneUpload&) = delete;
    SceneUpload(SceneUpload&&) = delete;
    SceneUpload& operator=(SceneUpload&&) = delete;
    ~SceneUpload()
    {
        if (Command != nullptr)
        {
            exitCmd(&Device, Command);
        }
        if (Pool != nullptr)
        {
            exitCmdPool(&Device, Pool);
        }
    }

    [[nodiscard]] Cmd* Get() const noexcept { return Command; }

    void Submit() const noexcept
    {
        endCmd(Command);
        FlushResourceUpdateDesc flush{};
        flushResourceUpdates(&flush);
        auto* command = Command;
        QueueSubmitDesc submit{};
        submit.ppCmds = &command;
        submit.mCmdCount = 1;
        submit.ppWaitSemaphores = &flush.pOutSubmittedSemaphore;
        submit.mWaitSemaphoreCount = 1;
        queueSubmit(Graphics, &submit);
        waitQueueIdle(Graphics);
    }

private:
    Renderer& Device;
    Queue* Graphics;
    CmdPool* Pool{};
    Cmd* Command{};
};

template <typename ReadRow>
bool ReadTextureRows(const TextureSubresourceUpdate& rows, ReadRow readRow)
{
    auto* row = rows.pMappedData;
    for (unsigned index = 0; index < rows.mRowCount; ++index)
    {
        if (!readRow(std::span(row, rows.mSrcRowStride)))
        {
            return false;
        }
        // 目标行距由 Forge 按设备要求计算。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        row += rows.mDstRowStride;
    }
    return true;
}

bool HasNativeTexture(const Texture* texture)
{
    if (texture == nullptr || texture->mWidth == 0 || texture->mHeight == 0)
    {
        return false;
    }
#ifdef DIRECT3D12
    return texture->mDx.pResource != nullptr &&
           texture->mDx.pResource->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D;
#elifdef VULKAN
    return texture->mVk.pImage != VK_NULL_HANDLE && texture->mVk.pSRVDescriptor != VK_NULL_HANDLE;
#else
    return texture->pTexture != nil && texture->pTexture.textureType == MTLTextureType2D;
#endif
}

template <typename Id, typename Objects>
void Retire(Objects& objects, Id id, SceneTransfers& transfers)
{
    const auto found = objects.find(id);
    if (found != objects.end())
    {
        transfers.Retire(found->second.Key);
        objects.erase(found);
    }
}
// 预建绑定节点，组提交时仅退役旧分配并接入新节点，不再分配或调用驱动。
template <typename Objects, typename Id, typename T>
[[nodiscard]] Result<ResourceCommit> StageBinding(SceneTransfers& transfers, Objects& objects, Id id,
                                                  const std::shared_ptr<T>& allocation, const SceneMeshLayout* layout)
{
    const auto pending = std::make_shared<Objects>();
    pending->emplace(id, typename Objects::mapped_type{.Key = {}, .View = allocation.get()});
    return TrackResource(transfers, allocation, layout,
                         [&transfers, &objects, pending, id](AllocationKey key) noexcept
                         {
                             pending->begin()->second.Key = key;
                             Retire(objects, id, transfers);
                             objects.merge(*pending);
                         });
}
} // namespace

bool HasNativeBuffer(const Buffer* buffer) noexcept
{
    if (buffer == nullptr)
    {
        return false;
    }
#ifdef DIRECT3D12
    return buffer->mDx.pResource != nullptr;
#elifdef VULKAN
    return buffer->mVk.pBuffer != VK_NULL_HANDLE && buffer->mVk.pAllocation != nullptr;
#else
    return buffer->pBuffer != nil;
#endif
}

void ForgeSceneResources::Remove::operator()(Buffer* value) const noexcept { removeResource(value); }
void ForgeSceneResources::Remove::operator()(Texture* value) const noexcept { removeResource(value); }

Result<ResourceCommit> ForgeSceneResources::LoadMesh(MeshId id, std::string_view member, UploadContext context) noexcept
{
    const std::string filename{member};
    FileStream stream{.pIO = nullptr, .mMode = FM_READ, .mUser = {}};
    if (!fsOpenStreamFromPath(RD_MESHES, filename.c_str(), FM_READ, &stream))
    {
        return Failure(RendererError::kAssetNotFound);
    }
    const std::unique_ptr<FileStream, CloseStream> close(&stream);
    auto file = ReadMeshLayout(stream);
    if (!file)
    {
        return Failure(RendererError::kInvalidAsset);
    }
    return UploadMesh(id, file->Draw, context,
                      [&](const auto& mapped) { return ReadMeshPayload(stream, *file, mapped); });
}

Result<ResourceCommit> ForgeSceneResources::PrepareMesh(MeshId id, const MeshInput& input, SceneMeshLayout layout,
                                                        UploadContext context) noexcept
{
    return UploadMesh(id, std::move(layout), context,
                      [&](const auto& mapped)
                      {
                          auto* indices = mapped.at(0)->pCpuMappedAddress;
                          std::memcpy(indices, input.Indices.data(), input.Indices.size());
                          ExpandIndices(indices, input.IndexCount, input.IndexStride);
                          std::memcpy(mapped.at(1)->pCpuMappedAddress, input.Positions.data(), input.Positions.size());
                          std::memcpy(mapped.at(2)->pCpuMappedAddress, input.Texcoords.data(), input.Texcoords.size());
                          return true;
                      });
}

template <typename Fill>
Result<ResourceCommit> ForgeSceneResources::UploadMesh(MeshId id, SceneMeshLayout layout, UploadContext context,
                                                       Fill fill) noexcept
{
    const auto mesh = std::make_shared<Mesh>();
    const std::array sizes{
        std::uint64_t{layout.IndexCount} * sizeof(std::uint32_t),
        std::uint64_t{layout.VertexCount} * kPositionBytes,
        std::uint64_t{layout.VertexCount} * kUvBytes,
    };
    constexpr std::array kStates{gIndexBufferState, gVertexBufferState, gVertexBufferState};
    constexpr std::array kTypes{
        DESCRIPTOR_TYPE_INDEX_BUFFER,
        DESCRIPTOR_TYPE_VERTEX_BUFFER,
        DESCRIPTOR_TYPE_VERTEX_BUFFER,
    };
    constexpr std::array kNames{"Scene indices", "Scene positions", "Scene UVs"};
    const bool unified = getUmaFlags() != UMA_SUPPORT_NONE;
#ifdef VULKAN
    const auto mapFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT | BUFFER_CREATION_FLAG_HOST_COHERENT;
#else
    const auto mapFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
#endif
    std::array<std::unique_ptr<Buffer, Remove>, 3> staging{};
    std::array<Buffer*, 3> mapped{};
    for (std::size_t i = 0; i < sizes.size(); ++i)
    {
        BufferDesc desc{};
        desc.mSize = sizes.at(i);
        desc.mMemoryUsage = unified ? RESOURCE_MEMORY_USAGE_CPU_TO_GPU : RESOURCE_MEMORY_USAGE_GPU_ONLY;
        desc.mFlags = unified ? mapFlags : BUFFER_CREATION_FLAG_NONE;
        desc.mDescriptors = DESCRIPTOR_TYPE_BUFFER_RAW | kTypes.at(i);
        desc.mStructStride = sizeof(std::uint32_t);
        desc.mElementCount = static_cast<std::uint32_t>(desc.mSize / sizeof(std::uint32_t));
        desc.mStartState = kStates.at(i);
        desc.pName = kNames.at(i);
        Buffer* buffer{};
        BufferLoadDesc load{};
        load.mDesc = desc;
        load.ppBuffer = &buffer;
        addResource(&load, nullptr);
        mesh->Buffers.at(i).reset(buffer);
        if (!HasNativeBuffer(buffer))
        {
            return Failure();
        }
        if (!unified)
        {
            desc = {};
            desc.mSize = sizes.at(i);
            desc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_ONLY;
            desc.mFlags = mapFlags;
            desc.mStartState = RESOURCE_STATE_GENERIC_READ;
            desc.pName = "Scene mesh upload";
            buffer = nullptr;
            load.mDesc = desc;
            addResource(&load, nullptr);
            staging.at(i).reset(buffer);
        }
        if (!HasNativeBuffer(buffer) || buffer->pCpuMappedAddress == nullptr)
        {
            return Failure();
        }
        mapped.at(i) = buffer;
    }
    if (!fill(mapped))
    {
        return Failure(RendererError::kInvalidAsset);
    }
    if (!unified)
    {
        const SceneUpload upload(*context.Device, context.Graphics);
        if (upload.Get() == nullptr)
        {
            return Failure();
        }
        for (std::size_t i = 0; i < sizes.size(); ++i)
        {
            BufferUpdateDesc update{};
            update.pBuffer = mesh->Buffers.at(i).get();
            update.mSize = sizes.at(i);
            update.pSrcBuffer = mapped.at(i);
            update.mCurrentState = kStates.at(i);
            beginUpdateResource(&update);
            endUpdateResource(&update);
        }
        beginCmd(upload.Get());
#ifdef VULKAN
        // v1.63 的上传引擎和 Renderer 选择同一图形队列。这里补齐缓冲的复制写入到着色器读取依赖。
        std::array<BufferBarrier, 3> barriers{};
        for (std::size_t i = 0; i < barriers.size(); ++i)
        {
            auto& barrier = barriers.at(i);
            barrier.pBuffer = mesh->Buffers.at(i).get();
            barrier.mCurrentState = RESOURCE_STATE_COPY_DEST;
            barrier.mNewState = kStates.at(i);
        }
        cmdResourceBarrier(upload.Get(), static_cast<std::uint32_t>(barriers.size()), barriers.data(), 0, nullptr, 0,
                           nullptr);
#endif
        upload.Submit();
    }
    mesh->Layout = std::move(layout);
    return StageBinding(*context.Transfers, Meshes, id, mesh, &mesh->Layout);
}

Result<ResourceCommit> ForgeSceneResources::LoadTexture(TextureId id, std::string_view member,
                                                        UploadContext context) noexcept
{
    const std::string filename{member};
    FileStream stream{.pIO = nullptr, .mMode = FM_READ, .mUser = {}};
    if (!fsOpenStreamFromPath(RD_TEXTURES, filename.c_str(), FM_READ, &stream))
    {
        return Failure(RendererError::kAssetNotFound);
    }
    const std::unique_ptr<FileStream, CloseStream> close(&stream);
    auto desc = ReadTextureDesc(stream, *context.Device);
    if (!desc)
    {
        return std::unexpected(desc.error());
    }
    return UploadTexture(id, *desc, context, [&](auto row)
                         { return fsReadFromStream(&stream, row.data(), row.size_bytes()) == row.size_bytes(); });
}

Result<ResourceCommit> ForgeSceneResources::PrepareTexture(TextureId id, const TextureInput& input,
                                                           UploadContext context) noexcept
{
    // Forge 的 SampleCount 没有零值，显式指定单采样。
    TextureDesc desc{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    desc.mWidth = input.Width;
    desc.mHeight = input.Height;
    desc.mDepth = 1;
    desc.mArraySize = 1;
    desc.mMipLevels = 1;
    desc.mSampleCount = SAMPLE_COUNT_1;
    desc.mFormat = TinyImageFormat_R8G8B8A8_SRGB;
    desc.mDescriptors = DESCRIPTOR_TYPE_TEXTURE;
    if (!Supported(desc, *context.Device))
    {
        return Failure(RendererError::kTextureExtentUnsupported);
    }
    auto pixels = input.Pixels;
    return UploadTexture(id, desc, context,
                         [&](auto row)
                         {
                             if (row.size_bytes() != std::size_t{input.Width} * 4 || row.size_bytes() > pixels.size())
                             {
                                 return false;
                             }
                             std::memcpy(row.data(), pixels.data(), row.size_bytes());
                             pixels = pixels.subspan(row.size_bytes());
                             return true;
                         });
}

template <typename ReadRow>
Result<ResourceCommit> ForgeSceneResources::UploadTexture(TextureId id, TextureDesc desc, UploadContext context,
                                                          ReadRow readRow) noexcept
{
    auto owned = CreateTexture(desc, context, readRow);
    if (!owned)
    {
        return std::unexpected(owned.error());
    }
    return StageBinding(*context.Transfers, Textures, id, std::shared_ptr<Texture>(std::move(*owned)), nullptr);
}

template <typename ReadRow>
Result<ForgeSceneResources::Image> ForgeSceneResources::CreateTexture(TextureDesc desc, UploadContext context,
                                                                      ReadRow readRow) noexcept
{
    desc.mFlags |= TEXTURE_CREATION_FLAG_FORCE_2D;
    desc.mStartState = RESOURCE_STATE_COPY_DEST;
    Texture* texture{};
#ifdef VULKAN
    addTexture(context.Device, &desc, &texture);
#else
    TextureLoadDesc load{};
    load.ppTexture = &texture;
    // 描述符分支使用 TextureLoadDesc 的 pDesc 成员。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    load.pDesc = &desc;
    addResource(&load, nullptr);
#endif
    std::unique_ptr<Texture, Remove> owned(texture);
    if (!HasNativeTexture(texture))
    {
        return Failure();
    }
    const SceneUpload upload(*context.Device, context.Graphics);
    auto* cmd = upload.Get();
    if (cmd == nullptr)
    {
        return Failure();
    }
    TextureUpdateDesc update{};
    update.pTexture = texture;
    update.mCurrentState = RESOURCE_STATE_COPY_DEST;
    update.pCmd = cmd;
    beginUpdateResource(&update);
    const auto& range = update.mInternal.mMappedRange;
    const bool mapped = range.pData != nullptr;
    const bool read = mapped && ReadTextureRows(update.getSubresourceUpdateDesc(0, 0), readRow);
    if (!read)
    {
        // beginUpdateResource 持有临时 staging 空间，完成本批后可回收。
        beginCmd(cmd);
        upload.Submit();
        return mapped ? Failure(RendererError::kInvalidAsset) : Failure();
    }
#ifdef VULKAN
    const auto flushed = vmaFlushAllocation(context.Device->mVk.pVmaAllocator, range.pBuffer->mVk.pAllocation,
                                            range.mOffset, range.mSize);
    if (flushed == VK_ERROR_DEVICE_LOST)
    {
        return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kDeviceLost,
                                                 NativeErrorCode{.Source = kVkResultSource, .Value = flushed}));
    }
    if (flushed != VK_SUCCESS)
    {
        beginCmd(cmd);
        upload.Submit();
        return Failure();
    }
#endif
    beginCmd(cmd);
#ifdef VULKAN
    TextureBarrier initial{};
    initial.pTexture = texture;
    initial.mCurrentState = RESOURCE_STATE_UNDEFINED;
    initial.mNewState = RESOURCE_STATE_COPY_DEST;
    cmdResourceBarrier(cmd, 0, nullptr, 1, &initial, 0, nullptr);
#endif
    endUpdateResource(&update);
#if defined(DIRECT3D12) || defined(VULKAN)
    TextureBarrier sampled{};
    sampled.pTexture = texture;
    sampled.mCurrentState = RESOURCE_STATE_COPY_DEST;
    sampled.mNewState = RESOURCE_STATE_SHADER_RESOURCE;
    cmdResourceBarrier(cmd, 0, nullptr, 1, &sampled, 0, nullptr);
#endif
    upload.Submit();
    return owned;
}

void ForgeSceneResources::RemoveSampler::operator()(Sampler* value) const noexcept { removeSampler(Device, value); }

Status ForgeSceneResources::CreateDefaults(Renderer& device, Queue* graphics) noexcept
{
    if (Defaults)
    {
        return std::unexpected(MakeRendererError(RendererStage::kOpen, RendererError::kInvalidState));
    }
    const auto texture = [&](ConstantPixel pixel) -> Result<Image>
    {
        // Forge 要求显式设置非零采样数。
        TextureDesc desc{}; // NOLINT(bugprone-invalid-enum-default-initialization)
        desc.mWidth = 1;
        desc.mHeight = 1;
        desc.mDepth = 1;
        desc.mArraySize = 1;
        desc.mMipLevels = 1;
        desc.mSampleCount = SAMPLE_COUNT_1;
        desc.mFormat = TinyImageFormat_R8G8B8A8_SRGB;
        desc.mDescriptors = DESCRIPTOR_TYPE_TEXTURE;
        return CreateTexture(desc, {.Graphics = graphics, .Device = &device, .Transfers = nullptr},
                             [&](auto row)
                             {
                                 if (row.size_bytes() != pixel.size())
                                 {
                                     return false;
                                 }
                                 std::memcpy(row.data(), pixel.data(), pixel.size());
                                 return true;
                             });
    };
    const auto buffer = [](std::uint32_t value) -> Result<Storage>
    {
        Buffer* raw{};
        BufferLoadDesc load{};
        load.ppBuffer = &raw;
        load.mDesc.mSize = sizeof(value);
        load.mDesc.mStructStride = sizeof(value);
        load.mDesc.mElementCount = 1;
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_BUFFER_RAW;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
#ifdef VULKAN
        load.mDesc.mFlags |= BUFFER_CREATION_FLAG_HOST_COHERENT;
#endif
        load.mDesc.mStartState = RESOURCE_STATE_GENERIC_READ;
        load.mDesc.pName = "Device zero";
        addResource(&load, nullptr);
        Storage owned(raw);
        if (!HasNativeBuffer(raw) || raw->pCpuMappedAddress == nullptr)
        {
            return Failure();
        }
        std::memcpy(raw->pCpuMappedAddress, &value, sizeof(value));
        return owned;
    };
    const auto sampler = [&] -> Result<Filter>
    {
        SamplerDesc desc{};
        desc.mMinFilter = FILTER_LINEAR;
        desc.mMagFilter = FILTER_LINEAR;
        desc.mMipMapMode = MIPMAP_MODE_LINEAR;
        desc.mAddressU = ADDRESS_MODE_CLAMP_TO_EDGE;
        desc.mAddressV = ADDRESS_MODE_CLAMP_TO_EDGE;
        desc.mAddressW = ADDRESS_MODE_CLAMP_TO_EDGE;
        desc.mCompareFunc = CMP_NEVER;
        Sampler* raw{};
        addSampler(&device, &desc, &raw);
        Filter owned(raw, RemoveSampler{.Device = &device});
        if (!owned)
        {
            return Failure();
        }
#ifdef VULKAN
        if (raw->mVk.pSampler == VK_NULL_HANDLE)
        {
            return Failure();
        }
#elifdef METAL
        if (raw->pSamplerState == nil)
        {
            return Failure();
        }
#endif
        return owned;
    };
    auto defaults = Constants::Create(texture, buffer, sampler);
    if (!defaults)
    {
        const auto& error = defaults.error();
        return std::unexpected(MakeRendererError(RendererStage::kOpen, GetRendererCause(error), error.Native()));
    }
    Defaults.emplace(std::move(*defaults));
    return {};
}

const SceneMeshLayout& ForgeSceneResources::MeshLayout(MeshId id) const noexcept { return Meshes.at(id).View->Layout; }
std::optional<ForgeSceneMeshBuffers> ForgeSceneResources::FindMesh(MeshId id) const noexcept
{
    const auto it = Meshes.find(id);
    if (it == Meshes.end())
    {
        return std::nullopt;
    }
    const auto& buffers = it->second.View->Buffers;
    return ForgeSceneMeshBuffers{
        .Indices = buffers.at(0).get(),
        .Positions = buffers.at(1).get(),
        .Texcoords = buffers.at(2).get(),
    };
}
Texture* ForgeSceneResources::FindTexture(TextureId id) const noexcept
{
    const auto it = Textures.find(id);
    return it == Textures.end() ? nullptr : it->second.View;
}
Status ForgeSceneResources::Record(const SceneDrawData& scene, FrameCommands& commands) const noexcept
{
    const auto record = [&](const auto& resources, auto id) -> Status
    {
        const auto it = resources.find(id);
        if (it == resources.end())
        {
            return Failure(RendererError::kInvalidReference);
        }
        return commands.Record(it->second.Key);
    };
    for (const auto& draw : scene.Records)
    {
        if (const auto result = record(Meshes, draw.Mesh); !result)
        {
            return result;
        }
    }
    for (const auto texture : scene.Materials)
    {
        if (const auto result = record(Textures, texture); !result)
        {
            return result;
        }
    }
    return {};
}

void ForgeSceneResources::Release(MeshId id, SceneTransfers& transfers) noexcept { Retire(Meshes, id, transfers); }
void ForgeSceneResources::Release(TextureId id, SceneTransfers& transfers) noexcept { Retire(Textures, id, transfers); }

void ForgeSceneResources::Clear() noexcept
{
    Meshes.clear();
    Textures.clear();
}
} // namespace pg::renderer::detail
