#pragma once
#include <AssetHandle.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <PanguApplicationExport.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string_view>

namespace pg::app
{
// Shader 提供方只交付反射出的资源槽位需求。每一位代表一个由管线布局定义的绑定。
struct PG_APPLICATION_API ShaderInterface
{
    std::uint64_t RequiredBindings{};
};

// 宿主线程持有的管线绑定。各阶段通过稳定句柄读取本次接纳的接口。
struct ShaderPipelineBinding
{
    std::uint64_t AvailableBindings{};
    std::map<asset::ProductId, asset::AssetHandle<ShaderInterface>> Stages;
    std::uint64_t InterfaceChecks{};
};

struct PG_APPLICATION_API TextureAsset
{
    asset::Bytes Storage;
    std::uint32_t Width{};
    std::uint32_t Height{};
    // 单层 RGBA8 sRGB，视图与 Storage 共寿命。
    [[nodiscard]] asset::ByteView Pixels() const noexcept { return Storage; }
};

struct PG_APPLICATION_API MeshAsset
{
    asset::Bytes Storage;
    std::uint32_t VertexCount{};
    std::uint32_t IndexCount{};
    std::uint32_t IndexStride{};
    // 紧密排列的小端字节，三角形索引后的位置和 UV 不保证自然对齐。
    std::uint32_t DrawCount{};
    [[nodiscard]] asset::ByteView Draws() const noexcept
    {
        return asset::ByteView{Storage}.first(std::size_t{DrawCount} * 20U);
    }
    [[nodiscard]] asset::ByteView Indices() const noexcept
    {
        return asset::ByteView{Storage}.subspan(std::size_t{DrawCount} * 20U, std::size_t{IndexCount} * IndexStride);
    }
    [[nodiscard]] asset::ByteView Positions() const noexcept
    {
        return asset::ByteView{Storage}.last(std::size_t{VertexCount} * 16U).first(std::size_t{VertexCount} * 12U);
    }
    [[nodiscard]] asset::ByteView Texcoords() const noexcept
    {
        return asset::ByteView{Storage}.last(std::size_t{VertexCount} * 4U);
    }
};

struct PG_APPLICATION_API MaterialAsset
{
    explicit MaterialAsset(const asset::AssetDependency& edge)
        : BaseColor(edge.Id)
        , Load(edge.Load)
        , Location(edge.Location)
    {
    }
    ~MaterialAsset() = default;
    MaterialAsset(const MaterialAsset&) = delete;
    MaterialAsset& operator=(const MaterialAsset&) = delete;
    MaterialAsset(MaterialAsset&&) noexcept = default;
    MaterialAsset& operator=(MaterialAsset&&) noexcept = default;
    asset::AssetRef<TextureAsset> BaseColor;
    asset::LoadPolicy Load{};
    asset::LocationPolicy Location{};
    // 只在父借用期内使用，指向装配时固定的具体 Hard 子版本。Soft 仅保留引用。
    const TextureAsset* BoundTexture{};
};
[[nodiscard]] PG_APPLICATION_API Status RegisterRenderLoaders(module::RegistrationContext& context) noexcept;
} // namespace pg::app
namespace pg::asset
{
template <>
struct AssetType<app::ShaderInterface>
{
    static constexpr std::string_view kKind = "Shader";
};
template <>
struct AssetType<app::MeshAsset>
{
    static constexpr std::string_view kKind = "Mesh";
};
template <>
struct AssetType<app::TextureAsset>
{
    static constexpr std::string_view kKind = "Texture";
};
template <>
struct AssetType<app::MaterialAsset>
{
    static constexpr std::string_view kKind = "Material";
};
} // namespace pg::asset
