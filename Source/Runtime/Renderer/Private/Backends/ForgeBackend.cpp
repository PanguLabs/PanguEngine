#include "ForgeBackend.h"
#ifdef PG_ORIGIN_ASSET_OBSERVATION
#include <filesystem>
#include <system_error>
#endif
#include "../SceneDrawData.h"
#include "ForgeSceneResources.h"
#include "ForgeVisibilityBuffer2.h"
#include "PanguForgeFileLoad.h"
#include <PanguPlatform.h>

#include "../FrameBackend.h"
#include "../NativeSurface.h"
#include "../SceneTransfers.h"
#include "RenderScene.h"

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneResourceSource.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#if PG_PLATFORM_WINDOWS
#include "DxgiOverlayPresent.h"
#include <iterator>
#endif

#if PG_PLATFORM_WINDOWS || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
#include "ForgeOverlay.h"
#endif

#if PG_PLATFORM_APPLE
#import <Foundation/Foundation.h>
#import <QuartzCore/CAMetalLayer.h>
#if PG_PLATFORM_IOS
#import <UIKit/UIView.h>
#else
#import <AppKit/NSView.h>
#endif
#elif PG_PLATFORM_LINUX
#include <dlfcn.h>
#include <filesystem>
#include <link.h>
#include <ranges>
#include <system_error>
#endif

#include <Common_3/Graphics/GraphicsConfig.h>
#include <Common_3/Graphics/Interfaces/IGraphics.h>

#include "ForgeSurfaceRetirement.h"

#ifdef DIRECT3D12
#include <Common_3/Graphics/Direct3D12/Direct3D12Hooks.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/Direct3d12Agility/include/d3d12sdklayers.h>
#endif

#include <Common_3/OS/Interfaces/IOperatingSystem.h>
#include <Common_3/Resources/ResourceLoader/Interfaces/IResourceLoader.h>
#include <Common_3/Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_base.h>
#include <Common_3/Utilities/Interfaces/IFileSystem.h>
#include <Common_3/Utilities/Interfaces/ILog.h> // IWYU pragma: keep
#include <Common_3/Utilities/Log/Log.h>

#if PG_PLATFORM_LINUX
#include "SurfacePresentQueue.h"
#include "VulkanCommandFence.h"
#include "VulkanOverlayPresent.h"
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_wayland.h>
#include <Common_3/Graphics/Vulkan/VulkanConfig.h>
#endif

#if PG_PLATFORM_WINDOWS
// Forge 图形头已按目标架构载入 windows.h。
#include <libloaderapi.h>
#include <minwindef.h>
#include <stringapiset.h>
#include <winerror.h>
#include <winnls.h>
#include <winuser.h>
#endif
// Forge 的分配宏要求此头在标准库头之后引入。
#include <Common_3/Graphics/FSL/defaults.h>
#include <Common_3/Utilities/Interfaces/IMemory.h>
#include <MeshTransform.srt.h>

#if PG_PLATFORM_ANDROID
extern "C" WindowDesc gWindow;
#endif

#ifdef Status
#undef Status
#endif

// Forge v1.63 资源加载器的外部入口，当前未在 IResourceLoader.h 声明。
const char* getShaderPlatformName(); // NOLINT(readability-identifier-naming)

namespace pg::renderer::detail
{
namespace
{
constexpr auto* kAppName = "PanguRenderer";

[[nodiscard]] std::unexpected<Error> Failure(RendererStage stage,
                                             RendererError cause = RendererError::kNativeFailure) noexcept
{
    return std::unexpected(MakeRendererError(stage, cause));
}

constexpr auto* kGpuDataFile = "gpu.data";
constexpr auto* kGpuConfigFile = "gpu.cfg";
constexpr auto* kVertexShaderFile = "Graph.vert";
constexpr auto* kTransformShaderFile = "MeshTransform.vert";
constexpr auto* kFragmentShaderFile = "Graph.frag";
#ifdef DIRECT3D12
constexpr auto* kGraphicsRootFile = "default.rootsig";
#endif
#ifdef METAL
constexpr auto* kShaderSuffix = ".metal";
#else
constexpr auto* kShaderSuffix = "";
#endif

[[nodiscard]] bool ValidateShaderContainer(FileStream& stream, std::uint64_t requiredVariant) noexcept
{
    const auto fileSize = fsGetStreamFileSize(&stream);
    forge::FslHeader header{};
    if (fileSize < 0 || fsReadFromStream(&stream, &header, sizeof(header)) != sizeof(header))
    {
        return false;
    }
    return forge::ValidateShaderVariants(
        static_cast<std::uint64_t>(fileSize), header, requiredVariant, [&](forge::FslVariant& variant)
        { return fsReadFromStream(&stream, &variant, sizeof(variant)) == sizeof(variant); });
}

struct GpuTriangleVertex
{
    std::array<float, 2> Position;
    std::array<float, 4> Color;
};

static_assert(sizeof(GpuTriangleVertex) == sizeof(float) * 6);
constexpr std::uint32_t kTriangleVertexCount = 3;
constexpr std::uint32_t kTriangleVertexStride = sizeof(GpuTriangleVertex);

[[nodiscard]] GpuTriangleVertex PackVertex(const TriangleVertex& vertex) noexcept
{
    return {
        .Position = {vertex.X, vertex.Y},
        .Color = {vertex.Color.R, vertex.Color.G, vertex.Color.B, vertex.Color.A},
    };
}

#if !PG_PLATFORM_ANDROID
#ifdef DIRECT3D12
constexpr std::string_view kLongestShaderFile = kGraphicsRootFile;
#else
constexpr std::string_view kLongestShaderFile = kFragmentShaderFile;
#endif
constexpr auto kGpuDataFileBytes = std::string_view{kGpuDataFile}.size() + 1;
static_assert(kGpuDataFileBytes > std::string_view{kGpuConfigFile}.size());
static_assert(kLongestShaderFile.size() >= std::string_view{kVertexShaderFile}.size() &&
              kLongestShaderFile.size() >= std::string_view{kFragmentShaderFile}.size());

[[nodiscard]] constexpr bool ForgeResourcePathFits(std::size_t prefixBytes) noexcept
{
    // Forge 会把资源目录、文件名和结尾 NUL 放入同一个固定缓冲区。
    return prefixBytes > 0 && prefixBytes <= FS_MAX_PATH - kGpuDataFileBytes;
}

[[nodiscard]] bool ForgeResourceDirectory(std::array<char, FS_MAX_PATH>& path) noexcept
{
#if PG_PLATFORM_WINDOWS
    std::array<wchar_t, FS_MAX_PATH> image{};
    const auto length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (length == 0 || length == image.size())
    {
        return false;
    }
    const auto slash = std::find(std::make_reverse_iterator(image.begin() + length), image.rend(), L'\\');
    if (slash == image.rend())
    {
        return false;
    }
    *slash.base() = L'\0';
    const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, image.data(), -1, path.data(),
                                           static_cast<int>(path.size()), nullptr, nullptr);
    return bytes > 0 && ForgeResourcePathFits(static_cast<std::size_t>(bytes - 1));
#elif PG_PLATFORM_APPLE
#if PG_PLATFORM_IOS
    NSURL* const directory = NSBundle.mainBundle.resourceURL;
#else
    NSURL* const directory = NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent;
#endif
    NSString* const directoryPath = [directory.path stringByAppendingString:@"/"];
    return [directoryPath getFileSystemRepresentation:path.data() maxLength:path.size()] == YES &&
           ForgeResourcePathFits(std::strlen(path.data()));
#else
    std::error_code error;
    auto directory = std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
    if (error || directory.empty())
    {
        return false;
    }
    // Forge 的 Unix IO 直接连接资源目录和文件名。
    directory /= "";
    const auto& bytes = directory.native();
    if (!ForgeResourcePathFits(bytes.size()))
    {
        return false;
    }
    bytes.copy(path.data(), bytes.size());
    return true;
#endif
}
#endif

[[nodiscard]] WindowHandle ForgeWindow(const NativeSurface& surface, PixelSize size) noexcept
{
    WindowHandle window{};
#if !PG_PLATFORM_APPLE
    (void)size;
#endif
#if PG_PLATFORM_WINDOWS
    if (const auto* handle = std::get_if<Win32Surface>(&surface.Handle());
        handle != nullptr && IsWindow(handle->Window) != FALSE)
    {
        window.type = WINDOW_HANDLE_TYPE_WIN32;
        window.window = handle->Window;
    }
#elif PG_PLATFORM_ANDROID
    if (const auto* handle = std::get_if<AndroidSurface>(&surface.Handle()); handle != nullptr)
    {
        window.type = WINDOW_HANDLE_TYPE_ANDROID;
        window.window = handle->Window;
    }
#elif PG_PLATFORM_APPLE
    if (const auto* handle = std::get_if<MetalSurface>(&surface.Handle()); handle != nullptr)
    {
#if PG_PLATFORM_IOS
        UIView* const view = (__bridge UIView*)handle->View;
#else
        NSView* const view = (__bridge NSView*)handle->View;
#endif
        CAMetalLayer* const layer = (__bridge CAMetalLayer*)handle->Layer;
        if (view != nil && layer != nil && view.layer == layer)
        {
            layer.drawableSize = CGSizeMake(size.Width, size.Height);
            window.window = handle->View;
        }
    }
#else
    if (const auto* handle = std::get_if<WaylandSurface>(&surface.Handle());
        handle != nullptr && handle->Display != nullptr && handle->Surface != nullptr)
    {
        window.type = WINDOW_HANDLE_TYPE_WAYLAND;
        // Forge 的 C 接口用 type 选择匿名联合体的 Wayland 成员。
        // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
        window.wl_display = handle->Display;
        window.wl_surface = handle->Surface;
        // NOLINTEND(cppcoreguidelines-pro-type-union-access)
    }
#endif
    return window;
}

#if PG_PLATFORM_LINUX
// NVIDIA 580 在每次重载时重新分配静态 TLS，反复重建实例会耗尽 glibc 的预留空间。
// 仅保留 ICD 已载入的 TLS 辅助库。驱动、验证层、实例和设备仍按原生命周期释放。
void KeepNvidiaTlsResident()
{
    std::string path;
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* result)
        {
            const std::string_view name{info->dlpi_name};
            const auto slash = name.find_last_of('/');
            const auto file = slash == std::string_view::npos ? name : name.substr(slash + 1);
            if (file != "libnvidia-tls.so" && !file.starts_with("libnvidia-tls.so."))
            {
                return 0;
            }
            *static_cast<std::string*>(result) = name;
            return 1;
        },
        &path);
    if (!path.empty())
    {
        if (auto* handle = dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE); handle != nullptr)
        {
            dlclose(handle);
        }
    }
}

