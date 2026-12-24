#include "GameInputAssets.h"
#include "DesktopLaunch.h"
#include "InputAssets.h"
#include "ProjectSelection.h"
#include "Result.h"
#include <ModuleError.h>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::project
{
namespace
{
namespace fs = std::filesystem;
Result<std::vector<std::byte>> ReadMember(const fs::path& root, std::string_view name)
{
    const auto invalid = std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    const fs::path relative{std::u8string{name.begin(), name.end()}};
    // LoadRecipes 已逐个核对清单和固定的 ID 文件名，再检查文件系统实际指向。
    if (!root.is_absolute() || root.filename() != "CompiledAssets" || relative.has_root_path() ||
        relative.parent_path() != "Input" || (name != "Input/index.json" && !name.ends_with(".input.recipe")))
    {
        return invalid;
    }
    std::error_code ec;
    const auto parent = fs::canonical(root.parent_path(), ec);
    if (ec)
    {
        return invalid;
    }
    const auto file = fs::canonical(root / relative, ec);
    if (ec || file != parent / root.filename() / relative || !fs::is_regular_file(file, ec))
    {
        return invalid;
    }
    std::ifstream stream(file, std::ios::binary);
    stream.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(stream.tellg());
    if (size <= 0 || std::cmp_greater(size, std::numeric_limits<std::streamsize>::max()))
    {
        return invalid;
    }
    if (!stream.seekg(0))
    {
        return invalid;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- 二进制流通过 char 写入字节存储。
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad())
    {
        return invalid;
    }
    return bytes;
}
} // namespace
Result<input::MappingBundle> ReadBundleInput(std::string_view settings, std::string_view assetRoot,
                                             std::string& diagnostic)
{
    ProjectSelection selection;
    if (const auto status = ReadDesktopSettings(settings, selection, diagnostic); !status)
    {
        return std::unexpected(status.error());
    }
    selection.AssetRoot = assetRoot;
    return ReadGameInput(selection, diagnostic);
}

Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error)
{
    return ReadGameInput(selection, error, {});
}
Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error,
                                           const std::function<void(std::string_view)>& onRead)
{
    const fs::path root{std::u8string{selection.AssetRoot.begin(), selection.AssetRoot.end()}};
    return input::LoadRecipes(
        selection.Input,
        [&](std::string_view name)
        {
            if (onRead)
            {
                onRead(name);
            }
            return ReadMember(root, name);
        },
        error);
}
} // namespace pg::project
