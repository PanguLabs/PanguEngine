#include "Affected/Command.h"
#include "BuildLayout.h"
#include "BuiltinCookCommand.h"
#include "PathEncoding.h"
#include "PluginDiscovery.h"
#include "PluginJson.h"
#include "PreviewStage.h"
#include "ProjectManifest.h"
#include "RawResources.h"
#include "StageCommand.h"
#include <PanguPlatform.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
int RunProjects(const std::vector<std::filesystem::path>& arguments)
{
    using pg::build::plugin::PathToUtf8;
    std::optional<std::filesystem::path> engineRoot;
    std::optional<std::filesystem::path> projectSelection;
    bool assetStage = false;
    std::filesystem::path policy;
    std::string target;
    for (std::size_t index = 2; index < arguments.size(); index += 2)
    {
        const auto key = PathToUtf8(arguments.at(index));
        if (index + 1 >= arguments.size() || arguments.at(index + 1).empty())
        {
            std::cerr << "Missing value for projects option: " << key << '\n';
            return 2;
        }
        if (key == "--engine-root" && !engineRoot)
        {
            engineRoot.emplace(arguments.at(index + 1));
        }
        else if (key == "--project" && !projectSelection)
        {
            projectSelection.emplace(arguments.at(index + 1));
        }
        else if (key == "--asset-policy" && policy.empty())
        {
            policy = arguments.at(index + 1);
        }
        else if (key == "--target" && target.empty())
        {
            target = PathToUtf8(arguments.at(index + 1));
        }
        else if (key == "--asset-mode" && !assetStage && arguments.at(index + 1) == "stage")
        {
            assetStage = true;
        }
        else
        {
            std::cerr << "Unknown or duplicate projects option: " << key << '\n';
            return 2;
        }
    }
    if (!engineRoot || ((assetStage || !policy.empty()) && !projectSelection))
    {
        std::cerr << "Usage: PanguBuildTool projects --engine-root <dir> [--target <platform>] "
                     "[--project <dir-or-toml> [--asset-mode stage] [--asset-policy <file>]]\n";
        return 2;
    }
    const auto result =
        pg::build::project::DiscoverProjectsJson(*engineRoot, projectSelection, assetStage, policy, target);
    if (!result)
    {
        std::cerr << result.error() << '\n';
        return 1;
    }
    std::cout << *result << '\n';
    return 0;
}

using LayoutOptions = std::map<std::string, std::filesystem::path>;

std::optional<LayoutOptions> ReadLayoutOptions(const std::vector<std::filesystem::path>& arguments,
                                               std::initializer_list<const char*> required,
                                               std::initializer_list<const char*> optional = {})
{
    using pg::build::plugin::PathToUtf8;
    LayoutOptions options;
    for (std::size_t index = 2; index < arguments.size(); index += 2)
    {
        const auto key = PathToUtf8(arguments.at(index));
        if (index + 1 >= arguments.size() || !options.emplace(key, arguments.at(index + 1)).second)
        {
            std::cerr << "Missing value or duplicate layout option: " << key << '\n';
            return std::nullopt;
        }
    }
    for (const auto* key : required)
    {
        if (!options.contains(key) || options.at(key).empty())
        {
            std::cerr << "Missing layout option: " << key << '\n';
            return std::nullopt;
        }
    }
    auto knownCount = required.size();
    for (const auto* key : optional)
    {
        knownCount += options.count(key);
    }
    if (options.size() != knownCount)
    {
        std::cerr << "Unknown layout CLI option\n";
        return std::nullopt;
    }
    return options;
}

[[nodiscard]] std::optional<pg::Platform> ParseTargetPlatform(std::string_view name)
{
    if (name == "Windows")
    {
        return pg::Platform::kWindows;
    }
    if (name == "Linux")
    {
        return pg::Platform::kLinux;
    }
    if (name == "Darwin")
    {
        return pg::Platform::kMacOS;
    }
    if (name == "Android")
    {
        return pg::Platform::kAndroid;
    }
    if (name == "iOS")
    {
        return pg::Platform::kIOS;
    }
    return std::nullopt;
}

int RunLayout(const std::vector<std::filesystem::path>& arguments)
{
    using pg::build::plugin::PathToUtf8;
    const auto parsed = ReadLayoutOptions(
        arguments, {"--engine-source", "--engine-build", "--project-source", "--project-build", "--mode", "--config"},
        {"--kind", "--platform"});
    if (!parsed)
    {
        return 2;
    }
    const auto& options = *parsed;
    std::optional<pg::Platform> targetPlatform;
    if (const auto platform = options.find("--platform"); platform != options.end())
    {
        const auto name = PathToUtf8(platform->second);
        targetPlatform = ParseTargetPlatform(name);
        if (!targetPlatform)
        {
            std::cerr << "Invalid --platform '" << name << "'. Expected Windows, Linux, Darwin, Android, iOS\n";
            return 2;
        }
    }
    const auto result = pg::build::layout::Resolve({
        .EngineSource = options.at("--engine-source"),
        .EngineBuild = options.at("--engine-build"),
        .ProjectSource = options.at("--project-source"),
        .ProjectBuild = options.at("--project-build"),
        .Mode = PathToUtf8(options.at("--mode")),
        .Config = PathToUtf8(options.at("--config")),
        .Kind = options.contains("--kind") ? PathToUtf8(options.at("--kind")) : "",
        .TargetPlatform = targetPlatform,
    });
    if (!result)
    {
        std::cerr << result.error() << '\n';
        return 1;
    }
    if (const auto written = pg::build::layout::WriteState(*result); !written)
    {
        std::cerr << written.error() << '\n';
        return 1;
    }
    std::cout << pg::build::layout::ToJson(*result) << '\n';
    return 0;
}

