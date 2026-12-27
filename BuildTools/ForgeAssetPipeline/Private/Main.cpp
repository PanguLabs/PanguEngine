#include "GeometryOutput.h"
#include "PathEncoding.h"
#include "RenderAssetInputs.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <IMemory.h>

namespace
{
int ReadMesh(const std::filesystem::path& root, const std::filesystem::path& key, const std::filesystem::path& stage,
             const std::filesystem::path& manifest)
{
    std::vector<std::filesystem::path> files;
    std::optional<std::span<const std::filesystem::path>> declared;
    if (!manifest.empty())
    {
        std::ifstream stream(manifest, std::ios::binary);
        std::string line;
        while (std::getline(stream, line))
        {
            files.emplace_back(std::u8string(line.begin(), line.end()));
        }
        if (!stream.eof())
        {
            std::cerr << "Cannot read declared Forge buffer paths\n";
            return 1;
        }
        declared = files;
    }
    if (!initMemAlloc(nullptr))
    {
        std::cerr << "Cannot initialize Forge allocator\n";
        return 1;
    }
    const auto inputs = pg::build::ReadRenderAssetInputs(root, key, stage, declared);
    exitMemAlloc();
    if (!inputs)
    {
        std::cerr << inputs.error() << '\n';
        return 1;
    }
    for (const auto& input : *inputs)
    {
        std::cout << pg::build::plugin::PathToUtf8(input, true) << '\n';
    }
    return 0;
}
} // namespace

#ifdef _WIN32
// Windows CRT 固定要求此入口名称及外部链接。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc >= 3 && argc <= 6)
    {
        std::vector<std::filesystem::path> arguments;
        for (const auto* argument : std::span(argv, static_cast<std::size_t>(argc)))
        {
            arguments.emplace_back(argument);
        }
        const auto operation = pg::build::plugin::PathToUtf8(arguments.at(1));
        const bool classify = argc == 4 && arguments.at(3) == "--classify";
        if (operation == "validate-mesh" && (argc == 3 || classify))
        {
            const auto result = pg::build::ValidateGeometry(arguments.at(2));
            if (!result)
            {
                std::cerr << "Incomplete Forge mesh or unsupported GeometryTF layout: " << result.error().Reason
                          << '\n';
                if (!classify || result.error().ReadFailed)
                {
                    return 1;
                }
            }
            if (classify)
            {
                const auto completion =
                    result ? pg::build::kValidGeometryCompletion : pg::build::kInvalidGeometryCompletion;
                std::error_code error;
                if (!std::filesystem::create_directory(completion, error))
                {
                    std::cerr << "Cannot publish Forge mesh validation result\n";
                    return 1;
                }
            }
            return result ? 0 : pg::build::kInvalidGeometryExitCode;
        }
        if (operation == "mesh" && argc >= 4)
        {
            return ReadMesh(arguments.at(2), arguments.at(3), argc >= 5 ? arguments.at(4) : std::filesystem::path{},
                            argc == 6 ? arguments.at(5) : std::filesystem::path{});
        }
        if (operation == "texture" && argc >= 4 && argc <= 5)
        {
            std::uint32_t maxSize{};
            if (argc == 5)
            {
                const auto limit = pg::build::plugin::PathToUtf8(arguments.at(4));
                const auto* const end = std::string_view{limit}.substr(limit.size()).data();
                const auto parsed = std::from_chars(limit.data(), end, maxSize);
                if (parsed.ec != std::errc{} || parsed.ptr != end || maxSize == 0)
                {
                    std::cerr << "Texture size limit must be a positive integer\n";
                    return 2;
                }
            }
            const auto result = pg::build::StageRenderTexture(arguments.at(2), arguments.at(3), maxSize);
            if (!result)
            {
                std::cerr << result.error() << '\n';
                return 1;
            }
            return 0;
        }
    }
    std::cerr << "Usage: PanguRenderAssetTool mesh <root> <key> [stage [declared-buffers]] | texture <source> "
                 "<destination> [max-size] "
                 "| validate-mesh <candidate> [--classify]\n";
    return 2;
}
