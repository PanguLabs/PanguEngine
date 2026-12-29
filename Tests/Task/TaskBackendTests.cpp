#include <TaskScheduler.h>

#include <Error.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskModule.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <expected>
#include <gtest/gtest.h>
#include <memory>
#include <semaphore>
#include <stop_token>
#include <thread>

static_assert(!__has_feature(cxx_exceptions));
static_assert(__has_feature(cxx_rtti));

namespace pg::task
{
namespace
{
constexpr Error kBusinessError{ErrorDomainId::Constant<0x5441534b54455354ULL>(), 1};

struct CaptureProbe
{
    std::atomic<std::size_t>& Live;

    explicit CaptureProbe(std::atomic<std::size_t>& live) noexcept
        : Live(live)
    {
        ++Live;
    }

    ~CaptureProbe() { --Live; }
    CaptureProbe(const CaptureProbe&) = delete;
    CaptureProbe& operator=(const CaptureProbe&) = delete;
    CaptureProbe(CaptureProbe&&) = delete;
    CaptureProbe& operator=(CaptureProbe&&) = delete;
};

void RunBackend(std::size_t workers, std::size_t successfulBodies)
{
    std::atomic<std::size_t> succeeded{};
    std::atomic<std::size_t> failed{};
    std::atomic<std::size_t> workerNotifications{};
    std::atomic<std::size_t> liveWorkCaptures{};
    std::atomic<std::size_t> liveCompletionCaptures{};
    std::size_t hostNotifications{};
    std::size_t failedNotifications{};
    const auto hostThread = std::this_thread::get_id();
    auto scheduler = TaskScheduler::Create({.Workers = workers, .Capacity = 512});
    ASSERT_TRUE(scheduler);

    for (std::size_t index = 0; index <= successfulBodies; ++index)
    {
        const bool fail = index == successfulBodies;
        const auto handle = (*scheduler)
                                ->Submit({
                                    .Work = [&, fail, captured = std::make_unique<CaptureProbe>(liveWorkCaptures)](
                                                const std::stop_token&) noexcept -> Status
                                    {
                                        EXPECT_NE(std::this_thread::get_id(), hostThread);
                                        EXPECT_NE(captured, nullptr);
                                        if (fail)
                                        {
                                            ++failed;
                                            return std::unexpected(kBusinessError);
                                        }
                                        ++succeeded;
                                        return {};
                                    },
                                    .Completion =
                                        [&, fail, captured = std::make_unique<CaptureProbe>(liveCompletionCaptures)](
                                            TaskOutcome outcome) noexcept
                                    {
                                        if (std::this_thread::get_id() != hostThread)
                                        {
                                            ++workerNotifications;
                                            return;
                                        }
                                        EXPECT_NE(captured, nullptr);
                                        ++hostNotifications;
                                        if (fail)
                                        {
                                            ++failedNotifications;
                                            EXPECT_EQ(outcome.State, TaskState::kFailed);
                                            EXPECT_EQ(outcome.Failure, kBusinessError);
                                        }
                                        else
                                        {
                                            EXPECT_EQ(outcome.State, TaskState::kSucceeded);
                                            EXPECT_FALSE(outcome.Failure);
                                        }
                                    },
                                });
        ASSERT_TRUE(handle);
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (hostNotifications <= successfulBodies && std::chrono::steady_clock::now() < deadline)
    {
        const auto pumped = (*scheduler)->PumpCompletions(32);
        ASSERT_TRUE(pumped);
        if (*pumped == 0)
        {
            std::this_thread::yield();
        }
    }

    EXPECT_EQ(succeeded, successfulBodies);
    EXPECT_EQ(failed, 1U);
    EXPECT_EQ(hostNotifications, successfulBodies + 1);
    EXPECT_EQ(workerNotifications, 0U);
    EXPECT_EQ(failedNotifications, 1U);
    EXPECT_EQ(liveWorkCaptures, 0U);
    EXPECT_EQ(liveCompletionCaptures, 0U);
    EXPECT_TRUE((*scheduler)->TryClose());
}

TEST(TaskBackend, NoExceptionsAndDrain)
{
    const auto zeroWorkers = TaskScheduler::Create({.Workers = 0, .Capacity = 512});
    const auto zeroCapacity = TaskScheduler::Create({.Workers = 1, .Capacity = 0});
    EXPECT_FALSE(zeroWorkers);
    EXPECT_FALSE(zeroCapacity);
    EXPECT_FALSE(TaskScheduler::Create({.Workers = 257, .Capacity = 512}));
    EXPECT_FALSE(TaskScheduler::Create({.Workers = 1, .Capacity = 65537}));
    RunBackend(1, 256);
    RunBackend(4, 256);
}

TEST(TaskBackend, RepeatedCreateDrainAndClose)
{
    for (std::size_t iteration = 0; iteration < 100; ++iteration)
    {
        SCOPED_TRACE(iteration);
        RunBackend(1, 1);
    }
}

TEST(TaskBackend, AdmissionAndClose)
{
    const auto* definition = QueryTaskModule();
    ASSERT_NE(definition, nullptr);
    EXPECT_EQ(definition->Descriptor.Id, kTaskModuleId);

    std::size_t notifications{};
    std::binary_semaphore started{0};
    std::binary_semaphore release{0};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(scheduler);
    const auto rejectedCallback = [&notifications](TaskOutcome) noexcept { ++notifications; };
    const auto empty = (*scheduler)->Submit({.Work = {}, .Completion = rejectedCallback});
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error(), MakeTaskError(TaskError::kInvalidDescription));

    constexpr auto kWork = [](const std::stop_token&) noexcept -> Status { return {}; };
    const auto accepted = (*scheduler)
                              ->Submit({
                                  .Work = [&](const std::stop_token&) noexcept -> Status
                                  {
                                      started.release();
                                      EXPECT_TRUE(release.try_acquire_for(std::chrono::seconds{5}));
                                      return {};
                                  },
                                  .Completion = [&notifications](TaskOutcome) noexcept { ++notifications; },
                              });
    ASSERT_TRUE(accepted);
    ASSERT_TRUE(started.try_acquire_for(std::chrono::seconds{5}));
    const auto full = (*scheduler)->Submit({.Work = kWork, .Completion = rejectedCallback});
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error(), MakeTaskError(TaskError::kCapacityExhausted));
    const auto busy = (*scheduler)->TryClose();
    ASSERT_FALSE(busy);
    EXPECT_EQ(busy.error(), MakeTaskError(TaskError::kBusy));
    const auto closed = (*scheduler)->Submit({.Work = kWork, .Completion = rejectedCallback});
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error(), MakeTaskError(TaskError::kClosed));
    release.release();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (notifications == 0 && std::chrono::steady_clock::now() < deadline)
    {
        ASSERT_TRUE((*scheduler)->PumpCompletions(1));
        std::this_thread::yield();
    }
    EXPECT_EQ(notifications, 1U);
    EXPECT_EQ(accepted->Inspect(), TaskState::kSucceeded);
    EXPECT_TRUE((*scheduler)->TryClose());
    EXPECT_TRUE((*scheduler)->TryClose());
}
} // namespace
} // namespace pg::task
