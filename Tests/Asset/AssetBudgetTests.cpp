#include "Fixtures/LoaderProvider.h"
#include "RecordFixture.h"
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <BudgetLedger.h>
#include <IoDispatcher.h>
#include <LoaderRegistry.h>
#include <RecordTable.h>
#include <Result.h>
#include <ScopeTestSupport.h>
#include <TaskScheduler.h>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <string_view>
#include <thread>
#include <utility>

namespace pg::asset
{
namespace
{
struct BudgetValue
{
    std::uint64_t Bytes;
};
} // namespace
template <>
struct AssetType<BudgetValue>
{
    static constexpr std::string_view kKind = "Sample";
};

namespace test
{
namespace
{
using detail::RecordState;
using detail::RecordTable;
using Ref = AssetRef<BudgetValue>;

struct AssetBudget : RecordFixture
{
    std::unique_ptr<DecodedPayload> Seed;
    std::unique_ptr<AssetManager> Manager;

    void StartBudget(bool sharedChild = false, bool texture = false)
    {
        ASSERT_NO_FATAL_FAILURE(Start(sharedChild, texture));
        const auto* info = Source->FindProduct(One);
        auto lease = Loaders->Resolve(*info);
        ASSERT_TRUE(lease);
        auto request = Io->Request(*Source, {.Owner = One}, task::Priority::kNormal,
                                   [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
        ASSERT_TRUE(request);
        auto block = Io->Wait(*request, std::chrono::steady_clock::now() + std::chrono::seconds{5});
        ASSERT_TRUE(block);
        auto decoded = lease->Decode(*info, std::move(*block), {});
        ASSERT_TRUE(decoded);
        Seed = std::make_unique<DecodedPayload>(std::move(*decoded));
    }

    Result<std::unique_ptr<AssetManager>> Create(BudgetLimits limits) const
    {
        return AssetManager::Create({
            .Source = *Source,
            .Domain = 1,
            .Limits = std::move(limits),
            .Loaders = Loaders,
            .Scheduler = *Tasks,
            .Types = {AssetTypeRegistration::For<BudgetValue>(), {.Kind = "Texture", .Type = typeid(BudgetValue)}},
        });
    }

    void Open(BudgetLimits limits, bool sharedChild = false)
    {
        if (!Seed)
        {
            ASSERT_NO_FATAL_FAILURE(StartBudget(sharedChild));
        }
        auto manager = Create(std::move(limits));
        ASSERT_TRUE(manager);
        Manager = std::move(*manager);
    }

    Status Install(ProductId id, std::uint64_t bytes, bool read = false)
    {
        auto& table = RecordTable::Of(*Manager);
        auto key = table.Begin(id);
        if (!key)
        {
            return std::unexpected(key.error());
        }
        const auto blockBytes = read ? Source->FindChunk({.Owner = id})->Size : 0;
        auto ticket =
            table.Budget().Reserve({.Token = *key, .ResidentBytes = bytes - blockBytes, .BlockBytes = blockBytes});
        if (!ticket)
        {
            return std::unexpected(ticket.error());
        }
        if (read)
        {
            auto request = Io->Request(
                *Source, {.Owner = id}, task::Priority::kNormal, [](Result<BlockLease>) noexcept { ADD_FAILURE(); },
                ticket->get());
            if (!request)
            {
                return std::unexpected(request.error());
            }
            auto block = Io->Wait(*request, std::chrono::steady_clock::now() + std::chrono::seconds{5});
            if (!block)
            {
                return std::unexpected(block.error());
            }
            EXPECT_EQ(Manager->Inspect().ReservedBytes, bytes);
        }
        if (auto status = table.Budget().Grow(*ticket, bytes); !status)
        {
            return status;
        }
        auto children = table.Capture(*key);
        if (!children)
        {
            return std::unexpected(children.error());
        }
        auto value = Seed->Prepare(std::make_unique<BudgetValue>(bytes), bytes);
        if (!value)
        {
            return std::unexpected(value.error());
        }
        return table.Commit(*key, std::move(*value), std::move(*children), std::move(*ticket));
    }
};

TEST_F(AssetBudget, SharedParents)
{
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 10, .Soft = {}}));
    ASSERT_TRUE(Install(One, 6));
    auto first = Ref(One).Get(*Manager);
    ASSERT_TRUE(first && *first);
    auto second = first->Share();
    ASSERT_TRUE(second && *second);
    const auto sharedCharge = Manager->Inspect().ResidentBytes;
    EXPECT_EQ(sharedCharge, 6U);
    *first = {};
    EXPECT_EQ(Manager->TryUnload(One), std::unexpected(MakeAssetError(AssetError::kBusy)));
    const auto heldSixPlusFive = Install(Three, 5);
    EXPECT_FALSE(heldSixPlusFive);
    EXPECT_EQ(heldSixPlusFive, std::unexpected(MakeAssetError(AssetError::kLimitExceeded)));
    EXPECT_EQ(RecordTable::Of(*Manager).Inspect(Three).State, RecordState::kUnloaded);
    const auto attempts = Manager->Inspect().AdmissionAttempts;
    for (int frame = 0; frame < 60; ++frame)
    {
        EXPECT_FALSE(Install(Three, 5));
    }
    EXPECT_EQ(Manager->Inspect().AdmissionAttempts, attempts);
    *second = {};
    EXPECT_EQ(Manager->ClearIdle(), 6U);
    const auto afterLastRelease = Install(Three, 5);
    EXPECT_TRUE(afterLastRelease);
}

TEST_F(AssetBudget, ReplacementPeak)
{
    ASSERT_NO_FATAL_FAILURE(Open({100, 30, 120, {}}));
    ASSERT_TRUE(Install(One, 70));
    const auto before = Io->Inspect().ReaderStarts;
    EXPECT_FALSE(Install(One, 60, true));
    const auto physicalReadsAtHardRejection = Io->Inspect().ReaderStarts - before;
    EXPECT_EQ(physicalReadsAtHardRejection, 0U);
    ASSERT_NO_FATAL_FAILURE(Open({100, 30, 130, {}}));
    ASSERT_TRUE(Install(One, 70));
    auto first = Ref(One).Get(*Manager);
    ASSERT_TRUE(first && *first);
    auto second = first->Share();
    ASSERT_TRUE(second && *second);
    auto borrow = second->Borrow();
    ASSERT_TRUE(borrow);
    const auto replaceWithOldBorrow = Install(One, 60, true);
    EXPECT_FALSE(replaceWithOldBorrow);
    *borrow = {};
    const auto replaceWithTwoStrongHandles = Install(One, 60, true);
    EXPECT_TRUE(replaceWithTwoStrongHandles);
    EXPECT_EQ((*second->Borrow())->Bytes, 60U);
    const auto peakBytes = Manager->Inspect().PeakBytes;
    EXPECT_EQ(peakBytes, 130U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 60U);
}

TEST_F(AssetBudget, SharedIdle)
{
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 100, .Soft = {}}, true));
    ASSERT_TRUE(Install(One, 6));
    ASSERT_TRUE(Install(Main, 3));
    ASSERT_TRUE(Install(Three, 4));
    const auto stats = Manager->Inspect();
    EXPECT_EQ(stats.IdleBytes, 13U);
    EXPECT_EQ(stats.Dependencies, 2U);
    EXPECT_EQ(Manager->TryUnload(One), std::unexpected(MakeAssetError(AssetError::kBusy)));
    auto parent = Ref(Three).Get(*Manager);
    ASSERT_TRUE(parent && *parent);
    EXPECT_EQ(Manager->Inspect().IdleBytes, 3U);
    EXPECT_EQ(Manager->ClearIdle(), 3U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 10U);
    *parent = {};
    ASSERT_TRUE(Install(Main, 3));
    EXPECT_EQ(Manager->TrimIdle(9), 4U);
    EXPECT_TRUE(Ref(Main).IsValid(*Manager));
    EXPECT_EQ(Manager->ClearIdle(), 9U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 0U);
}