[[nodiscard]] bool CanPresentToWayland(VkInstance instance, VkPhysicalDevice gpu, const WaylandSurface& window) noexcept
{
    if (window.Display == nullptr || window.Surface == nullptr || vkCreateWaylandSurfaceKHR == nullptr ||
        vkDestroySurfaceKHR == nullptr || vkGetPhysicalDeviceSurfaceSupportKHR == nullptr)
    {
        return false;
    }
    VkWaylandSurfaceCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
    info.display = window.Display;
    info.surface = window.Surface;
    VkSurfaceKHR surface{};
    if (vkCreateWaylandSurfaceKHR(instance, &info, nullptr, &surface) != VK_SUCCESS)
    {
        return false;
    }
    const bool supported = HasSurfacePresentQueue(gpu, surface, vkGetPhysicalDeviceQueueFamilyProperties,
                                                  vkGetPhysicalDeviceSurfaceSupportKHR);
    vkDestroySurfaceKHR(instance, surface, nullptr);
    return supported;
}

[[nodiscard]] std::optional<std::uint32_t> SelectWaylandGpu(RendererContext& context, const NativeSurface* surface)
{
    // gpu.cfg 的排序可优先选择随后会被厂商规则拒绝的集显。只对可用设备排序，
    // 并将选中项映射回 Forge Context，保留驱动筛选和用户的 GPU 偏好。
    const auto devices = std::span{context.mGpus}.first(context.mGpuCount);
    const auto* window = surface != nullptr ? std::get_if<WaylandSurface>(&surface->Handle()) : nullptr;
    std::vector<GpuDesc> supported;
    std::vector<std::uint32_t> indices;
    for (auto [index, device] : std::views::enumerate(devices))
    {
        if (device.mGraphicsQueueSupported && device.mGpuVendorPreset.mPresetLevel >= GPU_PRESET_VERYLOW &&
            util_check_is_gpu_supported(&device) && checkDriverRejectionSettings(&device) &&
            (surface == nullptr ||
             (window != nullptr && CanPresentToWayland(context.mVk.pInstance, device.mVk.pGpu, *window))))
        {
            supported.push_back(device);
            indices.push_back(static_cast<std::uint32_t>(index));
        }
    }
    if (supported.empty())
    {
        return std::nullopt;
    }
    const auto best = util_select_best_gpu(supported.data(), static_cast<std::uint32_t>(supported.size()));
    return best < indices.size() ? std::optional{indices.at(best)} : std::nullopt;
}
#endif

class ForgeBackend final : public FrameBackend
{
public:
    [[nodiscard]] Status Open(RendererOpenDesc desc) noexcept override;
    [[nodiscard]] Status LoadMeshResource(MeshId id, std::string_view member,
                                          std::string_view& failureDetail) noexcept override;
    [[nodiscard]] Status LoadTextureResource(TextureId id, std::string_view member,
                                             std::string_view& failureDetail) noexcept override;
    [[nodiscard]] const SceneMeshLayout& MeshLayout(MeshId id) const noexcept override
    {
        return SceneResources.MeshLayout(id);
    }
    void ReleaseResource(MeshId id) noexcept override { SceneResources.Release(id, Transfers()); }
    void ReleaseResource(TextureId id) noexcept override { SceneResources.Release(id, Transfers()); }
    [[nodiscard]] Status Attach(NativeSurface surface, PixelSize size) noexcept override;
    [[nodiscard]] Result<AcquireResult> Acquire() noexcept override;
    [[nodiscard]] Status Submit(LinearColor color, FrameDraw draw) noexcept override;
    [[nodiscard]] Status CheckDevice(RendererStage stage) noexcept override;
    [[nodiscard]] Result<PresentResult> PresentImage() noexcept override;
    [[nodiscard]] Status RetireSurface() noexcept override;
    [[nodiscard]] Status Close() noexcept override;

private:
    [[nodiscard]] Result<ResourceCommit> UploadMesh(MeshId id, const MeshInput& input,
                                                    SceneMeshLayout layout) noexcept override;
    [[nodiscard]] Result<ResourceCommit> UploadTexture(TextureId id, const TextureInput& input) noexcept override;
    [[nodiscard]] ForgeSceneResources::UploadContext UploadContext() noexcept
    {
        return {.Graphics = GraphicsQueue, .Device = Device, .Transfers = &Transfers()};
    }
    [[nodiscard]] Result<ResourceCommit> CheckUpload(Result<ResourceCommit> candidate) noexcept;
    void CancelTransfers() noexcept override { SceneResources.Clear(); }
    void GraphicsCompleted() noexcept
    {
        if (const auto completed = std::exchange(PendingGraphics, std::nullopt))
        {
            Transfers().Complete(*completed);
#ifdef PG_ORIGIN_ASSET_OBSERVATION
            std::println("origin fence device={} serial={}", completed->DeviceGeneration, completed->Value);
#endif
        }
    }
    enum class RuntimeState : std::uint8_t
    {
        kClosed,
        kMemory,
        kFileSystem,
        kLog,
        kGpuConfig,
    };

    [[nodiscard]] Status OpenRuntime(RendererOpenDesc desc) noexcept;
    [[nodiscard]] Status WaitForCommandFence(RendererStage stage) noexcept override;
    [[nodiscard]] Status PrepareGeometry(FrameDraw draw) noexcept override;
#if PG_PLATFORM_MACOS
    void PublishOverlay() noexcept override { Overlay.Publish(); }
#endif
    [[nodiscard]] Status OpenCommands() noexcept;
#if PG_PLATFORM_LINUX
    [[nodiscard]] Result<PresentResult> PresentWayland(const QueuePresentDesc& present) noexcept;
#endif
    [[nodiscard]] bool ShaderBinaryAvailable(const char* name, std::uint64_t variant,
                                             bool directoryAvailable) const noexcept;
    [[nodiscard]] bool SceneShadersAvailable() const noexcept;
    [[nodiscard]] Status OpenGraphicsRootSignature() noexcept;
    [[nodiscard]] Status OpenGeometryShader(bool transformed) noexcept;
    [[nodiscard]] Status OpenTransformBuffer() noexcept;
    void OpenLoader() noexcept;
    [[nodiscard]] Status OpenIndexedMesh(const IndexedQuad& quad) noexcept;
    [[nodiscard]] Status OpenTriangleBuffer() noexcept;
    void RecordGeometry(const RenderTarget& target, FrameDraw draw) noexcept;
    void ReleaseSurfaceResources() noexcept;
    void CloseTriangleResources() noexcept;

    ForgeVisibilityBuffer2 ScenePipeline;
    bool SceneShadersReady{};
    bool SceneDirectoryAvailable{};
    ForgeSceneResources SceneResources;
    std::uint64_t GraphicsSerial{};
    std::optional<QueueUse> PendingGraphics;
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
    ForgeOverlay Overlay;
#endif
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX
    bool OverlaySubmitted{};
#elif PG_PLATFORM_MACOS
    id<MTLCommandBuffer> MetalAtlasCommand{};
#endif
    std::string AssetRoot;
    RuntimeState Runtime = RuntimeState::kClosed;
#if defined(DIRECT3D12) || defined(METAL) || (defined(VULKAN) && !PG_PLATFORM_ANDROID)
    RendererContext* Context{};
#endif
    Renderer* Device{};
    bool DeviceLost{};
    Queue* GraphicsQueue{};
    CmdPool* CommandPool{};
    Cmd* Command{};
    Fence* CommandFence{};
#ifdef PG_ORIGIN_ASSET_OBSERVATION
    std::optional<SceneId> FirstPrepared;
#endif
    Semaphore* ImageAvailable{};
    SwapChain* Chain{};
#if PG_PLATFORM_LINUX
    WaylandSurface Wayland;
    bool RebuildAfterPresent{};
#endif
    std::vector<Semaphore*> ReadyToPresent;
    std::uint32_t Image{};
    Shader* TriangleShader{};
    Shader* TransformShader{};
    Pipeline* TransformPipeline{};
    Buffer* TransformBuffer{};
    DescriptorSet* TransformDescriptors{};
    bool TransformDirectoryAvailable{};
    Buffer* TriangleBuffer{};
    Buffer* QuadVertices{};
    Buffer* QuadIndices{};
    // 加载器拥有此信号量。首次图形提交等待上传写入可见。
    Semaphore* QuadUploadReady{};
    Pipeline* TrianglePipeline{};
    bool ShaderDirectoryAvailable{};
    std::string ProjectName;
    std::optional<std::vector<std::string>> ShaderFiles;
    bool RootSignatureReady{};
    bool ResourceLoaderReady{};
};

