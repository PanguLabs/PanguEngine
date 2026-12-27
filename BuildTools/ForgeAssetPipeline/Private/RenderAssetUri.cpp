#include "RenderAssetUri.h"

#include <PortableAssetPath.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>

namespace pg::build
{
// 固定 cgltf 保留 JSON token 的原始字节。转换器和依赖发现须使用同一文件名。
bool DecodeBufferUri(char* storage)
{
    if (storage == nullptr)
    {
        return false;
    }
    std::string value(storage);
    if (value.contains('\\'))
    {
        const auto json = nlohmann::json::parse('"' + value + '"', nullptr, false);
        if (!json.is_string())
        {
            return false;
        }
        value = json.get_ref<const std::string&>();
    }
    if (!value.starts_with("data:"))
    {
        const auto decoded = asset::DecodeGltfExternalUri(value);
        if (!decoded)
        {
            return false;
        }
        value = *decoded;
    }
    if (value.contains('\0'))
    {
        return false;
    }
    value.push_back('\0');
    std::ranges::copy(value, storage);
    return true;
}
} // namespace pg::build
