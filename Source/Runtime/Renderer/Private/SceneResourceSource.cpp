#include "FrameBackend.h"
#include "SceneDrawData.h"
#include "SceneTransfers.h"
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>
#include <functional>
#include <memory>

#include <SceneResourceSource.h>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <span>
#include <utility>

namespace pg::renderer::detail
{
namespace
{
using Bytes = std::span<const std::byte>;

[[nodiscard]] auto Invalid() noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kInvalidAsset));
}

template <typename T = std::uint32_t>
T Read(Bytes bytes, std::size_t offset) noexcept
{
    T result{};
    std::memcpy(&result, bytes.subspan(offset, sizeof(T)).data(), sizeof(T));
    if constexpr (std::endian::native == std::endian::big)
    {
        return std::byteswap(result);
    }
    return result;
}

[[nodiscard]] Result<SceneMeshLayout> Decode(const MeshInput& mesh) noexcept
{
    constexpr std::uint64_t kDrawSize = 20;
    if (mesh.DrawCount == 0 || mesh.DrawCount > kSceneBatchCapacity ||
        (mesh.IndexStride != 2 && mesh.IndexStride != 4) || mesh.Draws.size() != mesh.DrawCount * kDrawSize ||
        mesh.Indices.size() != std::uint64_t{mesh.IndexCount} * mesh.IndexStride ||
        mesh.Positions.size() != std::uint64_t{mesh.VertexCount} * 12 ||
        mesh.Texcoords.size() != std::uint64_t{mesh.VertexCount} * 4)
    {
        return Invalid();
    }
    SceneMeshLayout layout{.IndexCount = mesh.IndexCount, .VertexCount = mesh.VertexCount, .Ranges = {}};
    std::uint32_t first{};
    for (std::size_t offset = 0; offset < mesh.Draws.size(); offset += kDrawSize)
    {
        const auto draw = mesh.Draws.subspan(offset, kDrawSize);
        const auto count = Read(draw, 0);
        if (count > mesh.IndexCount - first || Read(draw, 4) != 1 || Read(draw, 8) != first || Read(draw, 12) != 0 ||
            Read(draw, 16) != 0)
        {
            return Invalid();
        }
        layout.Ranges.push_back({.FirstIndex = first, .IndexCount = count});
        first += count;
    }
    if (first != mesh.IndexCount || !ValidateSceneMesh(layout))
    {
        return Invalid();
    }
    for (std::size_t offset = 0; offset < mesh.Indices.size(); offset += mesh.IndexStride)
    {
        const auto index =
            mesh.IndexStride == 2 ? Read<std::uint16_t>(mesh.Indices, offset) : Read(mesh.Indices, offset);
        if (index >= mesh.VertexCount)
        {
            return Invalid();
        }
    }
    for (std::size_t offset = 0; offset < mesh.Positions.size(); offset += 4)
    {
        if (!std::isfinite(std::bit_cast<float>(Read(mesh.Positions, offset))))
        {
            return Invalid();
        }
    }
    constexpr unsigned kHalfExponent = 0x7c00U;
    for (std::size_t offset = 0; offset < mesh.Texcoords.size(); offset += 2)
    {
        if ((Read<std::uint16_t>(mesh.Texcoords, offset) & kHalfExponent) == kHalfExponent)
        {
            return Invalid();
        }
    }
    return layout;
}

template <typename ReadInput>
[[nodiscard]] Result<ResourceCommit> ReadProtected(SceneTransfers& transfers, InputPin pin, ReadInput read) noexcept
{
    const auto key = transfers.Begin(std::move(pin));
    if (!key)
    {
        return std::unexpected(key.error());
    }
    auto candidate = read();
    transfers.ReadEnded(*key);
    // 无窗口时也不让一批同步上传占用输入，销毁仍统一发生在宿主领取通知时。
    transfers.Collect();
    return candidate;
}
} // namespace

Result<ResourceCommit> TrackResource(SceneTransfers& transfers, InputPin allocation, const SceneMeshLayout* layout,
                                     std::function<void(AllocationKey)> publish) noexcept
{
    class Candidate final : public PreparedResource
    {
    public:
        Candidate(SceneTransfers& transfers, AllocationKey key, const InputPin& allocation,
                  const SceneMeshLayout* layout, std::function<void(AllocationKey)> publish)
            : Transfers(&transfers)
            , Key(key)
            , Storage(allocation)
            , MeshLayout(layout)
            , Publish(std::move(publish))
        {
        }
        Candidate(const Candidate&) = delete;
        Candidate& operator=(const Candidate&) = delete;
        Candidate(Candidate&&) = delete;
        Candidate& operator=(Candidate&&) = delete;
        ~Candidate() override
        {
            if (Publish && !Storage.expired())
            {
                Transfers->Retire(Key);
            }
        }
        [[nodiscard]] const SceneMeshLayout* Layout() const noexcept override
        {
            return Storage.expired() ? nullptr : MeshLayout;
        }
        void Commit() noexcept override
        {
            if (Publish && !Storage.expired())
            {
                Publish(Key);
                Publish = nullptr;
            }
        }

    private:
        SceneTransfers* Transfers;
        AllocationKey Key;
        std::weak_ptr<const void> Storage;
        const SceneMeshLayout* MeshLayout;
        std::function<void(AllocationKey)> Publish;
    };
    // 独立控制块只归本代次的登记项持有，即使分配另有别名，关闭后也不会回调旧后端。
    const InputPin registration = std::make_shared<InputPin>(std::move(allocation));
    const auto key = transfers.Track(registration);
    if (!key)
    {
        return std::unexpected(key.error());
    }
    return std::make_unique<Candidate>(transfers, *key, registration, layout, std::move(publish));
}

Result<ResourceCommit> FrameBackend::PrepareMesh(MeshId id, MeshInput input) noexcept
{
    return ReadProtected(Transfers(), std::move(input.Pin),
                         [&]
                         {
                             return Decode(input).and_then([&](SceneMeshLayout layout)
                                                           { return UploadMesh(id, input, std::move(layout)); });
                         });
}

Result<ResourceCommit> FrameBackend::PrepareTexture(TextureId id, TextureInput input) noexcept
{
    return ReadProtected(Transfers(), std::move(input.Pin),
                         [&] -> Result<ResourceCommit>
                         {
                             const auto area = std::uint64_t{input.Width} * input.Height;
                             if (area == 0 || area > std::numeric_limits<std::size_t>::max() / 4 ||
                                 input.Pixels.size() != area * 4)
                             {
                                 return Invalid();
                             }
                             return UploadTexture(id, input);
                         });
}
} // namespace pg::renderer::detail