TEST_F(AssetBudget, OverflowAndConcurrentExtra)
{
    ASSERT_NO_FATAL_FAILURE(Open({100, 30, 150, {}}));
    EXPECT_FALSE(Create({100, 30, 99, {}}));
    ASSERT_TRUE(Install(One, 50));
    ASSERT_TRUE(Install(Three, 50));
    auto& table = RecordTable::Of(*Manager);
    const auto one = table.Begin(One);
    const auto three = table.Begin(Three);
    ASSERT_TRUE(one && three);
    auto& ledger = table.Budget();
    EXPECT_FALSE(
        ledger.Reserve({.Token = *one, .ResidentBytes = std::numeric_limits<std::uint64_t>::max(), .ScratchBytes = 1}));
    std::barrier barrier{2};
    auto compete = [&](const detail::RecordKey& key)
    {
        barrier.arrive_and_wait();
        const auto held = ledger.Reserve({.Token = key, .ResidentBytes = 20});
        barrier.arrive_and_wait();
        EXPECT_EQ(Manager->Inspect().ReservedBytes, 20U);
        barrier.arrive_and_wait();
        return held.has_value();
    };
    bool won{};
    std::jthread other{[&] { won = compete(*three); }};
    const auto first = compete(*one);
    other.join();
    EXPECT_NE(won, first);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetBudget, BorrowBeforeCommit)
{
    ASSERT_NO_FATAL_FAILURE(Open({100, 30, 130, {}}));
    ASSERT_TRUE(Install(One, 70));
    auto& table = RecordTable::Of(*Manager);
    const auto key = table.Begin(One);
    ASSERT_TRUE(key);
    auto ticket = table.Budget().Reserve({.Token = *key, .ResidentBytes = 60});
    ASSERT_TRUE(ticket);
    EXPECT_FALSE(table.Budget().Grow(*ticket, 61));
    EXPECT_TRUE(table.Budget().Recheck(*ticket));
    auto children = table.Capture(*key);
    auto value = Seed->Prepare(std::make_unique<BudgetValue>(60U), 60);
    ASSERT_TRUE(children && value);
    auto borrow = Ref(One).Get(*Manager)->Borrow();
    ASSERT_TRUE(borrow);
    EXPECT_EQ(Manager->ClearIdle(), 0U);
    EXPECT_EQ(table.Commit(*key, std::move(*value), std::move(*children), std::move(*ticket)),
              std::unexpected(MakeAssetError(AssetError::kLimitExceeded)));
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    EXPECT_EQ(table.Inspect(One).Revision, 1U);
    EXPECT_EQ(Manager->ClearIdle(), 0U);
    *borrow = {};
    EXPECT_EQ(Manager->ClearIdle(), 70U);
}

