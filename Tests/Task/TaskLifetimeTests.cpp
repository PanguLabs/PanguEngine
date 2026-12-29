#include "Fixtures/TaskProvider.h"
#ifdef PG_TASK_PROVIDER_PATH
#include <ScopeTestSupport.h>
#endif
#include <ModuleBuiltin.h>
#include <ModuleDiagnostics.h>
#include <ModuleError.h>
#include <ModuleHandle.h>
#include <ModuleManager.h>
#include <ModuleOperation.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeResourceAccess.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <semaphore>
#include <stop_token>
#include <type_traits>
#include <utility>

namespace pg::task::test
{
namespace
{
constexpr auto kTimeout = std::chrono::seconds{10};
static_assert(!std::is_copy_constructible_v<TaskProtection>);
static_assert(std::is_nothrow_move_constructible_v<TaskProtection>);

enum class Scenario : std::uint8_t
{
    kDeliver,
    kRevoke,
    kReject,
    kPinOnly,
    kBorrow,
};

struct Observation
{
    TaskScheduler* Scheduler{};
    module::ModuleManager* Manager{};
    module::ModuleHandle Provider{};
    Scenario Mode{};
    std::size_t Sequence{};
    std::size_t DestroySequence{};

    void ExpectProtected() const
    {
        module::ModuleOperationReport report;
        if (Mode == Scenario::kPinOnly || Mode == Scenario::kBorrow)
        {
            const auto finish = Manager->TryFinishUnload(Provider, report);
            ASSERT_FALSE(finish);
            EXPECT_EQ(finish.error(), module::MakeModuleError(module::ModuleError::kBusy));
            ASSERT_GT(report.WaitReasonCount, 0U);
            const auto& wait = report.WaitReasons.at(report.WaitReasonCount - 1);
            if (Mode == Scenario::kBorrow)
            {
                EXPECT_EQ(wait.Kind, module::ModuleWaitKind::kBorrow);
                EXPECT_EQ(wait.Count, 1U);
                return;
            }
            EXPECT_EQ(wait.Kind, module::ModuleWaitKind::kModulePin);
            // 旁路 Pin 避免回归时在析构栈中物理卸载提供方。
            EXPECT_EQ(wait.Count, 2U);
            return;
        }
        const auto begin = Manager->BeginUnload(Provider, report);
        const bool unloadBusy =
            !begin && begin.error() == module::MakeModuleError(module::ModuleError::kDependencyInUse);
        EXPECT_TRUE(unloadBusy);
        ASSERT_EQ(report.WaitReasonCount, 1U);
        EXPECT_EQ(report.WaitReasons.front().Count, 1U);
    }