Status ForgeBackend::OpenRuntime(RendererOpenDesc desc) noexcept
{
#if PG_PLATFORM_ANDROID
    if (desc.Activity == nullptr)
    {
        return Failure(RendererStage::kOpen, RendererError::kInvalidState);
    }
#endif
    // 工具模式不挂载 RD_LOG，沿用 Forge 工具的无文件内存诊断。
    if (!initMemAlloc(nullptr))
    {
        return Failure(RendererStage::kOpen);
    }
    Runtime = RuntimeState::kMemory;

    FileSystemInitDesc files{.pAppName = kAppName, .pPlatformData = desc.Activity, .mIsTool = desc.Activity == nullptr};
    if (!initFileSystem(&files))
    {
        return Failure(RendererStage::kOpen);
    }
    Runtime = RuntimeState::kFileSystem;

    // Forge 的头经外部配置加载，include-cleaner 无法归属日志声明。
    initLog(nullptr, DEFAULT_LOG_LEVEL); // NOLINT(misc-include-cleaner)
    Runtime = RuntimeState::kLog;

    AssetRoot = std::move(desc.AssetRoot);
    if (AssetRoot.size() + 1U >= FS_MAX_PATH)
    {
        return Failure(RendererStage::kOpen);
    }
#if !PG_PLATFORM_ANDROID
    if (!AssetRoot.empty())
    {
        const auto directory = AssetRoot + "/";
        fsSetPathForResourceDir(pSystemFileIO, RD_MESHES, directory.c_str());
        fsSetPathForResourceDir(pSystemFileIO, RD_TEXTURES, directory.c_str());
    }
#endif
    ProjectName = std::move(desc.ProjectName);
    ShaderFiles = std::move(desc.ShaderFiles);
#if !PG_PLATFORM_ANDROID
    std::array<char, FS_MAX_PATH> directory{};
    if (!ForgeResourceDirectory(directory))
    {
        return Failure(RendererStage::kOpen);
    }
    fsSetPathForResourceDir(pSystemFileIO, RD_OTHER_FILES, directory.data());
    fsSetPathForResourceDir(pSystemFileIO, RD_GPU_CONFIG, directory.data());
    std::string_view shaderDirectory = "CompiledShaders/";
    if (!desc.ShaderRoot.empty())
    {
        desc.ShaderRoot += '/';
        shaderDirectory = desc.ShaderRoot;
        directory.front() = '\0';
    }
    const auto shaderOffset = std::string_view{directory.data()}.size();
    const auto shaderRelativeBytes = std::string_view{getShaderPlatformName()}.size() + 1 + kLongestShaderFile.size() +
                                     std::string_view{kShaderSuffix}.size() + 1;
    if (shaderOffset + shaderDirectory.size() <= directory.size() - shaderRelativeBytes)
    {
        shaderDirectory.copy(&directory.at(shaderOffset), shaderDirectory.size());
        directory.at(shaderOffset + shaderDirectory.size()) = '\0';
        fsSetPathForResourceDir(pSystemFileIO, RD_SHADER_BINARIES, directory.data());
        ShaderDirectoryAvailable = true;
        SceneDirectoryAvailable = shaderOffset + shaderDirectory.size() + shaderRelativeBytes -
                                      kLongestShaderFile.size() + std::string_view{"TVBFullscreen.vert"}.size() <=
                                  directory.size();
        TransformDirectoryAvailable = shaderOffset + shaderDirectory.size() + shaderRelativeBytes -
                                          kLongestShaderFile.size() + std::string_view{kTransformShaderFile}.size() <=
                                      directory.size();
    }
#else
    TransformDirectoryAvailable = true;
    SceneDirectoryAvailable = true;
    // Android 的打包应用由 Forge PathStatement 挂载 APK 内的资源目录。
    ShaderDirectoryAvailable = true;
#endif

    FileStream stream{.pIO = nullptr, .mMode = FM_READ, .mUser = {}};
    if (!fsOpenStreamFromPath(RD_OTHER_FILES, kGpuDataFile, FM_READ, &stream))
    {
        return Failure(RendererStage::kOpen);
    }
    fsCloseStream(&stream);
    if (!fsOpenStreamFromPath(RD_GPU_CONFIG, kGpuConfigFile, FM_READ, &stream))
    {
        return Failure(RendererStage::kOpen);
    }
    fsCloseStream(&stream);
    initGPUConfiguration(nullptr);
    Runtime = RuntimeState::kGpuConfig;
#if PG_PLATFORM_ANDROID
    gWindow.handle.activity = desc.Activity;
#endif
    return {};
}

