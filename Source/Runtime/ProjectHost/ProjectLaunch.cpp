#include "ProjectLaunch.h"
#include "ProjectHost.h"

#ifdef PG_PROJECT_GRAPHICS_HOST
#include "PlatformGame.h"
#include <GameEntry.h>
#include <RendererTypes.h>
#include <cstdio>
#include <print>
#endif
#ifdef PG_PROJECT_HAS_APPLICATION
#include <ApplicationModule.h>
#include <RendererModule.h>
#include <array>
#endif
#ifdef PG_PROJECT_LINKED_GAME_HEADER
#include PG_PROJECT_LINKED_GAME_HEADER // IWYU pragma: keep
#endif

#include <EngineHost.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <ModuleManager.h>
#include <Result.h>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#ifdef PG_PROJECT_STATIC_CATALOG
#include <GeneratedModuleCatalog.h>
#endif
#if !defined(PG_PROJECT_STATIC_CATALOG) || defined(PG_PROJECT_GRAPHICS_HOST)
#include <nlohmann/json.hpp>
#endif

#include <cstddef>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>
#ifndef PG_PROJECT_STATIC_CATALOG
#include <toml++/toml.h> // IWYU pragma: keep
#include <variant>
#endif

#ifdef PG_PROJECT_GRAPHICS_HOST
#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep

#include <libloaderapi.h>
#include <minwindef.h>
#elifdef __APPLE__
#include <cstdint>
#include <mach-o/dyld.h>
#endif
#endif

