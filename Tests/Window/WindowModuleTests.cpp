#include <ModuleBuiltin.h>
#include <WindowModule.h>
#include <gtest/gtest.h>

namespace pg::window
{
TEST(WindowModule, Identity)
{
    const auto* definition = QueryWindowModule();
    ASSERT_NE(definition, nullptr);
    EXPECT_EQ(definition->Descriptor.Id, kWindowModuleId);
    EXPECT_EQ(definition->Descriptor.Version.Major, 1U);
    ASSERT_EQ(definition->Descriptor.Dependencies.size(), 1U);
    EXPECT_EQ(definition->Descriptor.Dependencies.front().Id, module::kModuleRuntimeModuleId);
}
} // namespace pg::window