Status ForgeBackend::Open(RendererOpenDesc desc) noexcept
{
    if (const auto started = OpenRuntime(desc); !started)
    {
        return started;
    }

#if defined(DIRECT3D12) || defined(METAL) || (defined(VULKAN) && !PG_PLATFORM_ANDROID)
    // v1.63 的 initRenderer 假设具备可用 Context，先通过公开接口检查。
    const RendererContextDesc context{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    initRendererContext(kAppName, &context, &Context);
#if PG_PLATFORM_LINUX
    KeepNvidiaTlsResident();
#endif
    if (Context == nullptr || Context->mGpuCount == 0)
    {
        return Failure(RendererStage::kOpen, RendererError::kNoDevice);
    }
    RendererDesc settings{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    settings.pContext = Context;
#ifdef DIRECT3D12
    // 显式 Context 使 Forge 按索引选择设备，仍采用 Forge 的 GPU 配置和驱动筛选。
    settings.mGpuIndex = util_select_best_gpu(std::data(Context->mGpus), Context->mGpuCount);
    if (settings.mGpuIndex >= Context->mGpuCount)
    {
        return Failure(RendererStage::kOpen, RendererError::kNoDevice);
    }
    auto& candidate = Context->mGpus[settings.mGpuIndex]; // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index)
    if (!util_check_is_gpu_supported(&candidate) || !checkDriverRejectionSettings(&candidate))
    {
        return Failure(RendererStage::kOpen, RendererError::kNoDevice);
    }
    if (candidate.mGpuVendorPreset.mPresetLevel < GPU_PRESET_VERYLOW)
    {
        return Failure(RendererStage::kOpen, RendererError::kNoDevice);
    }
#elifdef VULKAN
    const auto selected = SelectWaylandGpu(*Context, desc.PresentationSurface);
    if (!selected)
    {
        return Failure(RendererStage::kOpen, RendererError::kNoDevice);
    }
    settings.mGpuIndex = *selected;
#endif
#else
    // 与 Forge 样例一致，零初始化的描述符采用后端默认设置。
    const RendererDesc settings{}; // NOLINT(bugprone-invalid-enum-default-initialization)
#endif
    initRenderer(kAppName, &settings, &Device);
    if (Device == nullptr)
    {
        return Failure(RendererStage::kOpen, RendererError::kNoDevice);
    }
#if defined(DIRECT3D12) && defined(_WINDOWS) && defined(ENABLE_GRAPHICS_VALIDATION)
    // 显式 Context 跳过 Forge 对多 GPU 的 Present 调试层误报过滤设置。
    Device->mDx.mSuppressMismatchingCommandListDuringPresent =
        Device->mDx.pDebugValidation != nullptr && Context->mGpuCount >= 2;
#endif
    setupGPUConfigurationPlatformParameters(Device, settings.pExtendedSettings);
    if (desc.RequireSceneShaders && !SceneShadersAvailable())
    {
        return Failure(RendererStage::kOpen, RendererError::kShaderUnavailable);
    }
    if (const auto commands = OpenCommands(); !commands)
    {
        return commands;
    }
    OpenLoader();
    const auto defaults = SceneResources.CreateDefaults(*Device, GraphicsQueue);
    if (!defaults && GetRendererCause(defaults.error()) == RendererError::kDeviceLost)
    {
        DeviceLost = true;
        return defaults;
    }
    if (const auto health = CheckDevice(RendererStage::kOpen); !health)
    {
        return health;
    }
    return defaults && desc.Quad != nullptr ? OpenIndexedMesh(*desc.Quad) : defaults;
}

Status ForgeBackend::OpenCommands() noexcept
{
    QueueDesc queue{};
    queue.mType = QUEUE_TYPE_GRAPHICS;
    initQueue(Device, &queue, &GraphicsQueue);
    if (GraphicsQueue == nullptr)
    {
        return Failure(RendererStage::kOpen);
    }
#ifdef METAL
    if (GraphicsQueue->pCommandQueue == nil)
    {
        return Failure(RendererStage::kOpen);
    }
#endif

    CmdPoolDesc pool{};
    pool.pQueue = GraphicsQueue;
    initCmdPool(Device, &pool, &CommandPool);
    if (CommandPool == nullptr)
    {
        return Failure(RendererStage::kOpen);
    }

    CmdDesc command{};
    command.pPool = CommandPool;
    initCmd(Device, &command, &Command);
    initFence(Device, &CommandFence);
    return Command != nullptr && CommandFence != nullptr ? Status{} : Failure(RendererStage::kOpen);
}

Status ForgeBackend::Attach(NativeSurface surface, PixelSize size) noexcept
{
    if (const auto health = CheckDevice(RendererStage::kAttach); !health)
    {
        return health;
    }
    const auto window = ForgeWindow(surface, size);
#if PG_PLATFORM_LINUX
    if (window.type != WINDOW_HANDLE_TYPE_WAYLAND)
#else
    if (window.window == decltype(window.window){})
#endif
    {
        return Failure(RendererStage::kAttach, RendererError::kInvalidSurface);
    }

#if PG_PLATFORM_LINUX
    // Attach 可以接收与 Open 不同的窗口；进入 Forge 的交换链路径前检查实际 Surface。
    if (!CanPresentToWayland(Context->mVk.pInstance, Device->pGpu->mVk.pGpu,
                             std::get<WaylandSurface>(surface.Handle())))
    {
        return Failure(RendererStage::kAttach, RendererError::kPresentationUnavailable);
    }
#endif

    SwapChainDesc desc{};
    desc.mWindowHandle = window;
    desc.ppPresentQueues = &GraphicsQueue;
    desc.mPresentQueueCount = 1;
    desc.mImageCount = getRecommendedSwapchainImageCount(Device, &window);
    desc.mWidth = size.Width;
    desc.mHeight = size.Height;
    desc.mEnableVsync = true;
    desc.mColorSpace = COLOR_SPACE_SDR_SRGB;
    desc.mColorFormat = getSupportedSwapchainFormat(Device, &desc, desc.mColorSpace);
    if (desc.mImageCount == 0 || desc.mImageCount > std::numeric_limits<std::uint8_t>::max() ||
        desc.mColorFormat == TinyImageFormat_UNDEFINED)
    {
        return Failure(RendererStage::kAttach);
    }
    addSwapChain(Device, &desc, &Chain);
    if (const auto health = CheckDevice(RendererStage::kAttach); !health)
    {
        return health;
    }
    if (Chain == nullptr || Chain->mImageCount == 0 || Chain->ppRenderTargets == nullptr)
    {
        return Failure(RendererStage::kAttach);
    }

    initSemaphore(Device, &ImageAvailable);
    if (ImageAvailable == nullptr)
    {
        return Failure(RendererStage::kAttach);
    }
    // 用后续取到同一图像作为其呈现信号量可复用的依据。
    ReadyToPresent.resize(Chain->mImageCount);
    for (auto& ready : ReadyToPresent)
    {
        initSemaphore(Device, &ready);
        if (ready == nullptr)
        {
            return Failure(RendererStage::kAttach);
        }
    }
#if PG_PLATFORM_LINUX
    Wayland = std::get<WaylandSurface>(surface.Handle());
#endif
    return {};
}

Status ForgeBackend::CheckDevice(RendererStage stage) noexcept
{
#ifdef DIRECT3D12
    if (Device == nullptr || Device->mDx.pDevice == nullptr)
    {
        return {};
    }
    const auto removed = Device->mDx.pDevice->GetDeviceRemovedReason();
    if (FAILED(removed))
    {
        DeviceLost = true;
        return std::unexpected(MakeRendererError(stage, RendererError::kDeviceLost,
                                                 NativeErrorCode{.Source = kHResultSource, .Value = removed}));
    }
#elifdef VULKAN
    // Forge 的 FenceStatus 合并了所有非成功结果，原生查询可保留 VK_ERROR_DEVICE_LOST。
    if (CommandFence != nullptr)
    {
        const auto status = vkGetFenceStatus(Device->mVk.pDevice, CommandFence->mVk.pFence);
        if (status == VK_ERROR_DEVICE_LOST)
        {
            DeviceLost = true;
            return std::unexpected(MakeRendererError(stage, RendererError::kDeviceLost,
                                                     NativeErrorCode{.Source = kVkResultSource, .Value = status}));
        }
    }
#else
    // Forge 的设备与 Fence 查询不含 Metal 命令缓冲区的错误。
    static_cast<void>(stage);
#endif
    return {};
}

Status ForgeBackend::WaitForCommandFence(RendererStage stage) noexcept
{
#if PG_PLATFORM_LINUX
    const auto waited = WaitForVulkanCommandFence(stage, Device->mVk.pDevice, CommandFence->mVk.pFence,
                                                  vkGetFenceStatus, vkWaitForFences);
    if (!waited && GetRendererCause(waited.error()) == RendererError::kDeviceLost)
    {
        DeviceLost = true;
    }
    if (!waited)
    {
        return waited;
    }
#else
    FenceStatus fenceStatus = FENCE_STATUS_INCOMPLETE;
    getFenceStatus(Device, CommandFence, &fenceStatus);
    if (fenceStatus == FENCE_STATUS_INCOMPLETE)
    {
        waitForFences(Device, 1, &CommandFence);
    }
#endif
    if (const auto health = CheckDevice(stage); !health)
    {
        return health;
    }
    GraphicsCompleted();
    return {};
}

Result<AcquireResult> ForgeBackend::Acquire() noexcept
{
    if (const auto health = CheckDevice(RendererStage::kAcquire); !health)
    {
        return std::unexpected(health.error());
    }
    // 单个命令池及取图信号量在上一帧 GPU 提交完成后才能复用。
    if (const auto waited = WaitForCommandFence(RendererStage::kAcquire); !waited)
    {
        return std::unexpected(waited.error());
    }
    if (const auto health = CheckDevice(RendererStage::kAcquire); !health)
    {
        return std::unexpected(health.error());
    }
    // 此处上一批命令已完成，读回后才能在下一批命令中重置查询。
    ScenePipeline.ReadTiming(*Device, *GraphicsQueue);
    if (IsDetachRequested())
    {
        return AcquireResult::kReattach;
    }
#if PG_PLATFORM_LINUX
    if (RebuildAfterPresent)
    {
        LOGF(LogLevel::eINFO, "Vulkan reattach after VK_SUBOPTIMAL_KHR");
        return AcquireResult::kReattach;
    }
    // 同一业务帧可能多次请求呈现。取图前拒绝重复请求，不能在提交后丢弃已取得的图像。
    if (Wayland.WaitingForFrame())
    {
        return AcquireResult::kSkipped;
    }
#endif

    // Forge 用索引表达可观察的取图结果。
    Image = Chain->mImageCount;
    acquireNextImage(Device, Chain, ImageAvailable, nullptr, &Image);
    if (const auto health = CheckDevice(RendererStage::kAcquire); !health)
    {
        return std::unexpected(health.error());
    }
#ifdef VULKAN
    if (Image == std::numeric_limits<std::uint32_t>::max())
    {
        return AcquireResult::kReattach;
    }
#endif
    if (Image >= Chain->mImageCount)
    {
        return Failure(RendererStage::kAcquire);
    }
#if PG_PLATFORM_MACOS
    // Forge 即使没有 drawable 也会推进交换链索引。
    if (!ForgeOverlay::HasMetalDrawable(*Chain))
    {
        return AcquireResult::kSkipped;
    }
#elifdef METAL
    // Metal 公布的索引仍可能关联一次未取得 drawable 的调用。
    if (Chain->mMTKDrawable == nil)
    {
        return AcquireResult::kSkipped;
    }
#endif
    return AcquireResult::kReady;
}

bool ForgeBackend::ShaderBinaryAvailable(const char* name, std::uint64_t variant,
                                         bool directoryAvailable) const noexcept
{
    std::array<char, FS_MAX_PATH> path{};
    constexpr auto kMaxPathLength = FS_MAX_PATH - 1;
    const auto bytes =
        std::format_to_n(path.begin(), kMaxPathLength, "{}/{}{}", getShaderPlatformName(), name, kShaderSuffix).size;
    FileStream stream{.pIO = nullptr, .mMode = FM_READ, .mUser = {}};
    if (directoryAvailable && bytes <= kMaxPathLength &&
        (!ShaderFiles || std::ranges::find(*ShaderFiles, std::string_view{path.data()}) != ShaderFiles->end()) &&
        fsOpenStreamFromPath(RD_SHADER_BINARIES, path.data(), FM_READ, &stream))
    {
        const bool valid = ValidateShaderContainer(stream, variant);
        if (fsCloseStream(&stream) && valid)
        {
            return true;
        }
    }
    if (!ProjectName.empty())
    {
        std::println(stderr, "Project {}: shader unavailable: CompiledShaders/{}/{}{}", ProjectName,
                     getShaderPlatformName(), name, kShaderSuffix);
    }
    return false;
}

bool ForgeBackend::SceneShadersAvailable() const noexcept
{
    constexpr std::span<const char* const> kFiles{kSceneShaders};
#ifdef DIRECT3D12
    const auto stages = kFiles;
#else
    const auto stages = kFiles.first(kFiles.size() - 2);
#endif
#ifdef VULKAN
    const std::uint64_t variant = Device->pGpu->mDescriptorIndexingExtension;
#else
    const std::uint64_t variant = 0;
#endif
    return std::ranges::all_of(stages, [&](const auto* name)
                               { return ShaderBinaryAvailable(name, variant, SceneDirectoryAvailable); });
}

Status ForgeBackend::OpenGraphicsRootSignature() noexcept
{
#ifdef DIRECT3D12
    if (Device->mDx.pGraphicsRootSignature == nullptr)
    {
        const RootSignatureDesc root{.pGraphicsFileName = kGraphicsRootFile, .pComputeFileName = nullptr};
        initRootSignature(Device, &root);
        RootSignatureReady =
            Device->mDx.pGraphicsRootSignature != nullptr || Device->mDx.pComputeRootSignature != nullptr;
        if (Device->mDx.pGraphicsRootSignature == nullptr)
        {
            return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
        }
    }
#else
    if (!RootSignatureReady)
    {
#if PG_PLATFORM_LINUX
        const RootSignatureDesc root{
            .pGraphicsFileName = nullptr,
            .pComputeFileName = nullptr,
            .pStaticSamplers = gStaticSamplerLayout.pStaticSamplers,
            .mStaticSamplerCount = gStaticSamplerLayout.mStaticSamplerCount,
        };
#else
        const RootSignatureDesc root{};
#endif
        initRootSignature(Device, &root);
#ifdef VULKAN
        RootSignatureReady = Device->mVk.pEmptyStaticSamplerDescriptorSet != nullptr;
#else
        RootSignatureReady = true;
#endif
        if (!RootSignatureReady)
        {
            return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
        }
    }
#endif
    return {};
}

Status ForgeBackend::OpenGeometryShader(bool transformed) noexcept
{
    std::uint64_t variant = 0;
#ifdef VULKAN
    variant = Device->pGpu->mDescriptorIndexingExtension;
#endif
    const auto* vertexFile = transformed ? kTransformShaderFile : kVertexShaderFile;
    if (!ShaderBinaryAvailable(vertexFile, variant,
                               transformed ? TransformDirectoryAvailable : ShaderDirectoryAvailable) ||
        !ShaderBinaryAvailable(kFragmentShaderFile, variant, ShaderDirectoryAvailable)
#ifdef DIRECT3D12
        || !ShaderBinaryAvailable(kGraphicsRootFile, variant, ShaderDirectoryAvailable)
#endif
    )
    {
        return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
    }

    if (const auto root = OpenGraphicsRootSignature(); !root)
    {
        return root;
    }

    ShaderLoadDesc shader{};
    shader.mVert.pFileName = vertexFile;
    shader.mFrag.pFileName = kFragmentShaderFile;
    auto& program = transformed ? TransformShader : TriangleShader;
    addShader(Device, &shader, &program);
    if (program == nullptr)
    {
        return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
    }

    return {};
}

void ForgeBackend::OpenLoader() noexcept
{
    if (ResourceLoaderReady)
    {
        return;
    }
    constexpr std::uint64_t kStagingBytes = 4096;
    ResourceLoaderDesc loader{.mBufferSize = kStagingBytes, .mBufferCount = 1, .mSingleThreaded = true};
    initResourceLoaderInterface(Device, &loader);
    ResourceLoaderReady = true;
}

Result<ResourceCommit> ForgeBackend::CheckUpload(Result<ResourceCommit> candidate) noexcept
{
    if (!candidate && GetRendererCause(candidate.error()) == RendererError::kDeviceLost)
    {
        DeviceLost = true;
        return candidate;
    }
    if (const auto health = CheckDevice(RendererStage::kScene); !health)
    {
        return std::unexpected(health.error());
    }
    return candidate;
}

Result<ResourceCommit> ForgeBackend::UploadMesh(MeshId id, const MeshInput& input, SceneMeshLayout layout) noexcept
{
    if (const auto health = CheckDevice(RendererStage::kScene); !health)
    {
        return std::unexpected(health.error());
    }
    OpenLoader();
    auto loaded = CheckUpload(SceneResources.PrepareMesh(id, input, std::move(layout), UploadContext()));
#ifdef PG_ORIGIN_ASSET_OBSERVATION
    if (loaded)
    {
        std::println("origin mesh device={} scene={}.{} id={}.{}", Transfers().Generation(), id.Scene.Key.Index,
                     id.Scene.Key.Generation, id.Key.Index, id.Key.Generation);
    }
#endif
    return loaded;
}

Result<ResourceCommit> ForgeBackend::UploadTexture(TextureId id, const TextureInput& input) noexcept
{
    if (const auto health = CheckDevice(RendererStage::kScene); !health)
    {
        return std::unexpected(health.error());
    }
    OpenLoader();
    auto loaded = CheckUpload(SceneResources.PrepareTexture(id, input, UploadContext()));
#ifdef PG_ORIGIN_ASSET_OBSERVATION
    if (loaded)
    {
        std::println("origin texture device={} scene={}.{} id={}.{} red={}", Transfers().Generation(),
                     id.Scene.Key.Index, id.Scene.Key.Generation, id.Key.Index, id.Key.Generation,
                     std::to_integer<unsigned>(input.Pixels.front()));
        std::error_code error;
        if (std::filesystem::is_regular_file("advance-rejected", error) &&
            !std::filesystem::exists("draw-rejected", error) && !error)
        {
            // 在第二个不同场景实际上传成功、候选尚未发布时拒收，首场景必须一同撤销。
            if (FirstPrepared && *FirstPrepared != id.Scene)
            {
                std::println("origin reject second scene");
                return Failure(RendererStage::kScene, RendererError::kAssetUploadFailed);
            }
            FirstPrepared = id.Scene;
        }
    }
#endif
    return loaded;
}

Status ForgeBackend::LoadMeshResource(MeshId id, std::string_view member, std::string_view& failureDetail) noexcept
{
    if (const auto health = CheckDevice(RendererStage::kScene); !health)
    {
        return health;
    }
    if (AssetRoot.empty() || AssetRoot.size() + member.size() + 2 > FS_MAX_PATH)
    {
        failureDetail = "invalid resource path";
        return Failure(RendererStage::kScene, RendererError::kInvalidAsset);
    }
    OpenLoader();
    auto loaded = CheckUpload(SceneResources.LoadMesh(id, member, UploadContext()));
    return loaded.transform(
        [&](const ResourceCommit& candidate)
        {
            candidate->Commit();
            LOGF(LogLevel::eINFO, "Scene mesh uploaded: scene=%llu member=%.*s",
                 static_cast<unsigned long long>(id.Scene.Key.Generation), static_cast<int>(member.size()),
                 member.data());
        });
}

Status ForgeBackend::LoadTextureResource(TextureId id, std::string_view member,
                                         std::string_view& failureDetail) noexcept
{
    if (const auto health = CheckDevice(RendererStage::kScene); !health)
    {
        return health;
    }
    if (AssetRoot.empty() || AssetRoot.size() + member.size() + 2 > FS_MAX_PATH)
    {
        failureDetail = "invalid resource path";
        return Failure(RendererStage::kScene, RendererError::kInvalidAsset);
    }
    OpenLoader();
    return CheckUpload(SceneResources.LoadTexture(id, member, UploadContext()))
        .transform([](const ResourceCommit& candidate) { candidate->Commit(); });
}

Status ForgeBackend::OpenIndexedMesh(const IndexedQuad& quad) noexcept
{
    OpenLoader();
    std::array<GpuTriangleVertex, 4> vertices{};
    std::ranges::transform(quad.Vertices, vertices.begin(), PackVertex);
    const bool unified = getUmaFlags() != UMA_SUPPORT_NONE;
    BufferLoadDesc vertex{};
    vertex.ppBuffer = &QuadVertices;
    vertex.mDesc.mSize = sizeof(vertices);
    vertex.mDesc.mDescriptors = DESCRIPTOR_TYPE_VERTEX_BUFFER;
    vertex.mDesc.mStartState = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    vertex.mDesc.mMemoryUsage = unified ? RESOURCE_MEMORY_USAGE_CPU_TO_GPU : RESOURCE_MEMORY_USAGE_GPU_ONLY;
#ifdef VULKAN
    if (unified)
    {
        vertex.mDesc.mFlags = BUFFER_CREATION_FLAG_HOST_COHERENT;
    }
#endif
    vertex.mDesc.pName = "Indexed quad vertices";
    addResource(&vertex, nullptr);
    if (!HasNativeBuffer(QuadVertices))
    {
        return Failure(RendererStage::kOpen);
    }
    BufferLoadDesc index = vertex;
    index.ppBuffer = &QuadIndices;
    index.mDesc.mSize = sizeof(quad.Indices);
    index.mDesc.mDescriptors = DESCRIPTOR_TYPE_INDEX_BUFFER;
    index.mDesc.mStartState = RESOURCE_STATE_INDEX_BUFFER;
    index.mDesc.pName = "Indexed quad indices";
    addResource(&index, nullptr);
    if (!HasNativeBuffer(QuadIndices))
    {
        return Failure(RendererStage::kOpen);
    }

    // 两块资源就绪后再写入。Forge 的更新路径使用图形队列，避免独立传输队列族的所有权转移。
    const auto upload = [](Buffer* buffer, const auto& data, ResourceState state)
    {
        BufferUpdateDesc update{};
        update.pBuffer = buffer;
        update.mSize = sizeof(data);
        update.mCurrentState = state;
        beginUpdateResource(&update);
        if (update.pMappedData == nullptr)
        {
            return false;
        }
        std::memcpy(update.pMappedData, data.data(), sizeof(data));
        endUpdateResource(&update);
        return true;
    };
    const bool verticesWritten = upload(QuadVertices, vertices, RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    const bool indicesWritten = verticesWritten && upload(QuadIndices, quad.Indices, RESOURCE_STATE_INDEX_BUFFER);
    if (!unified && verticesWritten)
    {
        FlushResourceUpdateDesc flush{};
        flushResourceUpdates(&flush);
        waitForFences(Device, 1, &flush.pOutFence);
        QuadUploadReady = flush.pOutSubmittedSemaphore;
    }
    return indicesWritten ? Status{} : Failure(RendererStage::kOpen);
}

Status ForgeBackend::OpenTriangleBuffer() noexcept
{
    OpenLoader();
    BufferLoadDesc vertexBuffer{};
    vertexBuffer.ppBuffer = &TriangleBuffer;
    vertexBuffer.mDesc.mSize = sizeof(GpuTriangleVertex) * kTriangleVertexCount;
    vertexBuffer.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    vertexBuffer.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
#ifdef VULKAN
    vertexBuffer.mDesc.mFlags |= BUFFER_CREATION_FLAG_HOST_COHERENT;
#endif
    vertexBuffer.mDesc.mStartState = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    vertexBuffer.mDesc.mDescriptors = DESCRIPTOR_TYPE_VERTEX_BUFFER;
    vertexBuffer.mDesc.pName = "Triangle vertices";
    addResource(&vertexBuffer, nullptr);
    return TriangleBuffer != nullptr && TriangleBuffer->pCpuMappedAddress != nullptr ? Status{}
                                                                                     : Failure(RendererStage::kSubmit);
}

Status ForgeBackend::OpenTransformBuffer() noexcept
{
    BufferLoadDesc uniform{};
    uniform.ppBuffer = &TransformBuffer;
    uniform.mDesc.mSize = sizeof(MeshTransform);
    uniform.mDesc.mDescriptors = DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uniform.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    uniform.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
#ifdef VULKAN
    uniform.mDesc.mFlags |= BUFFER_CREATION_FLAG_HOST_COHERENT;
#endif
    uniform.mDesc.mStartState = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    uniform.mDesc.pName = "Mesh transform";
    addResource(&uniform, nullptr);
    if (!HasNativeBuffer(TransformBuffer) || TransformBuffer->pCpuMappedAddress == nullptr)
    {
        return Failure(RendererStage::kSubmit);
    }
    // defaults.h 依后端提供 SRT 宏，描述符的资源种类决定 Forge union 成员。
    // NOLINTNEXTLINE(misc-include-cleaner)
    const DescriptorSetDesc desc = SRT_SET_DESC(MeshTransformSrt, PerFrame, 1, 0);
    addDescriptorSet(Device, &desc, &TransformDescriptors);
    if (TransformDescriptors == nullptr)
    {
        return Failure(RendererStage::kSubmit);
    }
    DescriptorData binding{};
    // NOLINTNEXTLINE(misc-include-cleaner)
    binding.mIndex = SRT_RES_IDX(MeshTransformSrt, PerFrame, gMeshTransform);
    binding.ppBuffers = &TransformBuffer; // NOLINT(cppcoreguidelines-pro-type-union-access)
    updateDescriptorSet(Device, 0, TransformDescriptors, 1, &binding);
    return {};
}

Status ForgeBackend::PrepareGeometry(FrameDraw draw) noexcept
{
#if PG_PLATFORM_LINUX
    if (RebuildAfterPresent)
    {
        return {};
    }
#endif
    if (draw.Overlay != nullptr)
    {
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
        // 交换链的所有图像格式及尺寸相同，资源准备可在取图之前完成。
        const auto* target = *Chain->ppRenderTargets;
        if (target == nullptr)
        {
            return Failure(RendererStage::kSubmit);
        }
        OpenLoader();
        if (!draw.Overlay->Ranges.empty() && !Overlay.HasPipeline())
        {
            if (!ShaderBinaryAvailable("Overlay.vert", 0, ShaderDirectoryAvailable) ||
                !ShaderBinaryAvailable("Overlay.frag", 0, ShaderDirectoryAvailable))
            {
                return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
            }
#ifdef DIRECT3D12
            if (!ShaderBinaryAvailable(kGraphicsRootFile, 0, ShaderDirectoryAvailable))
            {
                return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
            }
#endif
            // Vulkan 的 Overlay 管线也会绑定 set 0 的空静态采样器描述符集。
            if (const auto root = OpenGraphicsRootSignature(); !root)
            {
                return root;
            }
            if (const auto opened = Overlay.OpenPipeline(*Device, *target); !opened)
            {
                return opened;
            }
        }
        if (const auto prepared = Overlay.Prepare(*Device, *target, *draw.Overlay); !prepared)
        {
            return prepared;
        }
#else
        return Failure(RendererStage::kSubmit, RendererError::kPresentationUnavailable);
#endif
    }
    if (draw.Scene != nullptr)
    {
        if (draw.Scene->Records.empty())
        {
            return {};
        }
        OpenLoader();
        if (!SceneShadersReady)
        {
            if (!SceneShadersAvailable())
            {
                return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
            }
#ifdef DIRECT3D12
            if (Device->mDx.pGraphicsRootSignature == nullptr || Device->mDx.pComputeRootSignature == nullptr)
            {
                const RootSignatureDesc root{
                    .pGraphicsFileName = Device->mDx.pGraphicsRootSignature == nullptr ? kGraphicsRootFile : nullptr,
                    .pComputeFileName = Device->mDx.pComputeRootSignature == nullptr ? "compute.rootsig" : nullptr,
                };
                initRootSignature(Device, &root);
                RootSignatureReady =
                    Device->mDx.pGraphicsRootSignature != nullptr || Device->mDx.pComputeRootSignature != nullptr;
            }
            if (Device->mDx.pGraphicsRootSignature == nullptr || Device->mDx.pComputeRootSignature == nullptr)
            {
                return Failure(RendererStage::kSubmit, RendererError::kShaderUnavailable);
            }
#else
            if (const auto root = OpenGraphicsRootSignature(); !root)
            {
                return root;
            }
#endif
            SceneShadersReady = true;
        }
        if (const auto recorded = SceneResources.Record(*draw.Scene, *draw.Commands); !recorded)
        {
            return recorded;
        }
        return ScenePipeline.Prepare(*Device, **Chain->ppRenderTargets, *draw.Scene, SceneResources);
    }
    if (!draw.Indexed && draw.Triangle == nullptr)
    {
        return {};
    }
    if (!draw.Indexed && TriangleBuffer == nullptr)
    {
        if (const auto status = OpenTriangleBuffer(); !status)
        {
            return status;
        }
    }
    const bool transformed = draw.Transform != nullptr;
    auto& selectedPipeline = transformed ? TransformPipeline : TrianglePipeline;
    auto& program = transformed ? TransformShader : TriangleShader;
    if (selectedPipeline != nullptr)
    {
        return {};
    }
    // 交换链图像采用同一颜色格式与采样配置，创建 Pipeline 无须提前取图。
    const auto* target = *Chain->ppRenderTargets;
    if (target == nullptr)
    {
        return Failure(RendererStage::kSubmit);
    }
    if (program == nullptr)
    {
        if (const auto opened = OpenGeometryShader(transformed); !opened)
        {
            return opened;
        }
    }
    if (transformed && TransformBuffer == nullptr)
    {
        if (const auto resources = OpenTransformBuffer(); !resources)
        {
            return resources;
        }
    }
    VertexLayout vertexLayout{};
    vertexLayout.mBindingCount = 1;
    vertexLayout.mBindings[0].mStride = kTriangleVertexStride;
    vertexLayout.mAttribCount = 2;
    auto& position = vertexLayout.mAttribs[0];
    position.mSemantic = SEMANTIC_POSITION;
    position.mFormat = TinyImageFormat_R32G32_SFLOAT;
    position.mOffset = offsetof(GpuTriangleVertex, Position);
    auto& color = vertexLayout.mAttribs[1];
    color.mSemantic = SEMANTIC_COLOR;
    color.mFormat = TinyImageFormat_R32G32B32A32_SFLOAT;
    color.mLocation = 1;
    color.mOffset = offsetof(GpuTriangleVertex, Color);

    RasterizerStateDesc rasterizer{};
    rasterizer.mCullMode = CULL_MODE_NONE;
    rasterizer.mScissor = true;
    auto format = target->mFormat;
    // Forge 没有零值 SampleCount，提交前使用颜色附件的采样数。
    GraphicsPipelineDesc graphics{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    graphics.pShaderProgram = program;
    graphics.pVertexLayout = &vertexLayout;
    graphics.pRasterizerState = &rasterizer;
    graphics.pColorFormats = &format;
    graphics.mRenderTargetCount = 1;
    graphics.mSampleCount = target->mSampleCount;
    graphics.mSampleQuality = target->mSampleQuality;
    graphics.mDepthStencilFormat = TinyImageFormat_UNDEFINED;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
#ifdef VULKAN
    // Vulkan 通过 defaults.h 选择相应的 SRT 布局定义。
    // NOLINTNEXTLINE(misc-include-cleaner)
    const auto* perFrameLayout = SRT_LAYOUT_DESC(MeshTransformSrt, PerFrame);
    std::array layouts{&gStaticSamplerLayout, perFrameLayout};
#endif
    const PipelineDesc pipeline{
        .mGraphicsDesc = graphics,
        .pCache = nullptr,
        .pPipelineExtensions = nullptr,
        .pName = transformed ? "Mesh transform" : "Triangle",
        .mType = PIPELINE_TYPE_GRAPHICS,
        .mExtensionCount = 0,
#ifdef VULKAN
        .pLayouts = transformed ? layouts.data() : nullptr,
        .mLayoutCount = transformed ? 2U : 0U,
#endif
    };
    addPipeline(Device, &pipeline, &selectedPipeline);
    // Forge 可能在原生创建失败后仍返回包装对象。会话关闭时由 RetireSurface 回收。
    if (selectedPipeline == nullptr
#ifdef DIRECT3D12
        // Forge 的 D3D12 图形 Pipeline 使用该 union 成员。
        || selectedPipeline->mDx.pPipelineState == nullptr // NOLINT(cppcoreguidelines-pro-type-union-access)
#elifdef VULKAN
        || selectedPipeline->mVk.pPipeline == VK_NULL_HANDLE
#endif
    )
    {
        return Failure(RendererStage::kSubmit);
    }
    return {};
}

void ForgeBackend::RecordGeometry(const RenderTarget& target, FrameDraw draw) noexcept
{
    cmdSetViewport(Command, 0, 0, static_cast<float>(target.mWidth), static_cast<float>(target.mHeight), 0, 1);
    cmdSetScissor(Command, 0, 0, target.mWidth, target.mHeight);
    cmdBindPipeline(Command, draw.Transform != nullptr ? TransformPipeline : TrianglePipeline);
    if (draw.Transform != nullptr)
    {
        cmdBindDescriptorSet(Command, 0, TransformDescriptors);
    }
    if (draw.Indexed)
    {
        cmdBindVertexBuffer(Command, 1, &QuadVertices, &kTriangleVertexStride, nullptr);
        cmdBindIndexBuffer(Command, QuadIndices, INDEX_TYPE_UINT16, 0);
        cmdDrawIndexed(Command, 6, 0, 0);
        return;
    }
    std::array<GpuTriangleVertex, kTriangleVertexCount> vertices{};
    std::ranges::transform(*draw.Triangle, vertices.begin(), PackVertex);
    // Acquire 已等待持有映射缓冲的上一帧命令 Fence。
    std::memcpy(TriangleBuffer->pCpuMappedAddress, vertices.data(), sizeof(vertices));
    cmdBindVertexBuffer(Command, 1, &TriangleBuffer, &kTriangleVertexStride, nullptr);
    cmdDraw(Command, kTriangleVertexCount, 0);
}

Status ForgeBackend::Submit(LinearColor color, FrameDraw draw) noexcept
{
    if (const auto health = CheckDevice(RendererStage::kSubmit); !health)
    {
        return health;
    }
    // Acquire 已按交换链公布的图像数校验索引。
    auto* const target = Chain->ppRenderTargets[Image]; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    if (target == nullptr)
    {
        return Failure(RendererStage::kSubmit);
    }
    if (draw.Transform != nullptr)
    {
        // Acquire 已等待上一次读取矩阵的命令 Fence。
        BufferUpdateDesc update{};
        update.pBuffer = TransformBuffer;
        beginUpdateResource(&update);
        if (update.pMappedData == nullptr)
        {
            return Failure(RendererStage::kSubmit);
        }
        std::memcpy(update.pMappedData, draw.Transform->Elements.data(), sizeof(draw.Transform->Elements));
        endUpdateResource(&update);
    }
    resetCmdPool(Device, CommandPool);
    beginCmd(Command);
#if PG_PLATFORM_MACOS
    if (Command->pCommandBuffer == nil)
    {
        ForgeOverlay::ReleaseMetalDrawable(*Chain);
        return Failure(RendererStage::kSubmit);
    }
    const auto abandon = [this, barriers = GraphicsQueue->mBarrierFlags] noexcept
    {
        endCmd(Command);
        Command->pCommandBuffer = nil;
        // 放弃的命令不会更新 Forge 的队列 fence。
        GraphicsQueue->mBarrierFlags = barriers;
        ForgeOverlay::ReleaseMetalDrawable(*Chain);
    };
#endif
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
    if (draw.Overlay != nullptr)
    {
        if (const auto uploaded = Overlay.RecordUploads(*Command); !uploaded)
        {
#if PG_PLATFORM_MACOS
            abandon();
#endif
            return uploaded;
        }
    }
#endif
    // 时间戳包住两道交换链屏障及绘制，查询读回命令与 Present 位于区间之后。
    ScenePipeline.BeginFrame(Command, *target, draw.Scene, color);
    RenderTargetBarrier barrier{};
    barrier.pRenderTarget = target;
#if PG_PLATFORM_LINUX
    // 两条绘制路径都会清空颜色附件。取图信号量同步后，可丢弃该图像此前的内容。
    barrier.mCurrentState = RESOURCE_STATE_UNDEFINED;
#else
    barrier.mCurrentState = RESOURCE_STATE_PRESENT;
#endif
    barrier.mNewState = RESOURCE_STATE_RENDER_TARGET;
    cmdResourceBarrier(Command, 0, nullptr, 0, nullptr, 1, &barrier);

    if (draw.Scene != nullptr && !draw.Scene->Records.empty())
    {
        ScenePipeline.Record(Command, target, color);
    }
    else
    {
        BindRenderTargetsDesc bind{};
        bind.mRenderTargetCount = 1;
        auto& attachment = bind.mRenderTargets[0];
        attachment.pRenderTarget = target;
        attachment.mLoadAction = LOAD_ACTION_CLEAR;
        attachment.mStoreAction = STORE_ACTION_STORE;
        attachment.mClearValue = {.r = color.R, .g = color.G, .b = color.B, .a = color.A};
        attachment.mOverrideClearValue = 1;
        cmdBindRenderTargets(Command, &bind);
        if (draw.Triangle != nullptr || draw.Indexed)
        {
            RecordGeometry(*target, draw);
        }
        cmdBindRenderTargets(Command, nullptr);
    }
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
    if (draw.Overlay != nullptr)
    {
        Overlay.RecordDraw(*Command, *target, *draw.Overlay);
#if PG_PLATFORM_MACOS
        if (Command->pRenderEncoder == nil)
        {
            abandon();
            return Failure(RendererStage::kSubmit);
        }
#endif
    }
#endif

    barrier.mCurrentState = RESOURCE_STATE_RENDER_TARGET;
    barrier.mNewState = RESOURCE_STATE_PRESENT;
    cmdResourceBarrier(Command, 0, nullptr, 0, nullptr, 1, &barrier);
    ScenePipeline.EndFrame(Command);
    endCmd(Command);

    std::array waits{ImageAvailable, QuadUploadReady};
    const QueueSubmitDesc submit{
        .ppCmds = &Command,
        .pSignalFence = CommandFence,
        .ppWaitSemaphores = waits.data(),
        .ppSignalSemaphores = &ReadyToPresent.at(Image),
        .mCmdCount = 1,
        .mWaitSemaphoreCount = QuadUploadReady != nullptr ? 2U : 1U,
        .mSignalSemaphoreCount = 1,
        .mSubmitDone = false,
    };
#if PG_PLATFORM_MACOS
    if (draw.Overlay != nullptr && Overlay.HasPendingAtlasChanges())
    {
        // Forge 提交后置空 Cmd 的强引用，保留本次图集所在的命令供呈现时检查。
        MetalAtlasCommand = Command->pCommandBuffer;
    }
#endif
    // 上传在返回前已等待上传信号量和图形队列空闲，只有绘制需要跨帧跟踪。
    if (GraphicsSerial == std::numeric_limits<std::uint64_t>::max())
    {
        return Failure(RendererStage::kSubmit, RendererError::kInvalidState);
    }
    queueSubmit(GraphicsQueue, &submit);
    PendingGraphics = QueueUse{.DeviceGeneration = Transfers().Generation(), .Queue = 0, .Value = ++GraphicsSerial};
    draw.Commands->Submitted(*PendingGraphics);
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX
    OverlaySubmitted = draw.Overlay != nullptr;
#endif
    QuadUploadReady = nullptr;
    return CheckDevice(RendererStage::kSubmit);
}

Result<PresentResult> ForgeBackend::PresentImage() noexcept
{
    if (const auto health = CheckDevice(RendererStage::kSubmit); !health)
    {
        return std::unexpected(health.error());
    }
#ifdef DIRECT3D12
    if (std::exchange(OverlaySubmitted, false))
    {
        // Forge 的 queuePresent 丢弃 HRESULT。直接复用其 Windows hook，以同一次调用决定图集能否发布。
        ID3D12InfoQueue* debugQueue{};
#if defined(_WINDOWS) && defined(ENABLE_GRAPHICS_VALIDATION)
        if (Device->mDx.mSuppressMismatchingCommandListDuringPresent)
        {
            debugQueue = Device->mDx.pDebugValidation;
        }
#endif
        const auto result = InvokeDxgiOverlayPresent(debugQueue, [this] noexcept
                                                     { return hook_queue_present(GraphicsQueue, Chain, Image); });
        const auto completed = CompleteDxgiOverlayPresent(result, CheckDevice(RendererStage::kSubmit),
                                                          [this] noexcept { Overlay.Publish(); });
        if (!completed && GetRendererCause(completed.error()) == RendererError::kDeviceLost)
        {
            DeviceLost = true;
        }
        return completed.transform([] { return PresentResult::kRequested; });
    }
#elif PG_PLATFORM_MACOS
    if (id<MTLCommandBuffer> const rendered = std::exchange(MetalAtlasCommand, nil); rendered != nil)
    {
        const auto result =
            ForgeOverlay::PresentMetal(*GraphicsQueue, *Chain, rendered, this, [](const void* context) noexcept
                                       { return static_cast<const ForgeBackend*>(context)->IsDetachRequested(); });
        if (!result && GetRendererCause(result.error()) == RendererError::kDeviceLost)
        {
            DeviceLost = true;
        }
        return result;
    }
#endif
    const QueuePresentDesc present{
        .pSwapChain = Chain,
        .ppWaitSemaphores = &ReadyToPresent.at(Image),
        .mWaitSemaphoreCount = 1,
        .mIndex = static_cast<std::uint8_t>(Image),
        .mSubmitDone = true,
    };
#if PG_PLATFORM_LINUX
    return PresentWayland(present);
#else
    queuePresent(GraphicsQueue, &present);
    return CheckDevice(RendererStage::kSubmit).transform([] { return PresentResult::kRequested; });
#endif
}

#if PG_PLATFORM_LINUX
Result<PresentResult> ForgeBackend::PresentWayland(const QueuePresentDesc& present) noexcept
{
    struct Submission
    {
        Queue* GraphicsQueue;
        const QueuePresentDesc* Present;
        std::optional<VkResult> Result;
    } submission{.GraphicsQueue = GraphicsQueue, .Present = &present, .Result = std::nullopt};
    const auto submit = [](void* data) noexcept
    {
        auto& work = *static_cast<Submission*>(data);
        const auto result = panguQueuePresentWithResult(work.GraphicsQueue, work.Present);
        work.Result = result;
        return VulkanPresentAccepted(result);
    };
    const bool overlay = std::exchange(OverlaySubmitted, false);
    Status committed;
    if (Wayland.Present != nullptr)
    {
        const std::span targets{Chain->ppRenderTargets, Chain->mImageCount};
        const auto* target = targets.subspan(Image, 1).front();
        committed =
            Wayland.Present(Wayland.Context, {.Width = target->mWidth, .Height = target->mHeight}, &submission, submit);
    }
    else
    {
        submit(&submission);
    }
    // Window 拒绝调用时没有原生结果。驱动拒绝提交时 Window 会回滚缩放。
    if (!submission.Result || (VulkanPresentAccepted(*submission.Result) && !committed))
    {
        return Failure(RendererStage::kSubmit, RendererError::kInvalidSurface);
    }
    const auto result = *submission.Result;
    if (result == VK_ERROR_DEVICE_LOST)
    {
        DeviceLost = true;
    }
    return CompleteVulkanOverlayPresent(result, CheckDevice(RendererStage::kSubmit), RebuildAfterPresent,
                                        [this, overlay] noexcept
                                        {
                                            if (overlay)
                                            {
                                                Overlay.Publish();
                                            }
                                        });
}
#endif

Status ForgeBackend::RetireSurface() noexcept
{
    if (Chain == nullptr)
    {
        return {};
    }

#if PG_PLATFORM_LINUX
    return RetireVulkanSurface(*GraphicsQueue, *Chain, DeviceLost, vkQueueWaitIdle,
                               [this] noexcept
                               {
                                   if (!DeviceLost)
                                   {
                                       GraphicsCompleted();
                                   }
                                   ReleaseSurfaceResources();
                               });
#else
    Status health;
#if PG_PLATFORM_MACOS
    // 撤销可能在场景提交后、呈现之前到达。等待图集命令完成后才能销毁资源。
    health = ForgeOverlay::RetireMetalCommand(MetalAtlasCommand);
    DeviceLost = DeviceLost || !health;
#endif
    if (!DeviceLost)
    {
        waitQueueIdle(GraphicsQueue);
        health = CheckDevice(RendererStage::kDrain);
        if (health)
        {
            GraphicsCompleted();
        }
    }
    ReleaseSurfaceResources();
    return health;
#endif
}

void ForgeBackend::ReleaseSurfaceResources() noexcept
{
#if PG_PLATFORM_LINUX
    Wayland = {};
    RebuildAfterPresent = false;
#endif
    ScenePipeline.Close(*Device);
    SceneShadersReady = false;
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
    Overlay.RetireSurface(*Device);
#endif
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX
    OverlaySubmitted = false;
#endif
    if (TransformPipeline != nullptr)
    {
        removePipeline(Device, std::exchange(TransformPipeline, nullptr));
    }
    if (TrianglePipeline != nullptr)
    {
        removePipeline(Device, std::exchange(TrianglePipeline, nullptr));
    }
#ifdef METAL
    // 上游 removeSwapChain 不清理这两个 ARC 强引用，由窗口层继续管理 View 与 Layer。
    Chain->mMTKDrawable = nil;
    Chain->pForgeView = nil;
#endif
    ReleaseForgeSwapChain(*Device, Chain, ReadyToPresent, ImageAvailable);
    ReadyToPresent.clear();
}

void ForgeBackend::CloseTriangleResources() noexcept
{
    QuadUploadReady = nullptr;
    if (TransformDescriptors != nullptr)
    {
        removeDescriptorSet(Device, std::exchange(TransformDescriptors, nullptr));
    }
    if (TransformBuffer != nullptr)
    {
        removeResource(std::exchange(TransformBuffer, nullptr));
    }
    if (TransformShader != nullptr)
    {
        removeShader(Device, std::exchange(TransformShader, nullptr));
    }
    if (QuadIndices != nullptr)
    {
        removeResource(std::exchange(QuadIndices, nullptr));
    }
    if (QuadVertices != nullptr)
    {
        removeResource(std::exchange(QuadVertices, nullptr));
    }
    if (TriangleBuffer != nullptr)
    {
        removeResource(std::exchange(TriangleBuffer, nullptr));
    }
    if (TriangleShader != nullptr)
    {
        removeShader(Device, std::exchange(TriangleShader, nullptr));
    }
    if (std::exchange(RootSignatureReady, false))
    {
        exitRootSignature(Device);
    }
    SceneResources.ReleaseDefaults();
    if (std::exchange(ResourceLoaderReady, false))
    {
        exitResourceLoaderInterface(Device);
    }
}

Status ForgeBackend::Close() noexcept
{
    PendingGraphics.reset();
    GraphicsSerial = 0;
    auto health = DeviceLost ? Status{} : CheckDevice(RendererStage::kDrain);
#if defined(DIRECT3D12) || PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
    if (Device != nullptr)
    {
        Overlay.Close(*Device);
    }
#endif
    CloseTriangleResources();
    if (!DeviceLost)
    {
        // Forge 资源加载器退出也会等待队列，须在销毁设备和 fence 前查询。
        health = CheckDevice(RendererStage::kDrain);
    }
    AssetRoot.clear();
    ShaderDirectoryAvailable = false;
    SceneDirectoryAvailable = false;
    ProjectName.clear();
    ShaderFiles.reset();
    TransformDirectoryAvailable = false;
    if (Command != nullptr)
    {
        exitCmd(Device, std::exchange(Command, nullptr));
    }
    if (CommandPool != nullptr)
    {
        exitCmdPool(Device, std::exchange(CommandPool, nullptr));
    }
    if (GraphicsQueue != nullptr)
    {
        exitQueue(Device, std::exchange(GraphicsQueue, nullptr));
    }
    // D3D12 的 exitQueue 自带最后一次等待。探测时设备和 Vulkan fence 仍有效。
    if (!DeviceLost)
    {
        health = CheckDevice(RendererStage::kDrain);
    }
    if (CommandFence != nullptr)
    {
        exitFence(Device, std::exchange(CommandFence, nullptr));
    }
    if (Device != nullptr)
    {
        exitRenderer(std::exchange(Device, nullptr));
    }
#if defined(DIRECT3D12) || defined(METAL) || (defined(VULKAN) && !PG_PLATFORM_ANDROID)
    if (Context != nullptr)
    {
#ifdef METAL
        // Forge 直接释放 Context 的存储，ARC 不会析构设备和计数器对象。
        for (auto& gpu : Context->mGpus)
        {
            gpu.pCounterSetTimestamp = nil;
            gpu.pGPU = nil;
        }
#endif
        exitRendererContext(std::exchange(Context, nullptr));
    }
#endif

    if (Runtime >= RuntimeState::kGpuConfig)
    {
        exitGPUConfiguration();
    }
    if (Runtime >= RuntimeState::kLog)
    {
        exitLog(); // NOLINT(misc-include-cleaner)
    }
    if (Runtime >= RuntimeState::kFileSystem)
    {
        exitFileSystem();
    }
    if (Runtime >= RuntimeState::kMemory)
    {
        exitMemAlloc();
    }
#if PG_PLATFORM_ANDROID
    gWindow.handle.activity = nullptr;
#endif
    Runtime = RuntimeState::kClosed;
    DeviceLost = false;
    return health;
}
} // namespace

std::unique_ptr<FrameBackend> MakeForgeBackend() noexcept { return std::make_unique<ForgeBackend>(); }
} // namespace pg::renderer::detail
