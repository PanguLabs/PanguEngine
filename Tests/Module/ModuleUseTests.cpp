#include "ResourceAccessFixture.h"
#ifdef PG_TEST_MODULAR
#include "ResourceAccessFixturePath.h"
#endif

#include <ModuleBuiltin.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleError.h>
#include <ModuleHandle.h>
#include <ModuleIdentity.h>
#include <ModuleManager.h>
#include <ModuleOperation.h>
#include <ModuleUse.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace pg::module
{
namespace
{
ModuleLoadCandidate Candidate()
{
#ifdef PG_TEST_MODULAR
    return SharedModuleCandidate{
        .ExpectedId = test::resource_access::kModuleId,
        .Path = test::resource_access::kFixturePath,
    };
#else
    return StaticModuleCandidate{test::QueryResourceAccessFixture};
#endif
}

TEST(ModuleUse, Admission)
{
    static_assert(!std::is_copy_constructible_v<ModuleUse>);
    static_assert(!std::is_copy_assignable_v<ModuleUse>);
    RegistrationScope declarations;
    ModuleOperationReport report;
    auto created = ModuleManager::Create(declarations, BuiltinResidentQueries(), {}, report);
    ASSERT_TRUE(created);
    auto& manager = *created;
    const std::array candidates{Candidate()};
    auto loaded = manager.Load(candidates, {}, report);
    ASSERT_TRUE(loaded);
    const auto handle = loaded->Modules.front();
    EXPECT_FALSE(manager.AcquireUse(handle));
    ASSERT_TRUE(manager.Register(handle, report));
    EXPECT_FALSE(manager.AcquireUse(handle));
    ASSERT_TRUE(manager.Activate(handle, report));
    auto first = manager.AcquireUse(handle);
    auto second = manager.AcquireUse(handle);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    ModuleUse moved(std::move(*first));
    EXPECT_FALSE(manager.BeginUnload(handle, report));
    EXPECT_EQ(report.PrimaryError, MakeModuleError(ModuleError::kDependencyInUse));
    EXPECT_EQ(manager.Inspect(handle)->State, ModuleState::kActive);
    auto pin = manager.TryPinForBusiness(handle);
    ASSERT_TRUE(pin);
    moved = std::move(*second);
    EXPECT_FALSE(manager.BeginUnload(handle, report));
    EXPECT_EQ(report.PrimaryError, MakeModuleError(ModuleError::kDependencyInUse));
    std::thread releaser([](ModuleUse use) { use.Release(); }, std::move(moved));
    releaser.join();
    ASSERT_TRUE(manager.BeginUnload(handle, report));
    EXPECT_FALSE(manager.AcquireUse(handle));
    EXPECT_FALSE(manager.TryFinishUnload(handle, report));
    EXPECT_EQ(report.CleanupError, MakeModuleError(ModuleError::kBusy));
    EXPECT_TRUE(declarations.Declarations().empty());
    pin->Release();
    ASSERT_TRUE(manager.TryFinishUnload(handle, report));
    EXPECT_FALSE(manager.AcquireUse(handle));

    loaded = manager.Load(candidates, {}, report);
    ASSERT_TRUE(loaded);
    const auto replacement = loaded->Modules.front();
    ASSERT_TRUE(manager.Register(replacement, report));
    ASSERT_TRUE(manager.Activate(replacement, report));
    EXPECT_FALSE(manager.AcquireUse(handle));
    const auto resident = manager.RegistrationOrder().front();
    ASSERT_TRUE(manager.Register(resident, report));
    ASSERT_TRUE(manager.Activate(resident, report));
    auto residentUse = manager.AcquireUse(resident);
    ASSERT_TRUE(residentUse);
    EXPECT_FALSE(manager.BeginUnload(resident, report));
    EXPECT_EQ(report.PrimaryError, MakeModuleError(ModuleError::kResidentModule));
    auto held = manager.AcquireUse(replacement);
    ASSERT_TRUE(held);
    ASSERT_TRUE(manager.BeginShutdown(report));
    EXPECT_FALSE(manager.AcquireUse(replacement));
    EXPECT_FALSE(manager.TryFinishShutdown(report));
    EXPECT_EQ(report.CleanupError, MakeModuleError(ModuleError::kBusy));
    EXPECT_FALSE(declarations.Declarations().empty());
    held->Release();
    EXPECT_FALSE(manager.TryFinishShutdown(report));
    EXPECT_EQ(report.CleanupError, MakeModuleError(ModuleError::kBusy));
    EXPECT_FALSE(manager.Inspect(replacement));
    residentUse->Release();
    ASSERT_TRUE(manager.TryFinishShutdown(report));
    EXPECT_TRUE(declarations.Declarations().empty());
}

constexpr ModuleId kTestModule{.Bytes = {std::byte{0xaa}}};
constexpr DeclarationId kDataKind{.Bytes = {std::byte{0xbb}}};
enum class Batch : std::uint8_t
{
    kFull,
    kOverflow,
    kConflict,
    kInvalidKind,
};

template <Batch Mode>
const ModuleDefinition* QueryDeclarations() noexcept
{
    static constexpr ModuleDefinition kDefinition{
        .Descriptor = {.Id = kTestModule, .Dependencies = {}, .DisplayName = {}, .BuildIdentity = {}},
        .RegisterModule = [](RegistrationContext& context) noexcept -> Status
        {
            constexpr std::size_t kCount = Mode == Batch::kOverflow ? 257 : 256;
            for (std::size_t index = 1; index <= kCount; ++index)
            {
                const DeclarationId id{
                    .Bytes = {static_cast<std::byte>(index & 255U), static_cast<std::byte>(index >> 8U)},
                };
                std::array bytes{std::byte{42}};
                const auto declared = context.DeclareData(id, kDataKind, bytes, "data");
                bytes.front() = std::byte{};
                if (!declared)
                {
                    // 调用方忽略错误时，注册仍须由事务锁存的首错回滚。
                    return {};
                }
                if constexpr (Mode == Batch::kConflict)
                {
                    return context.Declare(id, "duplicate");
                }
                if constexpr (Mode == Batch::kInvalidKind)
                {
                    const DeclarationId another{.Bytes = {std::byte{2}}};
                    return context.DeclareData(another, DeclarationId(), bytes, "invalid");
                }
            }
            return {};
        },
    };
    return &kDefinition;
}

TEST(ModuleUse, DeclarationTransaction)
{
    struct Case
    {
        QueryModuleFn Query{};
        std::optional<ModuleError> Error;
    };
    constexpr std::array kCases{
        Case{.Query = QueryDeclarations<Batch::kFull>, .Error = std::nullopt},
        Case{.Query = QueryDeclarations<Batch::kOverflow>, .Error = ModuleError::kLimitExceeded},
        Case{.Query = QueryDeclarations<Batch::kConflict>, .Error = ModuleError::kDeclarationConflict},
        Case{.Query = QueryDeclarations<Batch::kInvalidKind>, .Error = ModuleError::kInvalidDeclaration},
    };
    RegistrationScope declarations;
    ModuleOperationReport report;
    for (const auto& entry : kCases)
    {
        const auto residents = BuiltinResidentQueries();
        std::vector<QueryModuleFn> catalog(residents.begin(), residents.end());
        catalog.push_back(entry.Query);
        auto manager = ModuleManager::Create(declarations, catalog, {}, report);
        ASSERT_TRUE(manager);
        const auto handle = manager->Find(kTestModule).value_or(ModuleHandle{});
        ASSERT_TRUE(handle.IsValid());
        const auto status = manager->Register(handle, report);
        if (!entry.Error)
        {
            ASSERT_TRUE(status);
            ASSERT_EQ(declarations.Declarations().size(), 256U);
            const auto snapshot = declarations.Declarations().back();
            ASSERT_TRUE(manager->BeginShutdown(report));
            ASSERT_TRUE(manager->TryFinishShutdown(report));
            EXPECT_EQ(snapshot.Kind, kDataKind);
            EXPECT_EQ(snapshot.Data, std::vector{std::byte{42}});
        }
        else
        {
            ASSERT_FALSE(status);
            EXPECT_EQ(status.error(), MakeModuleError(*entry.Error));
        }
        EXPECT_TRUE(declarations.Declarations().empty());
    }
}
} // namespace
} // namespace pg::module
