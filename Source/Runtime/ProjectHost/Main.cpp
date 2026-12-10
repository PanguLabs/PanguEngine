#include "ProjectLaunch.h"
#include <PanguPlatform.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string_view>

#if PG_PLATFORM_WINDOWS
// Windows 宽字符入口由 CRT 按固定名称查找。
// NOLINTNEXTLINE(misc-use-internal-linkage, readability-identifier-naming)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    auto args = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    std::filesystem::path project;
    std::filesystem::path scene;
    while (!args.empty())
    {
        const std::filesystem::path flag{args.front()};
        args = args.subspan(1);
        if (args.empty() || std::filesystem::path{args.front()}.empty())
        {
            return EXIT_FAILURE;
        }
        if (flag == "--project" && project.empty())
        {
            project = args.front();
        }
        else if (flag == "--scene" && scene.empty() && std::string_view{PG_PROJECT_HOST_KIND} == "Game")
        {
            scene = args.front();
        }
        else
        {
            std::fputs("Invalid project host arguments\n", stderr);
            return EXIT_FAILURE;
        }
        args = args.subspan(1);
    }
    return pg::project::Launch(project, scene);
}
