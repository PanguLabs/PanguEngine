#include "ProjectLaunch.h"
#include "ProjectHost.h"
#include "ProjectSelection.h"
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include "DesktopLaunch.h"
#include "ProjectArguments.h"
#include <iterator>
#endif
#if (defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)) || defined(PG_PROJECT_DESKTOP_EDITOR)
#include <WindowModule.h>
#endif
#include <PanguPlatform.h>

#ifdef PG_PROJECT_DESKTOP_EDITOR
#include "EditorStage.h"
#include <AssetAnalysisTypes.h>
#include <AuthorProject.h>
#include <AuthorScene.h>
#include <EditorAssetAccess.h>
#include <EditorAssetIndex.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <PlaySnapshot.h>
#include <PreviewBuildQueue.h>
#include <PreviewWorker.h>
#include <SceneDocumentSession.h>
#include <SceneEditor.h>
#include <SceneEditorModule.h>
#include <WorldInput.h>
#endif
#ifdef PG_PROJECT_GRAPHICS_HOST
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include "DesktopGame.h"
#include "StageStartup.h"
#ifdef PG_ORIGIN_ASSET_OBSERVATION
#include "OriginAssetObservation.h"
#include <memory>
#endif
#include <InputAssets.h>
#ifdef PG_PROJECT_STAGE_STARTUP
#include "Deployment/Entry.h"
#endif
#elif !PG_PLATFORM_MACOS
#include "PlatformGame.h"
#else
#error macOS Game requires the desktop host
#endif
#include <GameEntry.h>
#include <RendererTypes.h>
#include <SceneContentTypes.h>
#include <cstdio>
#include <print>
#endif
#ifdef PG_PROJECT_HAS_APPLICATION
#include <ApplicationModule.h>
#include <InputModule.h>
#include <RendererModule.h>
#endif
#if defined(PG_PROJECT_HAS_APPLICATION) || defined(PG_PROJECT_EDITOR_SCENE)
#include <EcsModule.h>
#include <array>
#endif
#ifdef PG_PROJECT_EDITOR_SCENE
#include <EcsError.h>
#include <HostOperation.h>
#include <LogConfig.h>
#include <ModuleError.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <World.h>
#include <chrono>
#include <ios>
#include <thread>
#endif
#if defined(PG_PROJECT_DESKTOP_SETTINGS) || defined(PG_PROJECT_EDITOR_SCENE)
#include <algorithm>
#include <utility>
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
#include <map>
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
#if PG_PLATFORM_WINDOWS
#include <windows.h> // IWYU pragma: keep

#include <libloaderapi.h>
#include <minwindef.h>
#elif PG_PLATFORM_APPLE
#include <cstdint>
#include <mach-o/dyld.h>
#endif
#endif

