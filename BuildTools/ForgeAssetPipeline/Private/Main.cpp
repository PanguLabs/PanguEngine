#include "GeometryOutput.h"
#include "PathEncoding.h"
#include "RenderAssetInputs.h"

#include <cstddef>
#include <filesystem>
#include <iostream>
#include <span>
#include <vector>

#include <IMemory.h>

namespace
{
int ReadMesh(const std::filesystem::path& root, const std::filesystem::path& key, const std::filesystem::path& stage)
{
    if (!initMemAlloc(nullptr))
    {
        std::cerr << "Cannot initialize Forge allocator\n";
        return 1;
    }
    const auto inputs = pg::build::ReadRenderAssetInputs(root, key, stage);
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
    if (argc >= 3 && argc <= 5)
    {
        std::vector<std::filesystem::path> arguments;
        for (const auto* argument : std::span(argv, static_cast<std::size_t>(argc)))
        {
            arguments.emplace_back(argument);
        }
        const auto operation = pg::build::plugin::PathToUtf8(arguments.at(1));
        if (operation == "validate-mesh" && argc == 3)
        {
            const auto result = pg::build::ValidateGeometry(arguments.at(2));
            if (!result)
            {
                std::cerr << "Incomplete Forge mesh or unsupported GeometryTF layout: " << result.error() << '\n';
                return 1;
            }
            return 0;
        }
        if (operation == "mesh" && argc >= 4)
        {
            return ReadMesh(arguments.at(2), arguments.at(3), argc == 5 ? arguments.at(4) : std::filesystem::path{});
        }
        if (operation == "texture" && argc == 4)
        {
            const auto result = pg::build::StageRenderTexture(arguments.at(2), arguments.at(3));
            if (!result)
            {
                std::cerr << result.error() << '\n';
                return 1;
            }
            return 0;
        }
    }
    std::cerr << "Usage: PanguRenderAssetTool mesh <root> <key> [stage] | texture <source> <destination> "
                 "| validate-mesh <candidate>\n";
    return 2;
}
