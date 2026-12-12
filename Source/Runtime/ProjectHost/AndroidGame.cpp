#include "GraphicsApplication.h"
#include "MobileGameConfig.h"
#include "Platform/AndroidActivity.h"
#include "Platform/AndroidJniThread.h"
#include "ProjectHost.h"
#include <ApplicationModule.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <ModuleDescriptor.h>
#include <ModuleManager.h>
#include <RendererModule.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <array>
#include <expected>
#include <jni.h>
#include <string>
#include <vector>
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
Result<std::string> ReadScene(const ANativeActivity& activity)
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
    auto* const key = getExtra != nullptr ? env->NewStringUTF("scene") : nullptr;
    const jvalue argument{.l = key};
    // getStringExtra 的 JNI 签名保证返回类型为 String。
    auto* const extra =
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        key != nullptr ? static_cast<jstring>(env->CallObjectMethodA(intent, getExtra, &argument)) : nullptr;
    std::string scene;
    if (extra != nullptr)
    {
        if (const auto* value = env->GetStringUTFChars(extra, nullptr))
        {
            scene = value;
            env->ReleaseStringUTFChars(extra, value);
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
    return scene;
}

Status RunAndroidProject(const ANativeActivity& activity, GraphicsApplicationPlatform& platform) noexcept
{
    const auto scene = ReadScene(activity);
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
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
    constexpr std::array kQueries{renderer::QueryRendererModule, QueryApplicationModule, ecs::QueryEcsModule};
    const auto run = [&](engine::EngineHost& host)
    {
        return RunActivityEntry(host, kGameModule, kGameName, *scene, platform,
                                {
                                    .ProjectName = std::string{kGameName},
                                    .ShaderFiles = GameShaders(),
                                    .AssetRoot = "CompiledAssets",
                                    .AssetFiles = GameAssets(),
                                });
    };
    return project::RunProjectHost(modules, kQueries, run).Outcome;
}
} // namespace
} // namespace pg::app::detail

extern "C" void android_main(android_app* app)
{
    pg::app::detail::RunAndroidActivity(*app, pg::app::detail::RunAndroidProject);
}
