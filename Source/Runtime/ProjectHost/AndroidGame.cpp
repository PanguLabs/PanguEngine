#include "GraphicsApplication.h"
#include "MobileGameConfig.h"
#include "MobileInput.h"
#include "Platform/AndroidActivity.h"
#include "Platform/AndroidJniThread.h"
#include "ProjectHost.h"
#include <ApplicationModule.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <InputModule.h>
#include <ModuleError.h>
#include <ModuleManager.h>
#include <RendererModule.h>
#include <WindowModule.h>
#include <android/asset_manager.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <array>
#include <cstddef>
#include <expected>
#include <jni.h>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#ifdef PG_PROJECT_STAGE_STARTUP
#include "Deployment/Catalog.h"
#include "Deployment/Entry.h"
#include "Deployment/FileSource.h"
#include "StageStartup.h"
#include <Check.h>
#include <MappingIdentity.h>
#include <android/asset_manager_jni.h>
#ifdef PG_ORIGIN_ANDROID_OBSERVATION
#include "MobileObservation.h"
#include <RendererAccess.h>
#include <RendererSession.h>
#include <ScopeAccess.h>
#endif
#include <algorithm>
#include <cstdint>
#include <format>
#else
#include "GameSceneRecipe.h"
#include <SceneContentTypes.h>
#endif
#ifdef PG_PROJECT_STATIC_CATALOG
#include <GeneratedModuleCatalog.h>
#else
#include <dlfcn.h>
#include <filesystem>
#endif

namespace pg::app::detail
{
namespace
{
[[nodiscard]] Result<std::string> ReadActivityExtra(const ANativeActivity& activity, const char* name)
{
    auto& vm = *activity.vm;
    const auto attached = AttachActivityThread(vm);
    if (!attached)
    {
        return std::unexpected(attached.error());
    }
    void* currentEnv{};
    if (vm.GetEnv(&currentEnv, JNI_VERSION_1_6) != JNI_OK)
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kOpen, renderer::RendererError::kNativeFailure));
    }
    auto* const env = static_cast<JNIEnv*>(currentEnv);
    auto* const type = env->GetObjectClass(activity.clazz);
    auto* const getIntent =
        type != nullptr ? env->GetMethodID(type, "getIntent", "()Landroid/content/Intent;") : nullptr;
    auto* const intent = getIntent != nullptr ? env->CallObjectMethodA(activity.clazz, getIntent, nullptr) : nullptr;
    auto* const intentType = intent != nullptr ? env->GetObjectClass(intent) : nullptr;
    auto* const getExtra =
        intentType != nullptr ? env->GetMethodID(intentType, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;")
                              : nullptr;
    auto* const key = getExtra != nullptr ? env->NewStringUTF(name) : nullptr;
    const jvalue argument{.l = key};
    // getStringExtra 的 JNI 签名保证返回类型为 String。
    auto* const extra =
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        key != nullptr ? static_cast<jstring>(env->CallObjectMethodA(intent, getExtra, &argument)) : nullptr;
    std::string value;
    if (extra != nullptr)
    {
        if (const auto* text = env->GetStringUTFChars(extra, nullptr))
        {
            value = text;
            env->ReleaseStringUTFChars(extra, text);
        }
    }
    const bool failed = env->ExceptionCheck() != JNI_FALSE;
    if (failed)
    {
        env->ExceptionClear();
    }
    if (*attached)
    {
        vm.DetachCurrentThread();
    }
    if (failed || key == nullptr)
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kOpen, renderer::RendererError::kNativeFailure));
    }
    return value;
}

#ifdef PG_PROJECT_STAGE_STARTUP
#ifdef PG_ORIGIN_ANDROID_OBSERVATION
// 仅测试副本装配。窗口代次和 Renderer 设备代次必须分别取样。
class OriginObservation final : public MobileObservation
{
public:
    explicit OriginObservation(renderer::RendererSession& session)
        : Session(&session)
    {
    }
    ~OriginObservation() override { BindMobileObservation(nullptr); }
    OriginObservation(const OriginObservation&) = delete;
    OriginObservation(OriginObservation&&) = delete;
    OriginObservation& operator=(const OriginObservation&) = delete;
    OriginObservation& operator=(OriginObservation&&) = delete;

