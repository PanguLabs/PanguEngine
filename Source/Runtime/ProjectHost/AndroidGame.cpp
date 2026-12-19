#include "GameSceneRecipe.h"
#include "GraphicsApplication.h"
#include "MobileGameConfig.h"
#include "Platform/AndroidActivity.h"
#include "Platform/AndroidJniThread.h"
#include "ProjectHost.h"
#include <ApplicationModule.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <InputModule.h>
#include <ModuleManager.h>
#include <RendererModule.h>
#include <SceneContentTypes.h>
#include <android/asset_manager.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <array>
#include <cstddef>
#include <expected>
#include <jni.h>
#include <memory>
#include <string>
#include <utility>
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

Status RunAndroidProject(const ANativeActivity& activity, GraphicsApplicationPlatform& platform) noexcept
{
    const auto scene = ReadScene(activity);
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
    auto assets = GameAssets();
    const auto recipe = project::ReadGameSceneRecipe(assets, *scene, [&](const std::string& member)
                                                     { return ReadActivitySceneFile(activity.assetManager, member); });
    if (!recipe)
    {
        return std::unexpected(recipe.error());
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
    constexpr std::array kQueries{
        renderer::QueryRendererModule,
        input::QueryInputModule,
        QueryApplicationModule,
        ecs::QueryEcsModule,
    };
    const auto run = [&](engine::EngineHost& host)
    {
        return RunActivityEntry(host, kGameModule, kGameName, *scene, platform,
                                {
                                    .ProjectName = std::string{kGameName},
                                    .ShaderFiles = GameShaders(),
                                    .AssetRoot = "CompiledAssets",
                                    .AssetFiles = std::move(assets),
                                },
                                *recipe ? &recipe->value() : nullptr);
    };
    return project::RunProjectHost(modules, kQueries, run).Outcome;
}
} // namespace
} // namespace pg::app::detail

extern "C" void android_main(android_app* app)
{
    pg::app::detail::RunAndroidActivity(*app, pg::app::detail::RunAndroidProject);
}
