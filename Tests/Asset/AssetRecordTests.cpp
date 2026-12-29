#include "AssetFixture.h"
#include "Fixtures/LoaderProvider.h"
#include "RecordFixture.h"
#include <BudgetLedger.h>

#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <IoDispatcher.h>
#include <LoaderRegistry.h>
#include <Payload.h>
#include <RecordTable.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

namespace pg::asset
{
namespace
{
namespace other
{
struct Sample
{
};
} // namespace other
} // namespace
template <>
struct AssetType<test::Sample>
{
    static constexpr std::string_view kKind = "Sample";
};
template <>
struct AssetType<other::Sample> : AssetType<test::Sample>
{
};
template <>
struct AssetType<int>
{
    static constexpr std::string_view kKind = "Other";
};
namespace test
{
namespace
{
using detail::RecordState;
using detail::RecordTable;
using Ref = AssetRef<Sample>;
using Handle = AssetHandle<Sample>;
using Borrow = AssetBorrow<Sample>;
using Weak = AssetWeakHandle<Sample>;

static_assert(std::is_copy_constructible_v<Ref> && std::is_copy_assignable_v<Ref>);
static_assert(std::is_copy_constructible_v<Weak> && std::is_copy_assignable_v<Weak>);
static_assert(!std::is_copy_constructible_v<Handle> && !std::is_copy_assignable_v<Handle>);
static_assert(!std::is_copy_constructible_v<Borrow> && !std::is_copy_assignable_v<Borrow>);
static_assert(std::is_nothrow_move_constructible_v<Handle> && std::is_nothrow_move_assignable_v<Handle>);
static_assert(std::is_nothrow_move_constructible_v<Borrow> && std::is_nothrow_move_assignable_v<Borrow>);
static_assert(std::is_same_v<decltype(*std::declval<const Borrow&>()), const Sample&>);

struct AssetRecord : RecordFixture
{
    std::unique_ptr<AssetManager> First;
    std::unique_ptr<AssetManager> Second;

protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(Start());
        auto first = Create(1);
        auto second = Create(2);
        ASSERT_TRUE(first && second);
        First = std::move(*first);
        Second = std::move(*second);
    }

    Result<std::unique_ptr<AssetManager>> Create(std::uint64_t domain) const
    {
        return AssetManager::Create({
            .Source = *Source,
            .Domain = domain,
            .Limits = {.Resident = 1024, .ReplacementExtra = 256, .Hard = 1280, .Soft = {}},
            .Loaders = Loaders,
            .Scheduler = *Tasks,
            .Types = {AssetTypeRegistration::For<Sample>()},
        });
    }