    static void DuringDestruction(void* context) noexcept
    {
        auto& observation = *static_cast<Observation*>(context);
        observation.ExpectProtected();
        EXPECT_EQ(observation.Scheduler->InspectCounts().Destroying, observation.Mode == Scenario::kReject ? 0U : 1U);
        observation.DestroySequence = ++observation.Sequence;
    }
};

void CheckLifetime(Scenario mode)
{
    module::RegistrationScope declarations;
    module::ModuleOperationReport report;
    auto manager = module::ModuleManager::Create(declarations, module::BuiltinResidentQueries(), {}, report);
    ASSERT_TRUE(manager);
    for (const auto handle : manager->RegistrationOrder())
    {
        ASSERT_TRUE(manager->Register(handle, report));
        ASSERT_TRUE(manager->Activate(handle, report));
    }
#ifdef PG_TASK_PROVIDER_PATH
    pg::test::Observer().Reset();
    const std::array candidates{
        module::ModuleLoadCandidate{
            module::SharedModuleCandidate{.ExpectedId = kProviderId, .Path = PG_TASK_PROVIDER_PATH},
        },
    };
#else
    const std::array candidates{module::ModuleLoadCandidate{module::StaticModuleCandidate{QueryTaskProvider}}};
#endif
    const auto loaded = manager->Load(candidates, {}, report);
    ASSERT_TRUE(loaded);
    const auto provider = loaded->Modules.front();
    ASSERT_TRUE(manager->Register(provider, report));
    ASSERT_TRUE(manager->Activate(provider, report));
    const auto access = module::detail::ScopeResourceAccess::Acquire<Provider>(
        *manager, {.Scope = manager->HostScope(), .Owner = kProviderId, .Declaration = kFactory});
    ASSERT_TRUE(access) << access.error().Code();
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    const auto bind = (*borrow)->Bind;
    auto use = manager->AcquireUse(provider);
    auto pin = manager->TryPinForBusiness(provider);
    auto sentinel = manager->TryPinForBusiness(provider);
    ASSERT_TRUE(use);
    ASSERT_TRUE(pin);
    ASSERT_TRUE(sentinel);
    if (mode == Scenario::kPinOnly)
    {
        borrow->Release();
    }
    const bool unloadEarly = mode == Scenario::kPinOnly || mode == Scenario::kBorrow;
    if (unloadEarly)
    {
        use->Release();
    }
    std::binary_semaphore entered{0};
    std::binary_semaphore release{0};
    Probe events;
    Observation observation{.Scheduler = nullptr, .Manager = &*manager, .Provider = provider, .Mode = mode};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    observation.Scheduler = &pool;
    events.Context = &observation;
    events.OnDestroy = Observation::DuringDestruction;
    const auto blocker = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            entered.release();
            EXPECT_TRUE(release.try_acquire_for(kTimeout));
            return {};
        },
    });
    ASSERT_TRUE(blocker);
    ASSERT_TRUE(entered.try_acquire_for(kTimeout));
    TaskDesc task{.Protection = TaskProtection(std::move(*use), std::move(*pin), std::move(*borrow)), .Work = {}};
    bind(task, events);
    if (mode == Scenario::kReject)
    {
        task.Prerequisites.emplace_back();
    }
    auto handle = pool.Submit(std::move(task));
    if (unloadEarly)
    {
        ASSERT_TRUE(manager->BeginUnload(provider, report));
    }
    if (mode == Scenario::kReject)
    {
        ASSERT_FALSE(handle);
        EXPECT_EQ(handle.error(), MakeTaskError(TaskError::kInvalidHandle));
        release.release();
        ASSERT_TRUE(pool.Wait(blocker->Ticket(), std::chrono::steady_clock::now() + kTimeout));
        EXPECT_EQ(pool.PumpCompletions(2), 1U);
    }
    else
    {
        ASSERT_TRUE(handle);
        EXPECT_EQ(pool.InspectCounts().Queued, 1U);
        observation.ExpectProtected();
        release.release();
        ASSERT_TRUE(events.Started.try_acquire_for(kTimeout));
        EXPECT_EQ(pool.InspectCounts().Running, 1U);
        observation.ExpectProtected();
        EXPECT_EQ(pool.PumpCompletions(1), 1U);
        events.Proceed.release();
        const auto outcome = pool.Wait(handle->Ticket(), std::chrono::steady_clock::now() + kTimeout);
        ASSERT_TRUE(outcome);
        EXPECT_EQ(outcome->State, TaskState::kSucceeded);
        EXPECT_EQ(pool.InspectCounts().PendingDelivery, 1U);
        observation.ExpectProtected();
        ASSERT_TRUE(pool.BeginClose());
        ASSERT_TRUE(pool.BeginClose());
        const auto first = pool.TryClose();
        ASSERT_FALSE(first);
        EXPECT_EQ(first.error(), MakeTaskError(TaskError::kBusy));
        if (mode == Scenario::kRevoke)
        {
            ASSERT_TRUE(handle->RevokeCompletion());
        }
        EXPECT_EQ(pool.PumpCompletions(1), 1U);
    }
    if (mode == Scenario::kRevoke)
    {
        const auto callbacksAfterRevocation = events.Callbacks;
        EXPECT_EQ(callbacksAfterRevocation, 0U);
    }
    else
    {
        EXPECT_EQ(events.Callbacks, mode == Scenario::kReject ? 0U : 1U);
    }
    const auto destroyedCaptures = events.Destroyed;
    EXPECT_EQ(destroyedCaptures, 1U);
    if (!unloadEarly)
    {
        ASSERT_TRUE(manager->BeginUnload(provider, report));
    }
    const auto pinned = manager->TryFinishUnload(provider, report);
    ASSERT_FALSE(pinned);
    ASSERT_GT(report.WaitReasonCount, 0U);
    const auto& last = report.WaitReasons.at(report.WaitReasonCount - 1);
    ASSERT_EQ(last.Kind, module::ModuleWaitKind::kModulePin);
    ASSERT_EQ(last.Count, 1U);
    const auto remainingProtections = last.Count - 1;
    EXPECT_EQ(remainingProtections, 0U);
    const auto destroySequence = observation.DestroySequence;
    const auto unpinSequence = ++observation.Sequence;
    EXPECT_GT(destroySequence, 0U);
    EXPECT_LT(destroySequence, unpinSequence);
#ifdef PG_TASK_PROVIDER_PATH
    EXPECT_EQ(pg::test::Observer().NativeUnloadCount(), 0U);
#endif
    sentinel->Release();
    ASSERT_TRUE(manager->TryFinishUnload(provider, report));
#ifdef PG_TASK_PROVIDER_PATH
    EXPECT_EQ(pg::test::Observer().NativeUnloadCount(), 1U);
#endif
    EXPECT_FALSE(manager->Find(kProviderId));
    EXPECT_FALSE(access->TryBorrow());
    const auto secondClose = pool.TryClose();
    EXPECT_TRUE(secondClose);
    EXPECT_TRUE(manager->BeginShutdown(report));
    EXPECT_TRUE(manager->TryFinishShutdown(report));
}

TEST(TaskLifetime, UnloadAndRetry) { CheckLifetime(Scenario::kDeliver); }
TEST(TaskLifetime, RevokeAfterFinish) { CheckLifetime(Scenario::kRevoke); }
TEST(TaskLifetime, RejectBeforePublication) { CheckLifetime(Scenario::kReject); }
TEST(TaskLifetime, PinUntilCaptureDestruction) { CheckLifetime(Scenario::kPinOnly); }
TEST(TaskLifetime, BorrowUntilCaptureDestruction) { CheckLifetime(Scenario::kBorrow); }
} // namespace
} // namespace pg::task::test