int RunConfigRoot(const std::vector<std::filesystem::path>& arguments)
{
    using pg::build::plugin::PathToUtf8;
    const auto options = ReadLayoutOptions(arguments, {"--platform-root", "--kind", "--mode", "--config"});
    if (!options)
    {
        return 2;
    }
    const auto result =
        pg::build::layout::ResolveConfigRoot(options->at("--platform-root"), PathToUtf8(options->at("--kind")),
                                             PathToUtf8(options->at("--mode")), PathToUtf8(options->at("--config")));
    if (!result)
    {
        std::cerr << result.error() << '\n';
        return 1;
    }
    const auto path = PathToUtf8(*result, true);
    if (path.find_first_of("\r\n") != std::string::npos)
    {
        std::cerr << "Configuration root must fit on one line\n";
        return 1;
    }
    std::cout << path << '\n';
    return 0;
}
} // namespace
#ifdef _WIN32
// Windows CRT 固定要求此入口名称及外部链接，不能改名或设为 static。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    using pg::build::plugin::PathToUtf8;
    std::vector<std::filesystem::path> arguments;
    for (const auto* argument : std::span(argv, static_cast<std::size_t>(argc)))
    {
        arguments.emplace_back(argument);
    }
    if (argc >= 2 && PathToUtf8(arguments.at(1)) == "layout")
    {
        return RunLayout(arguments);
    }
    if (argc >= 2 && PathToUtf8(arguments.at(1)) == "cook-builtin")
    {
        if (argc != 4)
        {
            return pg::build::RunBuiltinCook({});
        }
        const auto option = PathToUtf8(arguments.at(2));
        const auto request = PathToUtf8(arguments.at(3));
        const std::array<std::string_view, 2> args{option, request};
        return pg::build::RunBuiltinCook(args);
    }
    if (argc >= 2)
    {
        const auto command = PathToUtf8(arguments.at(1));
        if (command == "affected-tests")
        {
            return pg::build::affected::RunAffectedTests(std::span(arguments).subspan(2));
        }
        if (command == "recover-ios-receipt")
        {
            if (argc != 3)
            {
                std::cerr << "Usage: PanguBuildTool recover-ios-receipt <app>\n";
                return 2;
            }
            return pg::build::RunRecoverIosReceipt(arguments.at(2));
        }
        if (command == "stage-assets" || command == "verify-stage" || command == "preview-assets")
        {
            std::vector<std::string> encoded;
            for (const auto& value : std::span(arguments).subspan(2))
            {
                encoded.push_back(PathToUtf8(value));
            }
            const std::vector<std::string_view> args(encoded.begin(), encoded.end());
            if (command == "preview-assets")
            {
                return pg::build::RunPreviewStage(args);
            }
            return command == "stage-assets" ? pg::build::RunAssetStage(args) : pg::build::RunVerifyStage(args);
        }
    }
    if (argc >= 2 && PathToUtf8(arguments.at(1)) == "raw-resource-retire-set")
    {
        const auto options = ReadLayoutOptions(arguments, {"--root", "--owned", "--copies", "--records", "--backup"});
        if (!options)
        {
            return 2;
        }
        const auto retired = pg::build::RetireRawResources({
            .Root = options->at("--root"),
            .Owned = options->at("--owned"),
            .Copies = options->at("--copies"),
            .Records = options->at("--records"),
            .Backup = options->at("--backup"),
        });
        if (!retired)
        {
            std::cerr << retired.error() << '\n';
            return 1;
        }
        return 0;
    }
    if (argc >= 2 && PathToUtf8(arguments.at(1)) == "raw-resource-preflight")
    {
        const auto options =
            ReadLayoutOptions(arguments, {"--root", "--outputs", "--verified", "--retirements", "--raw-probe"});
        if (!options)
        {
            return 2;
        }
        const auto result =
            pg::build::PreflightRawResources(options->at("--root"), options->at("--outputs"), options->at("--verified"),
                                             options->at("--retirements"), options->at("--raw-probe"));
        if (!result)
        {
            std::cerr << result.error() << '\n';
            return 1;
        }
        return 0;
    }
    if (argc >= 2 && PathToUtf8(arguments.at(1)) == "config-root")
    {
        return RunConfigRoot(arguments);
    }
    if (argc >= 2 && PathToUtf8(arguments.at(1)) == "projects")
    {
        return RunProjects(arguments);
    }
    if (argc < 4 || PathToUtf8(arguments.at(1)) != "discover")
    {
        std::cerr << "Usage: PanguBuildTool discover --engine-root <dir> [--project-root <dir>]\n";
        return 2;
    }

    std::optional<std::filesystem::path> engineRoot;
    std::optional<std::filesystem::path> projectRoot;
    for (int index = 2; index < argc; index += 2)
    {
        if (index + 1 >= argc)
        {
            std::cerr << "Missing value for CLI option: " << PathToUtf8(arguments.at(index)) << '\n';
            return 2;
        }
        const auto option = PathToUtf8(arguments.at(index));
        if (option == "--engine-root" && !engineRoot)
        {
            engineRoot.emplace(arguments.at(index + 1));
        }
        else if (option == "--project-root" && !projectRoot)
        {
            projectRoot.emplace(arguments.at(index + 1));
        }
        else
        {
            std::cerr << "Unknown or duplicate CLI option: " << option << '\n';
            return 2;
        }
    }
    if (!engineRoot || engineRoot->empty())
    {
        std::cerr << "Missing required --engine-root\n";
        return 2;
    }

    const auto result = pg::build::plugin::DiscoverPlugins(*engineRoot, projectRoot);
    if (!result)
    {
        std::cerr << result.error() << '\n';
        return 1;
    }
    std::cout << pg::build::plugin::PluginsToJson(*result) << '\n';
    return 0;
}
