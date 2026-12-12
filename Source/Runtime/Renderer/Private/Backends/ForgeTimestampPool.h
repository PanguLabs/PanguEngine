#pragma once

#include <Common_3/Graphics/Interfaces/IGraphics.h>

namespace pg::renderer::detail
{
[[nodiscard]] inline bool HasNativeTimestampPool(const QueryPool* pool) noexcept
{
    // 此处只由 D3D12 目标使用，原生字段与固定 Forge 版本的布局一致。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    return pool != nullptr && pool->mDx.pQueryHeap != nullptr && pool->mDx.pReadbackBuffer != nullptr &&
           pool->mDx.pReadbackBuffer->mDx.pResource != nullptr; // NOLINT(cppcoreguidelines-pro-type-union-access)
}
} // namespace pg::renderer::detail