namespace pg::project
{
namespace
{
namespace fs = std::filesystem;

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
// toml++ 通过聚合头公开这些类型。
// NOLINTBEGIN(misc-include-cleaner)
using ProjectSource = toml::parse_result;
using ProjectTable = toml::table;
// NOLINTEND(misc-include-cleaner)

bool FindDevelopmentManifest(const fs::path& manifest, const ProjectTable& document, fs::path& path,
                             std::string& project)
{
    const auto name = document.at_path("project.name").value<std::string>();
    if (!name || name->empty() || *name == "." || *name == ".." || name->find_first_of("/\\:") != std::string::npos)
    {
        std::cerr << "Invalid project: " << Utf8(manifest) << '\n';
        return false;
    }
#if PG_PLATFORM_WINDOWS || PG_PLATFORM_ANDROID
    const auto projectBuildRoot = manifest.parent_path() / "Build" / PG_PROJECT_PLATFORM;
#else
    const auto* home = std::getenv("HOME");
    if (home == nullptr)
    {
        return false;
    }
    const auto projectBuildRoot = fs::path{home} / "PanguProjectBuild" / NativePath(*name) / PG_PROJECT_PLATFORM;
#endif
    project = *name;
    path = projectBuildRoot / PG_PROJECT_LAYOUT / "ProjectRun.json";
    return true;
}
#endif

#ifdef PG_PROJECT_GRAPHICS_HOST
fs::path PackageManifest()
{
#if PG_PLATFORM_WINDOWS
    constexpr std::size_t kMaximumWindowsPath = 32768;
    std::wstring image(kMaximumWindowsPath, L'\0');
    const auto length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (length == 0 || length == image.size())
    {
        return {};
    }
    image.resize(length);
    return fs::path{image}.parent_path() / "ProjectRun.json";
#else
    std::error_code error;
#if PG_PLATFORM_APPLE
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
    return error ? fs::path{} : executable.parent_path() / "ProjectRun.json";
#endif
}
#endif

bool IsPackageMember(const fs::path& package, const fs::path& relative, bool allowRoot = true)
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
    return !error && !member.empty() && *member.begin() != ".." && (allowRoot || member != ".");
}

bool ReadProjectRun(const fs::path& path, const fs::path& manifest, std::string_view expectedName,
                    std::vector<module::ModuleLoadCandidate>& modules, ProjectSelection& selection)
{
    std::ifstream input{path};
#ifdef PG_PROJECT_DESKTOP_SETTINGS
    const std::string document{std::istreambuf_iterator<char>{input}, {}};
    const auto run = Json::parse(document, nullptr, false);
#else
    const auto run = Json::parse(input, nullptr, false);
#endif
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
    if (selection.Owner.IsValid() && (selection.Owner != *owner || selection.Name != name))
    {
        std::cerr << "Deployment does not match linked project " << selection.Name << '\n';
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
#ifdef PG_PROJECT_DESKTOP_SETTINGS
    ProjectSelection desktop;
    std::string diagnostic;
#ifdef PG_PROJECT_STAGE_STARTUP
    auto deployment = selection.Deployment;
    if (run.contains("deployment"))
    {
        const auto& request = run.at("deployment");
        if (!request.is_object() || request.size() != 3U || !request.contains("projectId") ||
            !request.at("projectId").is_string() || !request.contains("target") || !request.at("target").is_string() ||
            !request.contains("entry") || !request.at("entry").is_string())
        {
            std::cerr << "Invalid Stage request: " << Utf8(path) << '\n';
            return false;
        }
        const DeploymentRequest declared{
            .Identity =
                {
                    .ProjectId = request.at("projectId").get<std::string>(),
                    .Target = request.at("target").get<std::string>(),
                },
            .Entry = request.at("entry").get<std::string>(),
        };
#ifdef PG_PROJECT_STATIC_CATALOG
        if (deployment != declared)
        {
            std::cerr << "Stage request does not match linked project " << selection.Name << '\n';
            return false;
        }
#else
        deployment = declared;
#endif
    }
    if (!deployment)
#endif
    {
        if (!ReadDesktopSettings(document, desktop, diagnostic))
        {
            std::cerr << Utf8(path) << ": " << diagnostic << '\n';
            return false;
        }
        if (selection.Owner.IsValid() && desktop.Window != selection.Window)
        {
            std::cerr << "Deployment does not match linked project " << selection.Name << '\n';
            return false;
        }
    }
#endif
    selection = {
        .Name = name,
        .ModuleText = gameId,
        .ShaderRoot = Utf8(root.lexically_normal()),
        .ShaderFiles = {},
        .Owner = *owner,
#ifdef PG_PROJECT_STAGE_STARTUP
        .Deployment = std::move(deployment),
#endif
#ifdef PG_PROJECT_DESKTOP_SETTINGS
        .Window = std::move(desktop.Window),
#endif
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

#ifdef PG_PROJECT_DESKTOP_EDITOR
[[nodiscard]] bool UsesAuthorPolicy(const fs::path& directory)
{
    std::error_code error;
    return fs::symlink_status(directory / "AssetStage.json", error).type() != fs::file_type::not_found;
}

[[nodiscard]] scene::FieldSchema AuthorSchema(const asset_tools::AuthorProject& project)
{
    const auto* schema = project.Scan().Analysis.SceneSchema;
    return schema != nullptr ? *schema : scene::BuiltinSceneSchema();
}

void ReportEditorScene(const scene::SceneReport& report)
{
    for (const auto& issue : report.Issues)
    {
        std::cerr << "Editor scene issue " << scene::FormatContentIssue(issue, {}, {}) << '\n';
    }
    if (report.Failure)
    {
        std::cerr << "Editor scene failed: domain=" << report.Failure->Domain().Value()
                  << " code=" << report.Failure->Code() << '\n';
    }
    if (report.CleanupFailure)
    {
        std::cerr << "Editor scene cleanup failed: domain=" << report.CleanupFailure->Domain().Value()
                  << " code=" << report.CleanupFailure->Code() << '\n';
    }
}

[[nodiscard]] Status PrepareHeadlessPlay(const engine::EngineHost& host, editor::SceneDocumentSession& documents,
                                         editor::EditorAssetIndex& index, EditorStage& stage,
                                         input::InputSystem& system, std::optional<input::InputSession>& inputs)
{
    const auto invalid = std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    const auto roots = editor::PreviewRoots(documents.AuthoringScene());
    auto& session = *documents.Play();
    if (!roots.empty())
    {
        // 无窗口模式没有帧循环，沿用同一发布队列和交付校验，截止后取消并排空后台请求。
        editor::PreviewMonitor monitor(index.Author()->ProjectRoot(), "AssetStage.json",
                                       editor::ConfiguredPreviewTools());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
        std::optional<editor::PreviewResult> candidate;
        while (std::chrono::steady_clock::now() < deadline)
        {
            candidate = monitor.Pump(index, session.PreviewRevision(), roots, false);
            if (candidate || !monitor.Diagnostic().empty())
            {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        editor::PreviewDelivery delivery;
        const auto accepted = delivery.Pump(
            stage, std::move(candidate), 0, [&](const editor::PreviewResult& result)
            { return session.PreviewRevision() == result.Stamp.Revision && monitor.ValidateDelivery(index, result); },
            &index);
        const auto drained = monitor.Close();
        if (!drained)
        {
            return drained;
        }
        if (!accepted || !*accepted)
        {
            std::cerr << "Editor preview failed or timed out: " << monitor.Diagnostic() << '\n';
            return invalid;
        }
    }
    std::string diagnostic;
    auto prepared = editor::PreparePlay(*documents.Workspace(), documents.Root(), index, stage,
                                        editor::PlayPolicy::kStrict, diagnostic);
    if (!prepared)
    {
        std::cerr << "Editor Play: " << diagnostic << '\n';
        return std::unexpected(prepared.error());
    }
    auto sessionInput = input::OpenSession(host, system, prepared->Input.Mappings, prepared->Input.InitialMappings);
    if (!sessionInput)
    {
        std::cerr << "Editor Play input: " << system.LastDiagnostic() << '\n';
        return std::unexpected(sessionInput.error());
    }
    inputs.emplace(std::move(*sessionInput));
    if (const auto focus = system.SetFocus(inputs->Context()); !focus)
    {
        return focus;
    }
    return session.RequestPlay(std::move(prepared->Recipe), prepared->Revision);
}

[[nodiscard]] Status RunEditorScene(engine::EngineHost& host, module::ModuleId project, const fs::path& manifest,
                                    const fs::path& sceneKey)
{
    const auto projectRoot = manifest.has_parent_path() ? manifest.parent_path() : fs::path{"."};
    const auto invalid = std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    editor::EditorAssetIndex index;
    input::InputSystem system;
    std::optional<input::InputSession> inputs;
    const auto author = asset_tools::ReadAuthorProject(manifest, projectRoot / "AssetStage.json", PG_PROJECT_PLATFORM);
    if (!author || !index.RefreshAuthor(*author))
    {
        std::cerr << "Cannot open author project\n";
        return invalid;
    }
    editor::SceneDocumentSession documents(host, index, author->ProjectRoot(), AuthorSchema(*author), project);
    if (documents.OpenScene(Utf8(sceneKey), editor::DirtyChoice::kAsk).State != editor::EditorOpenState::kOpened)
    {
        std::cerr << "Invalid author scene selection: " << Utf8(sceneKey) << '\n';
        return invalid;
    }
    auto& session = *documents.Play();
    auto report = session.PreviewReport();
    EditorStage stage(host, editor::ConfiguredPreviewTools().Target);
    const auto preview = PrepareHeadlessPlay(host, documents, index, stage, system, inputs);
    const auto running = preview ? session.PumpPlay(report) : preview;
    if (!report.Issues.empty() || !running)
    {
        ReportEditorScene(report);
    }
    auto sceneStatus = running;
    if (sceneStatus)
    {
        const auto play = session.PlayWorld().TryBorrow();
        if (!play)
        {
            sceneStatus = std::unexpected(play.error());
        }
        else
        {
            constexpr double kFrameSeconds = 1.0 / 60.0;
            const auto tick = inputs ? app::AdvanceInputSimulation(**play, kFrameSeconds, system, inputs->Context())
                                     : (*play)->Progress(kFrameSeconds);
            if (!tick)
            {
                sceneStatus = std::unexpected(tick.error());
            }
        }
    }
    engine::HostOperationReport close;
    // 到达默认关闭预算后，未退休的 Scope 由 EngineHost 的 Shutdown 接手。
    constexpr auto kStopWait = log::LogConfig{}.DefaultWait;
    constexpr std::chrono::milliseconds kStopPoll{1};
    const auto deadline = std::chrono::steady_clock::now() + kStopWait;
    auto closed = session.ClosePreview(close);
    while (!closed && closed.error() == module::MakeModuleError(module::ModuleError::kBusy))
    {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            break;
        }
        std::this_thread::sleep_until(std::min(now + kStopPoll, deadline));
        closed = session.ClosePreview(close);
    }
    if (!closed)
    {
        std::cerr << "Editor scene cleanup failed: domain=" << closed.error().Domain().Value()
                  << " code=" << closed.error().Code() << '\n';
    }
    inputs.reset();
    if (const auto released = stage.Close(); !released)
    {
        return released;
    }
    if (sceneStatus && closed)
    {
        std::cout << "Editor scene play completed: " << Utf8(sceneKey) << '\n';
    }
    return sceneStatus ? closed : sceneStatus;
}
[[nodiscard]] Status RunDesktopEditor(engine::EngineHost& host, const ProjectSelection& selection,
                                      const fs::path& manifest, const fs::path& sceneKey)
{
    const auto invalid = std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    std::error_code error;
    auto directory = fs::canonical(manifest.has_parent_path() ? manifest.parent_path() : fs::path{"."}, error);
    if (error)
    {
        std::cerr << "Could not resolve the project root\n";
        return invalid;
    }
    const bool author = UsesAuthorPolicy(directory);
    auto schema = [&]
    {
        if (!author)
        {
            return scene::BuiltinSceneSchema();
        }
        const auto policy =
            asset_tools::ReadAuthorProject(manifest, directory / "AssetStage.json", PG_PROJECT_PLATFORM);
        // 读取失败时保留编辑窗口，RefreshEditorAssets 会显示具体诊断。
        return policy ? AuthorSchema(*policy) : scene::BuiltinSceneSchema();
    }();
    auto tools = editor::ConfiguredPreviewTools();
    EditorStage stage(host, tools.Target);
    const editor::EditorProject project{
        .Directory = std::move(directory),
        .GameModule = selection.Owner,
        .Schema = std::move(schema),
        .Renderer =
            {
                .ShaderRoot = selection.ShaderRoot,
                .ProjectName = selection.Name,
                .ShaderFiles = selection.ShaderFiles,
            },
        .AuthorPolicy = author ? std::optional{fs::path{"AssetStage.json"}} : std::nullopt,
        .Tools = std::move(tools),
        .AssetAccess = &stage,
    };
    const auto key = Utf8(sceneKey);
    const auto result =
        editor::RunSceneEditor(host, project, key.empty() ? std::nullopt : std::optional<std::string_view>{key});
    if (!result)
    {
        const auto error = result.error();
        std::cerr << "Editor window failed: domain=" << error.Domain().Value() << " code=" << error.Code() << '\n';
    }
    const auto closed = stage.Close();
    return result ? closed : result;
}
#endif

#ifdef PG_PROJECT_GRAPHICS_HOST
[[nodiscard]] Status RunSelectedGame(engine::EngineHost& host, const ProjectSelection& selection, const fs::path& scene
#ifdef PG_PROJECT_STAGE_STARTUP
                                     ,
                                     StageSession* startup
#endif
)
{
    if (!selection.Owner.IsValid())
    {
        return {};
    }
#ifdef PG_PROJECT_STAGE_STARTUP
    // Stage 的虚拟键已经用于解析 Recipe。原样保留空选择和未命中的手写场景名。
    const auto sceneUtf8 = startup != nullptr ? startup->SelectedScene : Utf8(scene);
#else
    const auto sceneUtf8 = Utf8(scene);
#endif
    const auto run = [&](const std::optional<scene::SceneRecipe>& recipe, const std::string& assetRoot,
                         const std::map<std::string, std::string>& files
#ifdef PG_PROJECT_DESKTOP_SETTINGS
                         ,
                         const input::MappingBundle& mappings
#endif
                         ) -> Status
    {
        const renderer::RendererOpenDesc desc{
            .ShaderRoot = selection.ShaderRoot,
            .ProjectName = selection.Name,
            .ShaderFiles = selection.ShaderFiles,
            .AssetRoot = assetRoot,
            .AssetFiles = files,
#ifdef PG_PROJECT_STAGE_STARTUP
            .RequireSceneShaders = startup != nullptr && startup->RequiresSceneShaders(),
#endif
        };
        const auto* sceneRecipe = recipe ? &*recipe : nullptr;
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#ifdef PG_ORIGIN_ASSET_OBSERVATION
        if (startup != nullptr)
        {
            return ObserveOriginGame(host, selection, *startup, sceneUtf8, desc);
        }
#endif
        app::detail::DesktopGame desktop(selection.Window);
        return desktop.Run(host, selection.Owner, selection.Name, sceneUtf8, desc, sceneRecipe, mappings);
#else
        return app::RunGame(host, selection.Owner, selection.Name, sceneUtf8, app::detail::RunPlatformGame, desc,
                            sceneRecipe);
#endif
    };

    Status game;
#ifdef PG_PROJECT_STAGE_STARTUP
    if (startup != nullptr)
    {
        game = run(startup->Loaded.Recipe, startup->AssetRoot, startup->AssetFiles, startup->Loaded.Mappings);
    }
    else
#endif
    {
#ifdef PG_PROJECT_DESKTOP_SETTINGS
        game = run({}, {}, {}, {});
#else
        game = run({}, {}, {});
#endif
    }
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
int LaunchProject(const fs::path& manifest, [[maybe_unused]] const fs::path& scene, [[maybe_unused]] bool desktopEdit,
                  [[maybe_unused]] const GameArguments* gameArgs = nullptr)
{
    std::vector<module::ModuleLoadCandidate> modules;
#if defined(PG_PROJECT_STAGE_STARTUP) && !defined(PG_PROJECT_DESKTOP_EDITOR)
    fs::path deploymentRoot;
    std::optional<deployment::DeploymentView> stageView;
#endif
#ifdef PG_PROJECT_STATIC_CATALOG
    if (!manifest.empty())
    {
        std::cerr << "A Monolithic host uses its linked project catalog\n";
        return EXIT_FAILURE;
    }
#ifdef PG_PROJECT_LINKED_GAME
    auto selection = LinkedGameSelection();
#ifdef PG_PROJECT_DESKTOP_SETTINGS
    if (!selection.Owner.IsValid())
    {
        std::fputs("Invalid linked desktop Game selection\n", stderr);
        return EXIT_FAILURE;
    }
#endif
#else
    ProjectSelection selection{};
#endif
    for (const auto& entry : module::GeneratedStaticModuleCatalog().Entries)
    {
        modules.emplace_back(module::StaticModuleCandidate{.Query = entry.Query});
    }
#else
    ProjectSelection selection;
    std::optional<ProjectSource> source;
    if (!manifest.empty())
    {
        // toml++ 通过聚合头公开解析接口。
        // NOLINTNEXTLINE(misc-include-cleaner)
        source.emplace(toml::parse_file(manifest.u8string()));
        if (!*source)
        {
            std::cerr << "Invalid project: " << Utf8(manifest) << '\n';
            return EXIT_FAILURE;
        }
        fs::path path;
        std::string project;
        if (!FindDevelopmentManifest(manifest, source->table(), path, project) ||
            !ReadProjectRun(path, manifest, project, modules, selection))
        {
            return EXIT_FAILURE;
        }
#if defined(PG_PROJECT_STAGE_STARTUP) && !defined(PG_PROJECT_DESKTOP_EDITOR)
        deploymentRoot = path.parent_path();
#endif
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
#ifdef PG_PROJECT_STAGE_STARTUP
        deploymentRoot = package.parent_path();
#endif
        const bool hasPackage = fs::exists(package, error);
#if defined(PG_PROJECT_DESKTOP_SETTINGS) && !defined(PG_PROJECT_STATIC_CATALOG)
        if (!hasPackage)
        {
            std::cerr << "Missing project deployment: " << Utf8(package) << '\n';
            return EXIT_FAILURE;
        }
#endif
        if (hasPackage && !ReadProjectRun(package, {}, {}, modules, selection))
        {
            return EXIT_FAILURE;
        }
        if (error)
        {
            return EXIT_FAILURE;
        }
    }
#endif
#if defined(PG_PROJECT_STAGE_STARTUP) && !defined(PG_PROJECT_DESKTOP_EDITOR)
    if (selection.Deployment)
    {
        std::string diagnostic;
        auto opened = OpenStageView(deploymentRoot, *selection.Deployment, deployment::Layout::kDesktop, diagnostic);
        if (!opened)
        {
            std::println(stderr, "Game Stage {}: {}", selection.Name, diagnostic);
            return EXIT_FAILURE;
        }
        stageView = std::move(*opened);
        selection.Window = stageView->Entry.Startup.Window;
    }
#endif
#if defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)
    if (gameArgs != nullptr)
    {
        std::string diagnostic;
        const auto settings = ResolveWindow(selection.Window, *gameArgs, true, diagnostic);
        if (!settings)
        {
            std::cerr << diagnostic << '\n';
            return EXIT_FAILURE;
        }
        selection.Window = *settings;
    }
#endif
    std::span<const module::QueryModuleFn> residentQueries;
#ifdef PG_PROJECT_HAS_APPLICATION
    const std::array queries{
        renderer::QueryRendererModule, input::QueryInputModule, app::QueryApplicationModule, ecs::QueryEcsModule,
#if defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)
        window::QueryWindowModule,
#endif
    };
    if (selection.Owner.IsValid())
    {
        residentQueries = queries;
    }
#if defined(PG_PROJECT_STAGE_STARTUP) && !defined(PG_PROJECT_DESKTOP_EDITOR)
    const auto stageQueries = StageQueries(queries);
    if (stageView)
    {
        residentQueries = stageQueries;
    }
#endif
#ifdef PG_PROJECT_DESKTOP_EDITOR
    const auto editorQueries = StageQueries(std::array{
        renderer::QueryRendererModule,
        input::QueryInputModule,
        app::QueryApplicationModule,
        ecs::QueryEcsModule,
        editor::QuerySceneEditorModule,
        window::QueryWindowModule,
    });
    if (desktopEdit)
    {
        residentQueries = editorQueries;
    }
    const auto headlessQueries = StageQueries(queries);
    if (!desktopEdit && !scene.empty() && UsesAuthorPolicy(manifest.parent_path()))
    {
        residentQueries = headlessQueries;
    }
#endif
#endif
#ifdef PG_PROJECT_EDITOR_SCENE
    const std::array sceneQueries{ecs::QueryEcsModule};
    if (!scene.empty() && residentQueries.empty())
    {
        residentQueries = sceneQueries;
    }
#endif
    const auto run = [&](engine::EngineHost& host) -> Status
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
#ifdef PG_PROJECT_STAGE_STARTUP
        std::optional<StageSession> startup;
        if (stageView)
        {
            std::string diagnostic;
            auto loaded = StartStageSession(host, std::move(*stageView), Utf8(scene), deploymentRoot, diagnostic);
            if (!loaded)
            {
                std::println(stderr, "Game Stage {}: {}", selection.Name, diagnostic);
                return std::unexpected(loaded.error());
            }
            startup.emplace(std::move(*loaded));
        }
        const auto game = RunSelectedGame(host, selection, scene, startup ? &*startup : nullptr);
#ifdef PG_ORIGIN_ASSET_OBSERVATION
        if (startup)
        {
            const std::weak_ptr reader = startup->View;
            startup.reset();
            if (reader.expired())
            {
                std::println("origin reader released");
            }
        }
#endif
#else
        const auto game = RunSelectedGame(host, selection, scene);
#endif
        if (!game)
        {
            return game;
        }
#endif
        if (!snapshots)
        {
            return std::unexpected(snapshots.error());
        }
#ifdef PG_PROJECT_EDITOR_SCENE
#ifdef PG_PROJECT_DESKTOP_EDITOR
        if (desktopEdit && source)
        {
            return RunDesktopEditor(host, selection, manifest, scene);
        }
        if (!scene.empty() && source)
        {
            return RunEditorScene(host, selection.Owner, manifest, scene);
        }
#else
        if (!scene.empty())
        {
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
        }
#endif
#endif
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
} // namespace

#if defined(PG_PROJECT_DESKTOP_SETTINGS) && defined(PG_PROJECT_GRAPHICS_HOST)
int LaunchGame(const GameArguments& args)
{
#if PG_PLATFORM_MACOS
    @autoreleasepool
    {
        return LaunchProject(args.Project, args.Scene, false, &args);
    }
#else
    return LaunchProject(args.Project, args.Scene, false, &args);
#endif
}
#endif

int Launch(const std::filesystem::path& manifest, const std::filesystem::path& scene)
{
    return LaunchProject(manifest, scene, false);
}

#ifdef PG_PROJECT_DESKTOP_EDITOR
int LaunchEditor(const std::filesystem::path& manifest, std::optional<std::filesystem::path> initialScene)
{
    if (manifest.empty())
    {
        std::cerr << "--edit-scene requires --project\n";
        return EXIT_FAILURE;
    }
#if PG_PLATFORM_MACOS
    @autoreleasepool
    {
        return LaunchProject(manifest, std::move(initialScene).value_or(fs::path{}), true);
    }
#else
    return LaunchProject(manifest, std::move(initialScene).value_or(fs::path{}), true);
#endif
}
#endif
} // namespace pg::project