    void Loaded(ecs::World& /*world*/, std::span<const scene::InstanceBinding> /*published*/) noexcept override {}
    void Advanced(ecs::World& /*world*/, double /*deltaSeconds*/) noexcept override {}
    void Stopping() noexcept override {}
    void Context(const void* /*system*/, std::uint64_t /*id*/) noexcept override {}
    void Tick(std::int64_t /*nanoseconds*/, bool /*reset*/) noexcept override {}
    void Record(std::string_view event) noexcept override
    {
        if (event.starts_with("touch "))
        {
            __android_log_write(ANDROID_LOG_INFO, "PanguApplication",
                                std::format("stage-{} renderer={}", event, Session->OverlayDeviceGeneration()).c_str());
            Touch = true;
        }
    }
    void Presented(std::uint64_t generation, renderer::SurfaceId /*surface*/) noexcept override
    {
        const auto device = Session->OverlayDeviceGeneration();
        if (Window != generation || Device != device || Touch)
        {
            __android_log_write(
                ANDROID_LOG_INFO, "PanguApplication",
                std::format("stage-present window={} renderer={} touch={:d}", generation, device, Touch).c_str());
            Window = generation;
            Device = device;
            Touch = false;
        }
    }

private:
    renderer::RendererSession* Session;
    std::uint64_t Window{};
    std::uint64_t Device{};
    bool Touch{};
};
#endif

[[nodiscard]] deployment::Checked<deployment::Bytes> ReadPackageMember(AAssetManager* manager, std::string_view member,
                                                                       std::uint64_t limit)
{
    const auto unreadable = std::unexpected(deployment::DeploymentError{
        .Code = deployment::DeploymentErrorCode::kPath,
        .Field = "assets",
        .Member = std::string{member},
    });
    if (manager == nullptr)
    {
        return unreadable;
    }
    const auto path = std::string{member};
    const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset{
        AAssetManager_open(manager, path.c_str(), AASSET_MODE_STREAMING), AAsset_close};
    if (!asset)
    {
        return unreadable;
    }
    auto bytes =
        project::ReadMobilePackageMember(AAsset_getLength64(asset.get()), limit, [&](std::span<std::byte> buffer)
                                         { return AAsset_read(asset.get(), buffer.data(), buffer.size()); });
    if (!bytes)
    {
        return unreadable;
    }
    return std::move(*bytes);
}

// AAssetManager_fromJava 的原生指针仅在对应的 Java 对象存活时有效。
[[nodiscard]] Result<std::shared_ptr<AAssetManager>> RetainAssets(const ANativeActivity& activity)
{
    auto* const vm = activity.vm;
    const auto attached = AttachActivityThread(*vm);
    if (!attached)
    {
        return std::unexpected(attached.error());
    }
    void* current{};
    PG_CHECK(vm->GetEnv(&current, JNI_VERSION_1_6) == JNI_OK, "Missing attached JNI environment");
    auto* const env = static_cast<JNIEnv*>(current);
    auto* const type = env->GetObjectClass(activity.clazz);
    auto* const get =
        type != nullptr ? env->GetMethodID(type, "getAssets", "()Landroid/content/res/AssetManager;") : nullptr;
    auto* const local = get != nullptr ? env->CallObjectMethodA(activity.clazz, get, nullptr) : nullptr;
    auto* const global = local != nullptr && env->ExceptionCheck() == JNI_FALSE ? env->NewGlobalRef(local) : nullptr;
    auto* const manager = global != nullptr ? AAssetManager_fromJava(env, global) : nullptr;
    const bool failed = env->ExceptionCheck() != JNI_FALSE || manager == nullptr;
    if (failed)
    {
        env->ExceptionClear();
        env->DeleteGlobalRef(global);
    }
    env->DeleteLocalRef(local);
    env->DeleteLocalRef(type);
    if (*attached)
    {
        vm->DetachCurrentThread();
    }
    if (failed)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    return std::shared_ptr<AAssetManager>{
        manager, [vm, global](AAssetManager*)
        {
            const auto detach = AttachActivityThread(*vm);
            void* thread{};
            PG_CHECK(detach && vm->GetEnv(&thread, JNI_VERSION_1_6) == JNI_OK, "Unable to release AssetManager");
            static_cast<JNIEnv*>(thread)->DeleteGlobalRef(global);
            if (*detach)
            {
                vm->DetachCurrentThread();
            }
#ifdef PG_ORIGIN_ANDROID_OBSERVATION
            __android_log_write(ANDROID_LOG_INFO, "PanguApplication", "stage-provider-released");
#endif
        }};
}