TEST_F(AssetBudget, SharedReadOutlivesAttempt)
{
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 3, .Soft = {}}));
    auto& table = RecordTable::Of(*Manager);
    auto first = table.Begin(One);
    auto second = table.Begin(Three);
    ASSERT_TRUE(first && second);
    auto plan = table.Budget().Reserve({.Token = *first, .BlockBytes = 3});
    ASSERT_TRUE(plan);
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    const auto before = Io->Inspect().ReaderStarts;
    auto a = Io->Request(*Source, {.Owner = One}, task::Priority::kNormal, never, plan->get());
    ASSERT_TRUE(a);
    auto join = table.Budget().Reserve({.Token = *second});
    ASSERT_TRUE(join);
    auto b = Io->Request(*Source, {.Owner = One}, task::Priority::kNormal, never, join->get());
    ASSERT_TRUE(b);
    ASSERT_TRUE(Io->Cancel(*a));
    plan->reset();
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 3U);
    {
        const auto block = Io->Wait(*b, std::chrono::steady_clock::now() + std::chrono::seconds{5});
        ASSERT_TRUE(block);
        join->reset();
        EXPECT_EQ(Manager->Inspect().ReservedBytes, 3U);
        EXPECT_EQ(Manager->Inspect().PeakBytes, 3U);
        EXPECT_EQ(Io->Inspect().ReaderStarts - before, 1U);
        EXPECT_EQ(Io->ReservedBytes(), 3U);
    }
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetBudget, SoftCategoryBeforeLru)
{
    ASSERT_NO_FATAL_FAILURE(StartBudget(false, true));
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 10, .Soft = {{"Texture", 2}, {"Sample", 6}}}));
    ASSERT_TRUE(Install(One, 4));
    ASSERT_TRUE(Install(Three, 6));
    const auto stats = Manager->Inspect();
    EXPECT_EQ(stats.Categories.at("Sample"), 4U);
    EXPECT_EQ(stats.Categories.at("Texture"), 6U);
    EXPECT_EQ(Manager->TrimIdle(6), 6U);
    EXPECT_TRUE(Ref(One).IsValid(*Manager));
    EXPECT_TRUE(Manager->TryUnload(One));
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 0U);
}

TEST_F(AssetBudget, ClearCollectsReleasedBorrow)
{
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 10, .Soft = {}}));
    ASSERT_TRUE(Install(One, 6));
    auto borrow = Ref(One).Get(*Manager)->Borrow();
    ASSERT_TRUE(borrow);
    ASSERT_TRUE(Manager->TryUnload(One));
    EXPECT_EQ(Manager->Inspect().RetiredBytes, 6U);
    EXPECT_EQ(Manager->ClearIdle(), 0U);
    EXPECT_FALSE(Install(Three, 5));
    *borrow = {};
    EXPECT_EQ(Manager->ClearIdle(), 6U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 0U);
    EXPECT_TRUE(Install(Three, 5));
}

