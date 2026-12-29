#include "TaskProvider.h"
#ifdef PG_TEST_MODULAR
#include <ScopeTestSupport.h>
#endif

#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <chrono>
#include <expected>
#include <memory>
#include <stop_token>

namespace pg::task::test
{
namespace
{
#ifdef PG_TEST_MODULAR
struct NativeLifetime
{
    NativeLifetime() = default;
    ~NativeLifetime() { pg::test::Observer().Record(pg::test::Event::kNativeUnload); }
    NativeLifetime(const NativeLifetime&) = delete;
    NativeLifetime& operator=(const NativeLifetime&) = delete;
    NativeLifetime(NativeLifetime&&) = delete;
    NativeLifetime& operator=(NativeLifetime&&) = delete;
};
const NativeLifetime kLifetime;
#endif

// 工作体、完成回调和独占捕获的析构函数都实际位于提供方库内。
struct Capture
{
    Probe* Events;
    explicit Capture(Probe& events) noexcept
        : Events(&events)
    {
    }
    ~Capture()
    {
        ++Events->Destroyed;
        Events->OnDestroy(Events->Context);
    }
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
    Capture(Capture&&) = delete;
    Capture& operator=(Capture&&) = delete;
};

void Bind(TaskDesc& task, Probe& events) noexcept
{
    task.Work = [&events](const std::stop_token&) noexcept -> Status
    {
        events.Started.release();
        if (!events.Proceed.try_acquire_for(std::chrono::seconds{10}))
        {
            return std::unexpected(MakeTaskError(TaskError::kTimedOut));
        }
        return {};
    };
    task.Completion = [capture = std::make_unique<Capture>(events)](TaskOutcome) noexcept
    { ++capture->Events->Callbacks; };
}

Status Register(module::RegistrationContext& registration) noexcept
{
    return registration.DeclareFactory(
        kFactory, service::Scope::kHost,
        module::ScopeFactory(
            [](module::ScopeBuildContext& build) noexcept -> Status
            {
                if (auto acquired = build.Own(std::make_unique<Provider>(Provider{.Bind = Bind})); !acquired)
                {
                    return std::unexpected(acquired.error());
                }
                return {};
            }));
}
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kProviderId,
            .Version = {.Major = 1},
            .Dependencies = {},
            .DisplayName = "TaskProvider",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace
const module::ModuleDefinition* QueryTaskProvider() noexcept { return &kDefinition; }
} // namespace pg::task::test
