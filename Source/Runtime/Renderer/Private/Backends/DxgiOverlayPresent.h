#pragma once

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/ThirdParty/OpenSource/Direct3d12Agility/include/d3d12sdklayers.h>
#include <expected>
#include <windows.h> // IWYU pragma: keep
#include <winerror.h>

#ifdef Status
#undef Status
#endif

namespace pg::renderer::detail
{
inline constexpr NativeErrorSourceId kHResultSource{0x68726573756c74ULL};

[[nodiscard]] HRESULT InvokeDxgiOverlayPresent(auto* debugQueue, const auto& present) noexcept
{
    // 与 Forge 的 queuePresent 一致，仅在原生 Present 期间屏蔽混合 GPU 的已知误报。
    auto ignored = D3D12_MESSAGE_ID_RESOURCE_BARRIER_MISMATCHING_COMMAND_LIST_TYPE;
    D3D12_INFO_QUEUE_FILTER filter{};
    filter.DenyList.NumIDs = 1;
    filter.DenyList.pIDList = &ignored;
    const bool pushed = debugQueue != nullptr && SUCCEEDED(debugQueue->PushStorageFilter(&filter));
    const auto result = present();
    if (pushed)
    {
        debugQueue->PopStorageFilter();
    }
    return result;
}

// 设备检查优先保留驱动报告的丢失原因。其他失败仍须拒绝发布图集。
[[nodiscard]] Status CompleteDxgiOverlayPresent(HRESULT result, Status health, const auto& publish) noexcept
{
    if (!health)
    {
        return health;
    }
    if (FAILED(result))
    {
        const bool lost = result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET ||
                          result == DXGI_ERROR_DEVICE_HUNG;
        return std::unexpected(MakeRendererError(RendererStage::kSubmit,
                                                 lost ? RendererError::kDeviceLost : RendererError::kNativeFailure,
                                                 NativeErrorCode{.Source = kHResultSource, .Value = result}));
    }
    publish();
    return {};
}
} // namespace pg::renderer::detail
