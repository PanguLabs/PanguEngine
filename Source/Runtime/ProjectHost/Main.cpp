#include "ProjectLaunch.h"
#include <PanguPlatform.h>
#include <cstdio>
#include <cstdlib>
#if !defined(PG_PROJECT_DESKTOP_SETTINGS) || !defined(PG_PROJECT_GRAPHICS_HOST)
#include <filesystem>
#endif
#include <span>
#ifdef PG_PROJECT_DESKTOP_EDITOR
#include "ProjectArguments.h"
#include <string_view>
#include <utility>
#include <vector>
#elif defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)
#include "DesktopLaunch.h"
#include <print>
#include <string>
#include <string_view>
#include <vector>
#elifndef PG_PROJECT_EDITOR_SCENE
#include <string_view>
#endif

#if PG_PLATFORM_WINDOWS
// Windows 宽字符入口由 CRT 按固定名称查找。
// NOLINTNEXTLINE(misc-use-internal-linkage, readability-identifier-naming)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
#ifdef PG_PROJECT_DESKTOP_EDITOR
    const auto args = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    const std::vector<std::wstring_view> arguments(args.begin(), args.end());
    auto parsed = pg::project::ParseDesktopEditorArguments(arguments);
    if (!parsed)
    {
        std::fputs("Usage: PanguEditor [--project <Project.toml> [--play-scene <path> | --edit-scene [<path>]]]\n",
                   stderr);
        return EXIT_FAILURE;
    }
    if (parsed->Mode == pg::project::DesktopEditorMode::kEdit)
    {
        return pg::project::LaunchEditor(parsed->Manifest, std::move(parsed->Scene));
    }
    return pg::project::Launch(parsed->Manifest, parsed->Scene.value_or(std::filesystem::path{}));
#elif defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)
    const auto args = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    const std::vector<std::wstring_view> arguments(args.begin(), args.end());
    std::string error;
    const auto parsed = pg::project::ParseGameArguments(arguments, error);
    if (!parsed)
    {
        std::println(stderr, "{}", error);
        return EXIT_FAILURE;
    }
    return pg::project::LaunchGame(*parsed);
#else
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
#ifdef PG_PROJECT_EDITOR_SCENE
        const bool sceneFlag = flag == "--play-scene";
#else
        const bool sceneFlag = flag == "--scene" && std::string_view{PG_PROJECT_HOST_KIND} == "Game";
#endif
        if (flag == "--project" && project.empty())
        {
            project = args.front();
        }
        else if (sceneFlag && scene.empty())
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
#ifdef PG_PROJECT_EDITOR_SCENE
    if (!scene.empty() && project.empty())
    {
        std::fputs("--play-scene requires --project\n", stderr);
        return EXIT_FAILURE;
    }
#endif
    return pg::project::Launch(project, scene);
#endif
}
