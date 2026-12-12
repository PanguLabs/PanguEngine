#include <gtest/gtest.h>

#include "Backends/ForgeTimestampPool.h"
#include <Common_3/Graphics/Interfaces/IGraphics.h>

namespace
{
TEST(ForgeTimestampPool, RequiresHeapAndNativeReadback)
{
    using pg::renderer::detail::HasNativeTimestampPool;
    QueryPool pool{};
    Buffer readback{};

    EXPECT_FALSE(HasNativeTimestampPool(nullptr));
    EXPECT_FALSE(HasNativeTimestampPool(&pool));
    // 判断仅查验指针，不调用 COM 或访问指针指向的对象。
    // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-union-access)
    pool.mDx.pQueryHeap = reinterpret_cast<decltype(pool.mDx.pQueryHeap)>(&pool);
    EXPECT_FALSE(HasNativeTimestampPool(&pool));
    pool.mDx.pReadbackBuffer = &readback;
    EXPECT_FALSE(HasNativeTimestampPool(&pool));
    readback.mDx.pResource = reinterpret_cast<decltype(readback.mDx.pResource)>(&readback);
    EXPECT_TRUE(HasNativeTimestampPool(&pool));
    pool.mDx.pQueryHeap = nullptr;
    EXPECT_FALSE(HasNativeTimestampPool(&pool));
    // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast, cppcoreguidelines-pro-type-union-access)
}
} // namespace