TEST_F(AssetBudget, CommitUsesActualResident)
{
    ASSERT_NO_FATAL_FAILURE(Open({100, 30, 130, {}}));
    ASSERT_TRUE(Install(One, 70));
    auto& table = RecordTable::Of(*Manager);
    const auto key = table.Begin(One);
    ASSERT_TRUE(key);
    auto ticket = table.Budget().Reserve({.Token = *key, .ResidentBytes = 60});
    ASSERT_TRUE(ticket);
    auto children = table.Capture(*key);
    auto value = Seed->Prepare(std::make_unique<BudgetValue>(20U), 20);
    ASSERT_TRUE(children && value);
    auto borrow = Ref(One).Get(*Manager)->Borrow();
    ASSERT_TRUE(borrow);
    EXPECT_FALSE(table.Budget().Recheck(*ticket));
    EXPECT_TRUE(table.Commit(*key, std::move(*value), std::move(*children), std::move(*ticket)));
    EXPECT_EQ(Manager->Inspect().PeakBytes, 130U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 90U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    EXPECT_EQ(Manager->Inspect().RetiredBytes, 70U);
    EXPECT_EQ((*borrow)->Bytes, 70U);
    *borrow = {};
    EXPECT_EQ(Manager->TrimIdle(20), 70U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, 20U);
}

TEST_F(AssetBudget, GrowBeforeDecodeAndFinalize)
{
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 10, .Soft = {}}));
    const auto* info = Source->FindProduct(One);
    auto lease = Loaders->Resolve(*info);
    ASSERT_TRUE(lease);
    // 独立 Dispatcher 提供固定输入，此处只核对 Loader 自身的分配。
    const auto request = Io->Request(*Source, {.Owner = One}, task::Priority::kNormal,
                                     [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(request);
    const auto input = Io->Wait(*request, std::chrono::steady_clock::now() + std::chrono::seconds{5});
    ASSERT_TRUE(input);
    const auto& observer = pg::test::Observer();
    const auto decodes = observer.Count(pg::test::Event::kDecodeAllocate);
    const auto finalizes = observer.Count(pg::test::Event::kFinalizeAllocate);
    {
        auto& table = RecordTable::Of(*Manager);
        const auto key = table.Begin(One);
        ASSERT_TRUE(key);
        auto ticket = table.Budget().Reserve({.Token = *key, .ResidentBytes = 4});
        ASSERT_TRUE(ticket);
        std::jthread worker{[&]
                            {
                                const auto decoded = lease->Decode(*info, *input, {}, ticket->get());
                                EXPECT_EQ(decoded, std::unexpected(MakeAssetError(AssetError::kLimitExceeded)));
                            }};
        worker.join();
        EXPECT_EQ(observer.Count(pg::test::Event::kDecodeAllocate), decodes);
        EXPECT_EQ(Manager->Inspect().ReservedBytes, 4U);
    }
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = 12, .Soft = {}}));
    {
        auto& table = RecordTable::Of(*Manager);
        const auto key = table.Begin(One);
        ASSERT_TRUE(key);
        auto ticket = table.Budget().Reserve({.Token = *key, .ResidentBytes = 4});
        ASSERT_TRUE(ticket);
        auto decoded = lease->Decode(*info, *input, {}, ticket->get());
        ASSERT_TRUE(decoded);
        EXPECT_EQ(Manager->Inspect().ReservedBytes, 12U);
        EXPECT_EQ(lease->Finalize(std::move(*decoded), {}, ticket->get()),
                  std::unexpected(MakeAssetError(AssetError::kLimitExceeded)));
        EXPECT_EQ(observer.Count(pg::test::Event::kFinalizeAllocate), finalizes);
    }
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    constexpr auto kPeak = sizeof(Sample) + sizeof(std::size_t);
    ASSERT_NO_FATAL_FAILURE(Open({.Resident = kPeak, .Soft = {}}));
    auto& table = RecordTable::Of(*Manager);
    const auto key = table.Begin(One);
    ASSERT_TRUE(key);
    auto ticket = table.Budget().Reserve({.Token = *key, .ResidentBytes = 4});
    ASSERT_TRUE(ticket);
    auto decoded = lease->Decode(*info, *input, {}, ticket->get());
    ASSERT_TRUE(decoded);
    auto prepared = lease->Finalize(std::move(*decoded), {}, ticket->get());
    ASSERT_TRUE(prepared);
    EXPECT_EQ(observer.Count(pg::test::Event::kFinalizeAllocate), finalizes + 1);
    ticket->reset();
    EXPECT_EQ(Manager->Inspect().ReservedBytes, kPeak);
    *prepared->Get<Sample>()->OnDestroy = [this, kPeak] { EXPECT_EQ(Manager->Inspect().ReservedBytes, kPeak); };
    std::jthread release{[value = std::move(*prepared)] { EXPECT_NE(value.Get<Sample>(), nullptr); }};
    release.join();
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}
} // namespace
} // namespace test
} // namespace pg::asset
