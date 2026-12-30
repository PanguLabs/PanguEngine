#pragma once

#include <Error.h>
#include <PanguPlatform.h>

#include <array>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

struct ANativeActivity;

namespace pg::renderer
{
class NativeSurface;
struct IndexedQuad;

struct RendererOpenDesc
{
    // Android Vulkan 预览需要有效的 Activity。调用方须在 Open 期间保活，成功后延续至会话关闭完成。
    ANativeActivity* Activity{};
#if PG_PLATFORM_LINUX
    // 已有窗口时据此选取能呈现的 GPU。仅在本次 Open 调用期间借用。
    const NativeSurface* PresentationSurface{};
#endif
    // 仅在 Open 期间借用，完成上传后由设备持有缓冲。
    const IndexedQuad* Quad{};
    // UTF-8 的绝对路径，定位清单选择的 CompiledShaders 目录。
    // 显式默认值使原有指定初始化调用可省略新字段，避免缺省字段诊断。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string ShaderRoot{};
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string ProjectName{};
    // 空表是显式空集。独立应用省略选择，继续使用自身部署的文件。
    std::optional<std::vector<std::string>> ShaderFiles = std::nullopt;
    // 桌面和 iOS 使用实际目录，Android 使用 APK 资源根。映射值含 Meshes/ 或 Textures/ 挂载前缀。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string AssetRoot{};
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::map<std::string, std::string> AssetFiles{};
    // Stage 场景在启动和重开时即校验必需的 FSL 产物。
    bool RequireSceneShaders{};
};

struct LinearColor
{
    float R{};
    float G{};
    float B{};
    float A{};
};

struct TriangleVertex
{
    float X{};
    float Y{};
    LinearColor Color{};
};

// 局部坐标到裁剪空间。每列连续存储四个元素。
struct MeshTransform
{
    std::array<float, 16> Elements{};
};

struct IndexedQuad
{
    std::array<TriangleVertex, 4> Vertices{};
    std::array<std::uint16_t, 6> Indices{};
};

struct PixelSize
{
    std::uint32_t Width{};
    std::uint32_t Height{};
};

class SurfaceId final
{
public:
    constexpr SurfaceId() noexcept = default;
    explicit constexpr SurfaceId(std::uint64_t value) noexcept
        : RawValue(value)
    {
    }

    [[nodiscard]] constexpr bool IsValid() const noexcept { return RawValue != 0; }
    constexpr auto operator<=>(const SurfaceId&) const noexcept = default;

private:
    std::uint64_t RawValue{};
};

enum class FrameResult : std::uint8_t
{
    // Forge 的呈现调用已返回。
    kPresentRequested,
    kSkipped,
    kReattach,
};

enum class RendererStage : std::uint8_t
{
    kOpen = 1,
    kAttach = 2,
    kAcquire = 3,
    kSubmit = 4,
    kDrain = 7,
    kScene = 8,
};

enum class RendererError : std::uint8_t
{
    kBusy = 1,
    kInvalidState = 2,
    kInvalidSurface = 3,
    kWrongThread = 4,
    kNoDevice = 5,
    kNativeFailure = 6,
    kPresentationUnavailable = 9,
    kInvalidVertex = 10,
    kShaderUnavailable = 11,
    kInvalidReference = 12,
    kInvalidTransform = 13,
    kAssetNotFound = 14,
    kInvalidAsset = 15,
    kAssetUploadFailed = 16,
    kTextureExtentUnsupported = 17,
    kSceneSyncIncomplete = 18,
    kDeviceLost = 19,
    kSurfaceRetirementPending = 20,
};

inline constexpr ErrorDomainId kRendererErrorDomain = ErrorDomainId::Constant<0x70672e72656e64ULL>();
inline constexpr unsigned kRendererStageShift = 8;
inline constexpr std::uint32_t kRendererErrorMask = (1U << kRendererStageShift) - 1U;

[[nodiscard]] constexpr Error MakeRendererError(RendererStage stage, RendererError cause,
                                                std::optional<NativeErrorCode> native = std::nullopt) noexcept
{
    const auto code = (static_cast<std::uint32_t>(stage) << kRendererStageShift) | static_cast<std::uint32_t>(cause);
    return native ? Error{kRendererErrorDomain, code, *native} : Error{kRendererErrorDomain, code};
}

[[nodiscard]] constexpr RendererStage GetRendererStage(Error error) noexcept
{
    return static_cast<RendererStage>(error.Code() >> kRendererStageShift);
}

[[nodiscard]] constexpr RendererError GetRendererCause(Error error) noexcept
{
    return static_cast<RendererError>(error.Code() & kRendererErrorMask);
}

[[nodiscard]] constexpr bool IsSurfaceRetirementPending(Error error) noexcept
{
    return error.Domain() == kRendererErrorDomain &&
           GetRendererCause(error) == RendererError::kSurfaceRetirementPending;
}
} // namespace pg::renderer
