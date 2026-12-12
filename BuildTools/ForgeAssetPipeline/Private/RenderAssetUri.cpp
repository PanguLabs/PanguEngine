#include "RenderAssetUri.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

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
        constexpr std::string_view kDigits = "0123456789abcdefABCDEF";
        const auto hexDigit = [&](char digit)
        {
            const auto pos = kDigits.find(digit);
            if (pos == std::string_view::npos)
            {
                return -1;
            }
            return static_cast<int>(pos >= 16 ? pos - 6 : pos);
        };
        std::size_t written = 0;
        for (std::size_t i = 0; i < value.size(); ++i)
        {
            char byte = value.at(i);
            if (byte == '%')
            {
                if (value.size() - i < 3)
                {
                    return false;
                }
                const int high = hexDigit(value.at(++i));
                const int low = hexDigit(value.at(++i));
                if (high < 0 || low < 0)
                {
                    return false;
                }
                byte = static_cast<char>((high * 16) + low);
            }
            // Forge 文件系统统一把反斜杠解释为目录分隔符，依赖图也必须使用同一路径。
            value.at(written++) = byte == '\\' ? '/' : byte;
        }
        value.resize(written);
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