    void Install(AssetManager& manager, ProductId id, std::function<void()> onDestroy = {},
                 const std::function<void()>& beforeCommit = {}, Status expected = {}) const
    {
        auto& table = RecordTable::Of(manager);
        const auto token = table.Begin(id);
        ASSERT_TRUE(token);
        const auto* product = Source->FindProduct(id);
        ASSERT_NE(product, nullptr);
        auto lease = Loaders->Resolve(*product);
        ASSERT_TRUE(lease);
        const auto estimate = lease->Estimate(*product);
        ASSERT_TRUE(estimate);
        auto ticket = table.Budget().Reserve({
            .Token = *token,
            .ResidentBytes = estimate->ResidentBytes,
            .ScratchBytes = estimate->ScratchBytes,
            .BlockBytes = Source->FindChunk({.Owner = id})->Size,
        });
        ASSERT_TRUE(ticket);
        auto request = Io->Request(
            *Source, {.Owner = id}, task::Priority::kNormal, [](Result<BlockLease>) noexcept { ADD_FAILURE(); },
            ticket->get());
        ASSERT_TRUE(request);
        auto block = Io->Wait(*request, std::chrono::steady_clock::now() + std::chrono::seconds{5});
        ASSERT_TRUE(block);
        auto decoded = lease->Decode(*product, std::move(*block), {}, ticket->get());
        ASSERT_TRUE(decoded);
        auto children = table.Capture(*token);
        ASSERT_TRUE(children);
        auto prepared = lease->Finalize(std::move(*decoded), children->View(), ticket->get());
        ASSERT_TRUE(prepared);
        ASSERT_NE(prepared->Get<Sample>(), nullptr);
        *prepared->Get<Sample>()->OnDestroy = std::move(onDestroy);
        if (beforeCommit)
        {
            ASSERT_NO_FATAL_FAILURE(beforeCommit());
        }
        ASSERT_EQ(table.Commit(*token, std::move(*prepared), std::move(*children), std::move(*ticket)), expected);
    }
};

TEST_F(AssetRecord, IdentityAndLifetime)
{
    auto& manager = *First;
    auto& table = RecordTable::Of(manager);
    const Ref empty;
    const Ref unloaded(Main);
    const Ref one(One);
    const Ref three(Three);
    const auto initialReads = Files.Pack->Reads;
    EXPECT_TRUE(empty.IsNull());
    EXPECT_FALSE(empty.IsPending(manager));
    EXPECT_TRUE(unloaded.IsPending(manager));
    EXPECT_FALSE(unloaded.IsValid(manager));
    EXPECT_FALSE(*unloaded.Get(manager));
    EXPECT_FALSE(*empty.Get(manager));
    EXPECT_EQ(AssetRef<other::Sample>(One).Get(manager), std::unexpected(MakeAssetError(AssetError::kTypeMismatch)));
    EXPECT_EQ(AssetRef<int>(One).Get(manager), std::unexpected(MakeAssetError(AssetError::kTypeMismatch)));
    EXPECT_FALSE(Create(0));
    EXPECT_EQ(table.Inspect(Main).State, RecordState::kUnloaded);
    const auto loading = table.Begin(Main);
    ASSERT_TRUE(loading);
    EXPECT_EQ(table.Inspect(Main).State, RecordState::kLoading);
    EXPECT_FALSE(table.Capture(*loading));
    ASSERT_TRUE(table.Fail(*loading));
    EXPECT_EQ(table.Inspect(Main).State, RecordState::kFailed);
    EXPECT_TRUE(unloaded.IsPending(manager));
    EXPECT_EQ(Files.Pack->Reads, initialReads);
    ASSERT_NO_FATAL_FAILURE(Install(manager, One));
    ASSERT_NO_FATAL_FAILURE(Install(manager, Main));
    ASSERT_NO_FATAL_FAILURE(Install(manager, Three));
    const auto liveProducts = table.LiveProducts();
    EXPECT_EQ(liveProducts, 3U);
    const auto firstRevision = table.Inspect(Main).Revision;
    EXPECT_EQ(firstRevision, 1U);
    EXPECT_EQ(table.Inspect(One).Dependencies, 1U);
    EXPECT_FALSE(table.Retire(One));
    const auto reads = Files.Pack->Reads;
    auto copy = unloaded;
    EXPECT_TRUE(copy.IsValid(manager));
    EXPECT_EQ(table.Inspect(Main).State, RecordState::kIdle);
    auto main = copy.Get(manager);
    ASSERT_TRUE(main && *main);
    EXPECT_EQ(table.Inspect(Main).State, RecordState::kReady);
    auto share = main->Share();
    ASSERT_TRUE(share && *share);
    EXPECT_EQ(table.Inspect(Main).External, 2U);
    EXPECT_EQ((*share->Borrow())->Bytes, 4U);
    EXPECT_EQ((*one.Get(manager)->Borrow())->Bytes, 3U);
    EXPECT_EQ((*three.Get(manager)->Borrow())->Bytes, 5U);
    EXPECT_FALSE(AssetRef<other::Sample>(One).Get(manager));
    EXPECT_FALSE(*copy.Get(*Second));
    EXPECT_EQ(copy, unloaded);
    EXPECT_EQ(std::hash<Ref>{}(copy), std::hash<Ref>{}(unloaded));
    copy.ResetWeakPtr();
    EXPECT_EQ(copy.GetProductId(), Main);
    EXPECT_TRUE(*copy.Get(manager));
    copy.Reset();
    EXPECT_TRUE(copy.IsNull());
    EXPECT_FALSE(table.Retire(Main));
    unsigned readsFromQueries{};
    for (const auto& [name, count] : Files.Pack->Reads)
    {
        readsFromQueries += count - (reads.contains(name) ? reads.at(name) : 0U);
    }
    EXPECT_EQ(readsFromQueries, 0U);
    ASSERT_NO_FATAL_FAILURE(Install(*Second, One));
    auto first = one.Get(manager);
    auto second = one.Get(*Second);
    ASSERT_TRUE(first && second && *first && *second);
    EXPECT_NE(&**first->Borrow(), &**second->Borrow());
    EXPECT_EQ(&**one.Get(manager)->Borrow(), &**first->Borrow());
}

TEST_F(AssetRecord, BorrowKeepsExactDependencies)
{
    auto& table = RecordTable::Of(*First);
    const auto destroyed = std::make_shared<unsigned>();
    ASSERT_NO_FATAL_FAILURE(Install(*First, One, [destroyed] { ++*destroyed; }));
    ASSERT_NO_FATAL_FAILURE(Install(*First, Main, [destroyed] { EXPECT_EQ(*destroyed, 0U); }));
    auto parent = Ref(Main).Get(*First);
    ASSERT_TRUE(parent && *parent);
    const auto weak = parent->Weak();
    auto old = parent->Borrow();
    ASSERT_TRUE(old);
    const auto original = table.Inspect(Main);
    ASSERT_NO_FATAL_FAILURE(Install(*First, One));
    ASSERT_NO_FATAL_FAILURE(Install(*First, Main));
    EXPECT_EQ(table.Inspect(Main).Generation, original.Generation);
    EXPECT_EQ(table.Inspect(Main).Revision, 2U);
    const auto current = weak.Lock();
    ASSERT_TRUE(current && *current);
    EXPECT_NE(old->Get(), current->Borrow()->Get());
    EXPECT_EQ(parent->Borrow()->Get(), current->Borrow()->Get());
    EXPECT_EQ(table.Inspect(One).Dependencies, 2U);
    ASSERT_TRUE(table.Collect());
    EXPECT_EQ(*destroyed, 0U);
    *old = {};
    ASSERT_TRUE(table.Collect());
    EXPECT_EQ(*destroyed, 1U);
    EXPECT_EQ(table.Inspect(One).Dependencies, 1U);
}

TEST_F(AssetRecord, RejectedParentKeepsChildThroughReentrantCollection)
{
    struct Destructions
    {
        unsigned Parent{};
        unsigned Child{};
    };
    auto& table = RecordTable::Of(*First);
    const auto destroyed = std::make_shared<Destructions>();
    ASSERT_NO_FATAL_FAILURE(Install(*First, One, [destroyed] { ++destroyed->Child; }));
    const auto destroyParent = [destroyed, &table, child = One]
    {
        ++destroyed->Parent;
        ASSERT_TRUE(table.Collect());
        EXPECT_EQ(destroyed->Child, 0U);
        EXPECT_EQ(table.Inspect(child).Dependencies, 1U);
    };
    const auto replaceChild = [this] { Install(*First, One); };
    ASSERT_NO_FATAL_FAILURE(Install(*First, Main, destroyParent, replaceChild,
                                    std::unexpected(MakeAssetError(AssetError::kInvalidHandle))));
    EXPECT_EQ(destroyed->Parent, 1U);
    EXPECT_EQ(destroyed->Child, 0U);
    EXPECT_EQ(table.Inspect(Main).Revision, 0U);
    EXPECT_EQ(table.Inspect(One).Revision, 2U);
    EXPECT_EQ(table.Inspect(One).Dependencies, 0U);
    ASSERT_TRUE(table.Collect());
    EXPECT_EQ(destroyed->Child, 1U);
}

TEST_F(AssetRecord, WeakPromotionRace)
{
    auto& table = RecordTable::Of(*First);
    const Ref ref(Three);
    const auto host = std::this_thread::get_id();
    const auto destroyed = std::make_shared<unsigned>();
    ASSERT_NO_FATAL_FAILURE(Install(*First, Three,
                                    [destroyed, host, &table, id = Three]
                                    {
                                        EXPECT_EQ(host, std::this_thread::get_id());
                                        EXPECT_EQ(table.Inspect(id).State, RecordState::kIdle);
                                        ++*destroyed;
                                    }));
    const auto original = table.Inspect(Three);
    const auto retiredGeneration = original.Generation;
    auto handle = ref.Get(*First);
    ASSERT_TRUE(handle && *handle);
    const auto weak = handle->Weak();
    auto frame = handle->Borrow();
    ASSERT_TRUE(frame);
    *handle = {};
    EXPECT_EQ(table.Inspect(Three).State, RecordState::kIdle);
    std::barrier barrier{2};
    std::jthread worker{[&, borrow = std::move(*frame), old = weak]
                        {
                            auto held = old.Lock();
                            EXPECT_TRUE(held && *held);
                            barrier.arrive_and_wait();
                            barrier.arrive_and_wait();
                            if (held)
                            {
                                *held = {};
                            }
                            barrier.arrive_and_wait();
                            barrier.arrive_and_wait();
                            auto stale = old.Lock();
                            EXPECT_TRUE(stale);
                            const bool stalePromoted = stale && static_cast<bool>(*stale);
                            EXPECT_FALSE(stalePromoted);
                            EXPECT_EQ(borrow->Bytes, 5U);
                            EXPECT_TRUE(ref.IsValid(*First));
                        }};
    barrier.arrive_and_wait();
    EXPECT_FALSE(table.Retire(Three));
    barrier.arrive_and_wait();
    barrier.arrive_and_wait();
    EXPECT_TRUE(table.Retire(Three));
    EXPECT_FALSE(*weak.Lock());
    EXPECT_TRUE(ref.IsPending(*First));
    Install(*First, Three);
    const auto current = table.Inspect(Three);
    EXPECT_EQ(original.Slot, current.Slot);
    const auto currentGeneration = current.Generation;
    EXPECT_NE(currentGeneration, retiredGeneration);
    EXPECT_TRUE(table.Collect());
    EXPECT_EQ(*destroyed, 0U);
    barrier.arrive_and_wait();
    worker.join();
    EXPECT_EQ(*destroyed, 0U);
    EXPECT_TRUE(table.Collect());
    EXPECT_EQ(*destroyed, 1U);
    const auto newer = ref.Get(*First)->Weak();
    First.reset();
    EXPECT_EQ(newer.Lock(), std::unexpected(MakeAssetError(AssetError::kClosed)));
    EXPECT_EQ(weak.Lock(), std::unexpected(MakeAssetError(AssetError::kClosed)));
    EXPECT_TRUE(ref.IsPending(*Second));
}
} // namespace
} // namespace test
} // namespace pg::asset
