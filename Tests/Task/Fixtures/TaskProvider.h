#pragma once

#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <TaskScheduler.h>
#include <cstddef>
#include <semaphore>

namespace pg::task::test
{
inline constexpr module::ModuleId kProviderId{.Bytes = {std::byte{0xb3}, std::byte{3}}};
inline constexpr module::DeclarationId kFactory{.Bytes = {std::byte{0xb4}, std::byte{3}}};

struct Probe
{
    std::binary_semaphore Started{0};
    std::binary_semaphore Proceed{0};
    std::size_t Callbacks{};
    std::size_t Destroyed{};
    void (*OnDestroy)(void*) noexcept {};
    void* Context{};
};

#ifdef _WIN32
struct Provider
#else
struct __attribute__((visibility("default"))) Provider
#endif
{
    void (*Bind)(TaskDesc&, Probe&) noexcept {};
};

[[nodiscard]] const module::ModuleDefinition* QueryTaskProvider() noexcept;
} // namespace pg::task::test