namespace pg::project
{
namespace
{
namespace fs = std::filesystem;

struct ProjectSelection
{
    std::string Name;
    std::string ModuleText;
    std::string ShaderRoot;
    std::vector<std::string> ShaderFiles;
    module::ModuleId Owner{};
};

#if !defined(PG_PROJECT_STATIC_CATALOG) || defined(PG_PROJECT_GRAPHICS_HOST)
std::string Utf8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

using Json = nlohmann::json;
fs::path NativePath(const std::string& text) { return fs::path{std::u8string{text.begin(), text.end()}}; }

std::optional<module::ModuleId> ParseId(std::string_view text)
{
    module::ModuleId id;
    if (text.size() != id.Bytes.size() * 2)
    {
        return {};
    }
    constexpr std::string_view kDigits{"0123456789abcdef"};
    for (auto& byte : id.Bytes)
    {
        const auto high = kDigits.find(text.at(0));
        const auto low = kDigits.find(text.at(1));
        if (high == std::string_view::npos || low == std::string_view::npos)
        {
            return {};
        }
        byte = static_cast<std::byte>((high * 16U) + low);
        text.remove_prefix(2);
    }
    return id.IsValid() ? std::optional{id} : std::nullopt;
}

#ifndef PG_PROJECT_STATIC_CATALOG
bool FindDevelopmentManifest(const fs::path& manifest, fs::path& path, std::string& project)
{
    // toml++ 通过聚合头公开解析接口。
    // NOLINTNEXTLINE(misc-include-cleaner)
    const auto document = toml::parse_file(manifest.u8string());
    if (!document)
    {
        std::cerr << "Invalid project: " << Utf8(manifest) << '\n';
        return false;
    }
    const auto name = document.table().at_path("project.name").value<std::string>();
    if (!name || name->empty() || *name == "." || *name == ".." || name->find_first_of("/\\:") != std::string::npos)
    {
        std::cerr << "Invalid project: " << Utf8(manifest) << '\n';
        return false;
    }
#if defined(_WIN32) || defined(__ANDROID__)
    const auto platformRoot = manifest.parent_path() / "Build" / PG_PROJECT_PLATFORM;
#else
    const auto* home = std::getenv("HOME");
    if (home == nullptr)
    {
        return false;
    }
    const auto platformRoot = fs::path{home} / "PanguProjectBuild" / NativePath(*name) / PG_PROJECT_PLATFORM;
#endif
    project = *name;
    path = platformRoot / PG_PROJECT_LAYOUT / "Project.run.json";
    return true;
}
#endif

#ifdef PG_PROJECT_GRAPHICS_HOST
fs::path PackageManifest()
{
#ifdef _WIN32
    constexpr std::size_t kMaximumWindowsPath = 32768;
    std::wstring image(kMaximumWindowsPath, L'\0');
    const auto length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (length == 0 || length == image.size())
    {
        return {};
    }
    image.resize(length);
    return fs::path{image}.parent_path() / "Project.run.json";
#else
    std::error_code error;
#ifdef __APPLE__
    std::uint32_t size{};
    _NSGetExecutablePath(nullptr, &size);
    std::string image(size, '\0');
    if (_NSGetExecutablePath(image.data(), &size) != 0)
    {
        return {};
    }
    const auto executable = fs::canonical(image.c_str(), error);
#else
    const auto executable = fs::read_symlink("/proc/self/exe", error);
#endif
    return error ? fs::path{} : executable.parent_path() / "Project.run.json";
#endif
}
#endif

bool IsPackageMember(const fs::path& package, const fs::path& relative)
{
    if (relative.empty() || relative.has_root_path())
    {
        return false;
    }
    std::error_code error;
    const auto absolute = fs::weakly_canonical(package / relative, error);
    if (error)
    {
        return false;
    }
    const auto root = fs::canonical(package, error);
    const auto member = absolute.lexically_relative(root);
    return !error && !member.empty() && *member.begin() != "..";
}

bool ReadProjectRun(const fs::path& path, const fs::path& manifest, std::string_view expectedName,
                    std::vector<module::ModuleLoadCandidate>& modules, ProjectSelection& selection)
{
    std::ifstream input{path};
    const auto run = Json::parse(input, nullptr, false);
    if (!run.is_object() || !run.contains("project") || !run.at("project").is_string() || !run.contains("kind") ||
        run.at("kind") != PG_PROJECT_HOST_KIND)
    {
        std::cerr << "Invalid project deployment: " << Utf8(path) << '\n';
        return false;
    }
    const auto& name = run.at("project").get_ref<const std::string&>();
    std::error_code ownerError;
    if (!manifest.empty())
    {
        if (name != expectedName || !run.contains("sourceRoot") || !run.at("sourceRoot").is_string())
        {
            return false;
        }
        const auto selectedRoot = fs::absolute(manifest, ownerError).parent_path();
        const auto deployedRoot = NativePath(run.at("sourceRoot").get_ref<const std::string&>());
        if (ownerError || !deployedRoot.is_absolute() || !fs::equivalent(selectedRoot, deployedRoot, ownerError))
        {
            std::cerr << "Project source owner mismatch: selected=" << Utf8(selectedRoot)
                      << ", deployed=" << Utf8(deployedRoot) << '\n';
            return false;
        }
    }
    else if (run.contains("sourceRoot") || name.empty())
    {
        return false;
    }
    if (!run.contains("modules") || !run.at("modules").is_array() || !run.contains("gameModuleId") ||
        !run.at("gameModuleId").is_string())
    {
        std::cerr << "Invalid project deployment: " << Utf8(path) << '\n';
        return false;
    }
    const auto& gameId = run.at("gameModuleId").get_ref<const std::string&>();
    const auto owner = ParseId(gameId);
    if (!owner)
    {
        return false;
    }
    if (!run.contains("shaderRoot") || !run.at("shaderRoot").is_string() ||
        run.at("shaderRoot").get_ref<const std::string&>().empty())
    {
        std::cerr << "Invalid project shaderRoot: " << Utf8(path) << '\n';
        return false;
    }
    const auto shaderRoot = NativePath(run.at("shaderRoot").get_ref<const std::string&>());
    if (manifest.empty() && !IsPackageMember(path.parent_path(), shaderRoot))
    {
        return false;
    }
    const auto root = fs::absolute(path.parent_path() / shaderRoot, ownerError);
    if (ownerError)
    {
        std::cerr << "Invalid project shaderRoot: " << Utf8(path) << '\n';
        return false;
    }
    selection = {
        .Name = name,
        .ModuleText = gameId,
        .ShaderRoot = Utf8(root.lexically_normal()),
        .ShaderFiles = {},
        .Owner = *owner,
    };
    if (run.contains("shaders"))
    {
        const auto& files = run.at("shaders");
        if (!files.is_array())
        {
            return false;
        }
        for (const auto& file : files)
        {
            if (!file.is_string())
            {
                return false;
            }
            const auto& member = file.get_ref<const std::string&>();
            if (manifest.empty() && !IsPackageMember(root, NativePath(member)))
            {
                return false;
            }
            selection.ShaderFiles.emplace_back(member);
        }
    }
    bool foundGame{};
    for (const auto& item : run.at("modules"))
    {
        if (!item.is_object() || !item.contains("id") || !item.at("id").is_string() || !item.contains("path") ||
            !item.at("path").is_string())
        {
            return false;
        }
        const auto id = ParseId(item.at("id").get_ref<const std::string&>());
        foundGame = foundGame || item.at("id") == run.at("gameModuleId");
        const auto candidate = NativePath(item.at("path").get_ref<const std::string&>());
        if (manifest.empty() && !IsPackageMember(path.parent_path(), candidate))
        {
            return false;
        }
        const auto library = path.parent_path() / candidate;
        std::error_code error;
        if (!id || !fs::is_regular_file(library, error))
        {
            std::cerr << "Invalid module: " << Utf8(library) << '\n';
            return false;
        }
        modules.emplace_back(module::SharedModuleCandidate{.ExpectedId = *id, .Path = library});
    }
    std::cout << "Project " << name << '\n';
#ifdef PG_PROJECT_STATIC_CATALOG
    return run.at("modules").empty() && !foundGame;
#else
    return foundGame;
#endif
}

#endif

#ifdef PG_PROJECT_GRAPHICS_HOST
[[nodiscard]] Status RunSelectedGame(const engine::EngineHost& host, const ProjectSelection& selection,
                                     const fs::path& scene)
{
    if (!selection.Owner.IsValid())
    {
        return {};
    }
    const auto sceneText = scene.u8string();
    const std::string sceneUtf8{sceneText.begin(), sceneText.end()};
    const auto game = app::RunGame(
        host, selection.Owner, selection.Name, sceneUtf8, app::detail::RunPlatformGame,
        {.ShaderRoot = selection.ShaderRoot, .ProjectName = selection.Name, .ShaderFiles = selection.ShaderFiles});
    if (!game)
    {
        const auto cause = game.error();
        std::println(stderr, "Game entry failed for project {}, module {}: domain={:x} code={}", selection.Name,
                     selection.ModuleText, cause.Domain().Value(), cause.Code());
        if (cause.Domain() == renderer::kRendererErrorDomain &&
            renderer::GetRendererCause(cause) == renderer::RendererError::kNoDevice)
        {
            std::fputs("Pangu Application: No renderer device available\n", stderr);
        }
    }
    return game;
}
#endif
} // namespace

int Launch(const std::filesystem::path& manifest, [[maybe_unused]] const std::filesystem::path& scene)
{
    std::vector<module::ModuleLoadCandidate> modules;
#ifdef PG_PROJECT_STATIC_CATALOG
    if (!manifest.empty())
    {
        std::cerr << "A Monolithic host uses its linked project catalog\n";
        return EXIT_FAILURE;
    }
#ifdef PG_PROJECT_LINKED_GAME_ID
    ProjectSelection selection{
        .Name = PG_PROJECT_LINKED_NAME,
        .ModuleText = PG_PROJECT_LINKED_GAME_NAME,
        .ShaderRoot = {},
        .ShaderFiles = {PG_PROJECT_LINKED_SHADER_FILES},
        .Owner = PG_PROJECT_LINKED_GAME_ID,
    };
#else
    ProjectSelection selection{};
#endif
    for (const auto& entry : module::GeneratedStaticModuleCatalog().Entries)
    {
        modules.emplace_back(module::StaticModuleCandidate{.Query = entry.Query});
    }
#else
    ProjectSelection selection;
    if (!manifest.empty())
    {
        fs::path path;
        std::string project;
        if (!FindDevelopmentManifest(manifest, path, project) ||
            !ReadProjectRun(path, manifest, project, modules, selection))
        {
            return EXIT_FAILURE;
        }
    }
#endif
#ifdef PG_PROJECT_GRAPHICS_HOST
    if (manifest.empty())
    {
        const auto package = PackageManifest();
        std::error_code error;
        if (package.empty())
        {
            return EXIT_FAILURE;
        }
        if (fs::exists(package, error) && !ReadProjectRun(package, {}, {}, modules, selection))
        {
            return EXIT_FAILURE;
        }
#ifdef PG_PROJECT_LINKED_GAME_ID
        if (selection.Owner != PG_PROJECT_LINKED_GAME_ID || selection.Name != PG_PROJECT_LINKED_NAME)
        {
            return EXIT_FAILURE;
        }
#endif
        if (error)
        {
            return EXIT_FAILURE;
        }
    }
#endif
    std::span<const module::QueryModuleFn> residentQueries;
#ifdef PG_PROJECT_HAS_APPLICATION
    const std::array queries{renderer::QueryRendererModule, app::QueryApplicationModule};
    if (selection.Owner.IsValid())
    {
        residentQueries = queries;
    }
#endif
    const auto run = [&](const engine::EngineHost& host) -> Status
    {
        const auto snapshots = host.InspectModules();
        if (snapshots)
        {
            for (const auto& snapshot : *snapshots)
            {
                if (!snapshot.Resident && snapshot.State == module::ModuleState::kActive)
                {
                    std::cout << snapshot.Descriptor.DisplayName << " activated\n";
                }
            }
        }
#ifdef PG_PROJECT_GRAPHICS_HOST
        if (auto game = RunSelectedGame(host, selection, scene); !game)
        {
            return game;
        }
#endif
        if (!snapshots)
        {
            return std::unexpected(snapshots.error());
        }
        return {};
    };
    const auto result = RunProjectHost(modules, residentQueries, run);
    if (result.Stage == ProjectHostStage::kStartupFailed)
    {
        std::cerr << "EngineHost startup failed";
        if (selection.Owner.IsValid())
        {
            std::cerr << " for project " << selection.Name << ", module " << selection.ModuleText;
        }
        std::cerr << '\n';
#ifndef PG_PROJECT_STATIC_CATALOG
        for (const auto& candidate : modules)
        {
            if (const auto* shared = std::get_if<module::SharedModuleCandidate>(&candidate))
            {
                std::cerr << "Module candidate: " << Utf8(shared->Path) << '\n';
            }
        }
#endif
        return EXIT_FAILURE;
    }
    if (result.Stage == ProjectHostStage::kShutdownFailed)
    {
        std::cerr << "EngineHost shutdown failed\n";
        return EXIT_FAILURE;
    }
#ifdef PG_PROJECT_GRAPHICS_HOST
    if (selection.Owner.IsValid())
    {
        std::cout << "EngineHost closed\n";
    }
#endif
    return result.Outcome ? EXIT_SUCCESS : EXIT_FAILURE;
}
} // namespace pg::project
