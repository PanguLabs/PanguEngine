#include "SceneSourceFile.h"

#include <SceneContentTypes.h>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <string>

namespace pg::editor::detail
{
std::optional<std::string> ReadSceneSourceFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return std::nullopt;
    }
    std::string bytes;
    std::array<char, 8192> buffer{};
    while (input.read(buffer.data(), static_cast<std::streamsize>(buffer.size())))
    {
        if (bytes.size() > scene::kMaxSceneSourceBytes - buffer.size())
        {
            return std::nullopt;
        }
        bytes.append(buffer.data(), buffer.size());
    }
    const auto remaining = static_cast<std::size_t>(input.gcount());
    if (input.bad() || !input.eof() || remaining > scene::kMaxSceneSourceBytes - bytes.size())
    {
        return std::nullopt;
    }
    bytes.append(buffer.data(), remaining);
    return bytes;
}
} // namespace pg::editor::detail
