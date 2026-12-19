#pragma once

#include <InputMapping.h>
#include <string>
#include <vector>

namespace pg::input
{
struct MappingAsset
{
    MappingId Id;
    // 项目 Assets 目录下的规范化相对路径。
    std::string Path;
};

struct InputManifest
{
    std::vector<MappingAsset> Mappings;
    std::vector<MappingActivation> InitialMappings;
};
} // namespace pg::input
