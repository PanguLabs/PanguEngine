#pragma once
#include <AssetHandle.h>
#include <AssetSource.h>
#include <InputMapping.h>
#include <PanguInputExport.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::input
{
// MappingAsset 已用于旧项目的源文件登记。
struct PG_INPUT_API MappingProduct
{
    MappingContext Mapping;
};

struct MappingMember
{
    MappingId Id;
    std::string Path;
    std::uint64_t Digest{};
};

// 按启动登记顺序返回成员，未激活的映射也必须在索引中。
[[nodiscard]] PG_INPUT_API Result<std::vector<MappingMember>>
ValidateCookedIndex(asset::ByteView index, std::span<const MappingId> selected,
                    std::span<const MappingActivation> initial, std::string& diagnostic);
// 由宿主在第一次映射请求前传入本来源已验证的索引成员。保留原快照，零映射无需读索引。
[[nodiscard]] PG_INPUT_API Result<asset::AssetSource> BindMappingIndex(const asset::AssetSource& source,
                                                                       std::span<const MappingMember> entries);
[[nodiscard]] PG_INPUT_API Status RegisterMappingLoader(module::RegistrationContext& context) noexcept;
} // namespace pg::input

namespace pg::asset
{
template <>
struct AssetType<input::MappingProduct>
{
    static constexpr std::string_view kKind = "InputMapping";
};
} // namespace pg::asset
