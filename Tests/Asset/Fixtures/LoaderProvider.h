#pragma once

#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <cstddef>
#include <functional>
#include <memory>

namespace pg::asset::test
{
inline constexpr module::ModuleId kLoaderProviderId{.Bytes = {std::byte{0xb3}, std::byte{7}}};
inline constexpr module::DeclarationId kLoaderFactory{.Bytes = {std::byte{0xb4}, std::byte{7}}};

#ifdef _WIN32
struct Sample
#else
struct __attribute__((visibility("default"))) Sample
#endif
{
    std::size_t Bytes{};
    // 测试只在宿主串行检查覆盖赋值时安装观察回调。
    std::unique_ptr<std::function<void()>> OnDestroy = std::make_unique<std::function<void()>>();
    Sample() = default;
    ~Sample();
    Sample(const Sample&) = delete;
    Sample& operator=(const Sample&) = delete;
    Sample(Sample&&) = delete;
    Sample& operator=(Sample&&) = delete;
};

[[nodiscard]] const module::ModuleDefinition* QueryLoaderProvider() noexcept;
} // namespace pg::asset::test