[[nodiscard]] Result<deployment::DeploymentView> ReadActivityStage(const ANativeActivity& activity)
{
    constexpr const char* kLogTag = "PanguApplication";
    if (kStageEntry != deployment::kEntryName)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    auto manager = RetainAssets(activity);
    if (!manager)
    {
        return std::unexpected(manager.error());
    }
    deployment::Source source{[retained = std::move(*manager)](std::string_view member, std::uint64_t limit)
                              { return ReadPackageMember(retained.get(), member, limit); }};
    const deployment::Identity identity{.ProjectId = std::string{kStageProjectId}, .Target = std::string{kStageTarget}};
    auto view = deployment::OpenDeployment(std::move(source), identity, deployment::Layout::kBundle);
    if (!view)
    {
        const auto message = std::format("Stage {}: {}", view.error().Field, view.error().Member);
        __android_log_write(ANDROID_LOG_ERROR, kLogTag, message.c_str());
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    return std::move(*view);
}

void LogStage(const project::LoadedStage& loaded, std::string_view scene, std::string_view run)
{
    constexpr const char* kLogTag = "PanguApplication";
    const auto key = std::format("stage-scene {}", scene);
    __android_log_write(ANDROID_LOG_INFO, kLogTag, key.c_str());
    constexpr std::size_t kRunLength = 24;
    if (run.size() == kRunLength &&
        std::ranges::all_of(run, [](char digit)
                            { return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'); }))
    {
        const auto evidence = std::format("stage-run {} scene={}", run, scene);
        __android_log_write(ANDROID_LOG_INFO, kLogTag, evidence.c_str());
    }
    for (const auto& activation : loaded.Mappings.InitialMappings)
    {
        const auto mapping = "stage-mapping " + input::content::FormatMappingId(activation.Id);
        __android_log_write(ANDROID_LOG_INFO, kLogTag, mapping.c_str());
    }
}
#else
[[nodiscard]] Result<std::string> ReadActivitySceneFile(AAssetManager* manager, const std::string& member)
{
    if (manager == nullptr)
    {
        return project::SceneRecipeError();
    }
    const auto path = "CompiledAssets/" + member;
    const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset{
        AAssetManager_open(manager, path.c_str(), AASSET_MODE_STREAMING), AAsset_close};
    if (!asset)
    {
        return project::SceneRecipeError();
    }
    const auto length = AAsset_getLength64(asset.get());
    if (length <= 0 || std::cmp_greater(length, scene::kMaxSceneRecipeBytes))
    {
        return project::SceneRecipeError();
    }
    std::string bytes(static_cast<std::size_t>(length), '\0');
    std::size_t offset{};
    while (offset < bytes.size())
    {
        const auto count = AAsset_read(asset.get(), &bytes.at(offset), bytes.size() - offset);
        if (count <= 0)
        {
            return project::SceneRecipeError();
        }
        offset += static_cast<std::size_t>(count);
    }
    return bytes;
}

[[nodiscard]] Result<std::vector<std::byte>> ReadActivityInputFile(AAssetManager* manager, std::string_view member)
{
    const auto invalid = std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    if (manager == nullptr)
    {
        return invalid;
    }
    // LoadRecipes 在调用读取器前核对成员名，Recipe 名必须由映射 ID 派生。
    const auto path = "CompiledAssets/" + std::string{member};
    const std::unique_ptr<AAsset, decltype(&AAsset_close)> asset{
        AAssetManager_open(manager, path.c_str(), AASSET_MODE_STREAMING), AAsset_close};
    if (!asset)
    {
        return invalid;
    }
    const auto length = AAsset_getLength64(asset.get());
    std::vector<std::byte> bytes;
    if (length <= 0 || std::cmp_greater(length, bytes.max_size()))
    {
        return invalid;
    }
    bytes.resize(static_cast<std::size_t>(length));
    if (const auto status =
            project::ReadMobileInputBytes(bytes, [&](std::span<std::byte> remaining)
                                          { return AAsset_read(asset.get(), remaining.data(), remaining.size()); });
        !status)
    {
        return std::unexpected(status.error());
    }
    return bytes;
}
#endif

Status RunAndroidProject(const ANativeActivity& activity, GraphicsApplicationPlatform& platform) noexcept
{
    const auto scene = ReadActivityExtra(activity, "scene");
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
#ifdef PG_PROJECT_STAGE_STARTUP
    const auto runId = ReadActivityExtra(activity, "panguStageRun");
    if (!runId)
    {
        return std::unexpected(runId.error());
    }
    auto stageView = ReadActivityStage(activity);
    if (!stageView)
    {
        return std::unexpected(stageView.error());
    }
#else
    auto assets = GameAssets();
    std::string assetRoot{"CompiledAssets"};
    const auto loadedRecipe =
        project::ReadGameSceneRecipe(assets, *scene, [&](const std::string& member)
                                     { return ReadActivitySceneFile(activity.assetManager, member); });
    if (!loadedRecipe)
    {
        return std::unexpected(loadedRecipe.error());
    }
    std::string diagnostic;
    const auto loadedMappings = project::ReadMobileInput(
        GameInputSettings(),
        [&](std::string_view member) { return ReadActivityInputFile(activity.assetManager, member); }, diagnostic);
    if (!loadedMappings)
    {
        __android_log_write(ANDROID_LOG_ERROR, "PanguApplication", diagnostic.c_str());
        return std::unexpected(loadedMappings.error());
    }
    const auto& recipe = *loadedRecipe;
    const auto& mappings = *loadedMappings;
#endif
    std::vector<module::ModuleLoadCandidate> modules;
#ifdef PG_PROJECT_STATIC_CATALOG
    for (const auto& entry : module::GeneratedStaticModuleCatalog().Entries)
    {
        modules.emplace_back(module::StaticModuleCandidate{.Query = entry.Query});
    }
#else
    static constexpr char kImageAnchor{};
    Dl_info image{};
    if (dladdr(static_cast<const void*>(&kImageAnchor), &image) == 0 || image.dli_fname == nullptr)
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kOpen, renderer::RendererError::kNativeFailure));
    }
    const auto directory = std::filesystem::path{image.dli_fname}.parent_path();
    AppendSharedGameModules(modules, [&](const char* name) { return directory / name; });
#endif
    constexpr std::array kBaseQueries{
        renderer::QueryRendererModule, window::QueryWindowModule, input::QueryInputModule,
        QueryApplicationModule,        ecs::QueryEcsModule,
    };
#ifdef PG_PROJECT_STAGE_STARTUP
    constexpr auto kQueries = project::StageQueries(kBaseQueries);
#else
    constexpr auto kQueries = kBaseQueries;
#endif
    const auto run = [&](engine::EngineHost& host) -> Status
    {
#ifdef PG_PROJECT_STAGE_STARTUP
        // StageSession 先关闭管理器和读取任务，随后统一撤销包别名，最后由调用者关闭 Host。
        struct PackageGuard
        {
            explicit PackageGuard(const deployment::Source& source)
                : Reader(source)
            {
            }
            PackageGuard(const PackageGuard&) = delete;
            PackageGuard(PackageGuard&&) = delete;
            PackageGuard& operator=(const PackageGuard&) = delete;
            PackageGuard& operator=(PackageGuard&&) = delete;
            deployment::Source Reader;
            ~PackageGuard() { Reader.RetirePackage(); }
        };
        const PackageGuard guard{stageView->Source};
        std::string diagnostic;
        auto stage = project::StartStageSession(host, std::move(*stageView), *scene, {}, diagnostic);
        if (!stage)
        {
            __android_log_write(ANDROID_LOG_ERROR, "PanguApplication", diagnostic.c_str());
            return std::unexpected(stage.error());
        }
        LogStage(stage->Loaded, *scene, *runId);
#ifdef PG_ORIGIN_ANDROID_OBSERVATION
        const auto access = renderer::AcquireRenderer(host);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        const auto session = access->TryBorrow();
        if (!session)
        {
            return std::unexpected(session.error());
        }
        OriginObservation observation{**session};
        BindMobileObservation(&observation);
#endif
        auto assets = std::move(stage->AssetFiles);
        auto assetRoot = std::move(stage->AssetRoot);
        const auto& recipe = stage->Loaded.Recipe;
        const auto& mappings = stage->Loaded.Mappings;
#endif
        return RunActivityEntry(host, kGameModule, kGameName, *scene, platform,
                                {
                                    .ProjectName = std::string{kGameName},
                                    .ShaderFiles = GameShaders(),
                                    .AssetRoot = std::move(assetRoot),
                                    .AssetFiles = std::move(assets),
#ifdef PG_PROJECT_STAGE_STARTUP
                                    .RequireSceneShaders = stage->RequiresSceneShaders(),
#endif
                                },
                                recipe ? &*recipe : nullptr, mappings);
    };
    return project::RunProjectHost(modules, kQueries, run).Outcome;
}
} // namespace
} // namespace pg::app::detail

extern "C" void android_main(android_app* app)
{
    pg::app::detail::RunAndroidActivity(*app, pg::app::detail::RunAndroidProject);
}
