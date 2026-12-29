#pragma once

#include <InputManifest.h>
#include <MappingAsset.h>
#include <PanguInputExport.h>
#include <Result.h>

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::input
{
// 目录装配与启动选择分离，索引在同一来源只解析一次。
struct CookedMappingIndex
{
    std::vector<MappingMember> Members;
    std::vector<MappingActivation> InitialMappings;
};
[[nodiscard]] PG_INPUT_API Result<CookedMappingIndex> ParseCookedIndex(asset::ByteView index, std::string& diagnostic);
[[nodiscard]] PG_INPUT_API Result<std::vector<MappingMember>>
SelectCookedMappings(const CookedMappingIndex& index, std::span<const MappingId> selected,
                     std::span<const MappingActivation> initial, std::string& diagnostic);

struct MappingBundle
{
    std::vector<MappingContext> Mappings;
    std::vector<MappingActivation> InitialMappings;
};

// 源回调以 Assets 为根，Recipe 回调以 CompiledAssets 为根。读取器负责实际文件的访问边界。
using ReadAsset = std::function<Result<std::vector<std::byte>>(std::string_view)>;

// 宿主可将诊断保存在本次启动或 Play 的报告中。
[[nodiscard]] PG_INPUT_API Result<MappingBundle> LoadSources(const InputManifest& manifest, const ReadAsset& read,
                                                             std::string& diagnostic);
[[nodiscard]] PG_INPUT_API Result<MappingBundle> LoadRecipes(const InputManifest& manifest, const ReadAsset& read,
                                                             std::string& diagnostic);
[[nodiscard]] PG_INPUT_API Result<MappingBundle> LoadCookedMappings(std::span<const MappingId> selected,
                                                                    std::span<const MappingActivation> initial,
                                                                    const ReadAsset& read, std::string& diagnostic);

[[nodiscard]] inline Result<MappingBundle> LoadSources(const InputManifest& manifest, const ReadAsset& read)
{
    std::string diagnostic;
    return LoadSources(manifest, read, diagnostic);
}

[[nodiscard]] inline Result<MappingBundle> LoadRecipes(const InputManifest& manifest, const ReadAsset& read)
{
    std::string diagnostic;
    return LoadRecipes(manifest, read, diagnostic);
}
} // namespace pg::input
