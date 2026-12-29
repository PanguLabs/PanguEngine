#include "AssetFixture.h"
#include "Fixtures/LoaderProvider.h"

#include <AssetLoader.h>
#include <AssetLoaderBridge.h>
#include <AssetSource.h>
#include <Deployment/AssetSourceAdapter.h>
#include <EngineHost.h>
#include <EngineHostTestAccess.h>
#include <HostOperation.h>
#include <HostServiceAccess.h>
#include <HostStartupConfig.h>
#include <IoDispatcher.h>
#include <LoaderRegistry.h>
#include <LogTypes.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleDiagnostics.h>
#include <ModuleError.h>
#include <ModuleManager.h>
#include <ModuleOperation.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <ScopeTestSupport.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>

namespace pg::asset::test
{
namespace
{
using engine::EngineHost;
using engine::detail::HostResourceAccess;
using pg::test::Event;
using pg::test::Observer;

static_assert(!std::is_copy_constructible_v<DecodedPayload>);
static_assert(!std::is_copy_constructible_v<PreparedPayload>);
static_assert(std::is_nothrow_move_assignable_v<PreparedPayload>);

constexpr module::DeclarationId kSecondFactory{.Bytes = {std::byte{0xb4}, std::byte{8}}};
const ProductInfo kSample = []
{
    ProductInfo product;
    product.Kind = "Sample";
    product.Encoding = "Recipe";
    product.EncodingVersion = 2;
    return product;
}();
const LoaderDeclaration kDeclaration{
    .Kind = "Sample",
    .Encoding = "Recipe",
    .MinVersion = 1,
    .MaxVersion = 2,
    .FactoryId = kLoaderFactory,
};
namespace other
{
struct Sample
{
    std::size_t Bytes{};
};
} // namespace other

module::ModuleLoadCandidate Candidate()
{
#ifdef PG_LOADER_PROVIDER_PATH
    return module::SharedModuleCandidate{.ExpectedId = kLoaderProviderId, .Path = PG_LOADER_PROVIDER_PATH};
#else
    return module::StaticModuleCandidate{QueryLoaderProvider};
#endif
}

Status Start(EngineHost& host, std::span<const module::QueryModuleFn> residents = {},
             std::span<const module::ModuleLoadCandidate> modules = {})
{
    engine::HostStartupConfig config;
    config.AdditionalResidentQueries = residents;
    config.Modules = modules;
    config.Logging.Enabled = log::OutputMask::kNone;
    engine::HostOperationReport report;
    return host.Start(config, report);
}

class ResidentLoader final : public LoaderOps
{
public:
    [[nodiscard]] Result<Footprint> Estimate(const ProductInfo& /*product*/) const noexcept override
    {
        return Footprint{};
    }
    [[nodiscard]] Result<DecodedPayload> Decode(const DecodeInput& /*input*/) const noexcept override
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kNotReady));
    }
    [[nodiscard]] Result<PreparedPayload> Finalize(DecodedPayload /*payload*/,
                                                   DependencyView /*children*/) const noexcept override
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kNotReady));
    }
};

Status Build(module::ScopeBuildContext& context) noexcept
{
    std::unique_ptr<LoaderOps> loader = std::make_unique<ResidentLoader>();
    if (const auto access = context.Own(std::move(loader)); !access)
    {
        return std::unexpected(access.error());
    }
    return {};
}

Status Missing(module::RegistrationContext& context) noexcept { return DeclareLoader(context, kDeclaration, {}); }

Status Duplicate(module::RegistrationContext& context) noexcept
{
    if (const auto first = DeclareLoader(context, kDeclaration, module::ScopeFactory(Build)); !first)
    {
        return first;
    }
    return DeclareLoader(context, kDeclaration, module::ScopeFactory(Build));
}

Status Overlap(module::RegistrationContext& context) noexcept
{
    return DeclareLoader(
        context,
        {.Kind = "Sample", .Encoding = "Recipe", .MinVersion = 2, .MaxVersion = 3, .FactoryId = kSecondFactory},
        module::ScopeFactory(Build));
}

Status MetadataOnly(module::RegistrationContext& context) noexcept
{
    return detail::DeclareLoaderData(context, kDeclaration);
}

Status ForeignFactory(module::RegistrationContext& context) noexcept
{
    return context.DeclareFactory(kLoaderFactory, service::Scope::kHost, module::ScopeFactory(Build));
}

Status WrongType(module::RegistrationContext& context) noexcept
{
    return DeclareLoader(context, kDeclaration,
                         module::ScopeFactory(
                             [](module::ScopeBuildContext& build) noexcept -> Status
                             {
                                 const auto access = build.Own(std::make_unique<int>());
                                 return access ? Status{} : Status{std::unexpected(access.error())};
                             }));
}

template <auto Register, unsigned Id = 1>
const module::ModuleDefinition* Resident() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xa9}, std::byte{Id}}},
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "ResidentLoader",
                .BuildIdentity = {},
            },
        .RegisterModule = Register,
    };
    return &kDefinition;
}

TEST(AssetLoader, DeclarationTransaction)
{
    for (const auto query : {Resident<Missing>, Resident<Duplicate>})
    {
        EngineHost failed;
        EXPECT_FALSE(Start(failed, std::array{query}));
        const auto declarations = failed.InspectDeclarations();
        ASSERT_TRUE(declarations);
        const auto visibleAfterFailure = declarations->size();
        EXPECT_EQ(visibleAfterFailure, 0U);
    }

    const std::array modules{Candidate()};
    EngineHost conflicting;
    ASSERT_TRUE(Start(conflicting, std::array{Resident<Overlap>}, modules));
    const auto overlap = app::BuildLoaderRegistry(conflicting);
    EXPECT_FALSE(overlap);
    EXPECT_EQ(overlap, std::unexpected(module::MakeModuleError(module::ModuleError::kDeclarationConflict)));

    EngineHost mismatched;
    ASSERT_TRUE(Start(mismatched, std::array{Resident<MetadataOnly>, Resident<ForeignFactory, 2>}));
    EXPECT_FALSE(app::BuildLoaderRegistry(mismatched));
    EngineHost wrongType;
    ASSERT_TRUE(Start(wrongType, std::array{Resident<WrongType>}));
    const auto rejected = app::BuildLoaderRegistry(wrongType);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error(), module::MakeModuleError(module::ModuleError::kTypeMismatch));

    EngineHost first;
    EngineHost second;
    ASSERT_TRUE(Start(first, {}, modules));
    ASSERT_TRUE(Start(second, {}, modules));
    const auto one = app::BuildLoaderRegistry(first);
    const auto two = app::BuildLoaderRegistry(second);
    ASSERT_TRUE(one && two);
    const auto starts = Observer().Count(Event::kStart);
    const auto firstLease = one->Resolve(kSample);
    const auto secondLease = two->Resolve(kSample);
    ASSERT_TRUE(firstLease && secondLease);
    const auto* firstInstance = firstLease->Instance();
    const auto* secondInstance = secondLease->Instance();
    EXPECT_NE(firstInstance, secondInstance);
    EXPECT_NE(firstLease->Handle().Domain, secondLease->Handle().Domain);
    auto candidate = kSample;
    candidate.EncodingVersion = 1;
    EXPECT_TRUE(one->Resolve(candidate));
    candidate.EncodingVersion = 3;
    EXPECT_FALSE(one->Resolve(candidate));
    candidate.EncodingVersion = 2;
    candidate.Encoding = "Other";
    EXPECT_FALSE(one->Resolve(candidate));
    candidate = kSample;
    candidate.Kind = "Unknown";
    EXPECT_FALSE(one->Resolve(candidate));
    const auto implicitModuleStarts = Observer().Count(Event::kStart) - starts;
    EXPECT_EQ(implicitModuleStarts, 0U);
}

TEST(AssetLoader, UnusedAndReloaded)
{
    Observer().Reset();
    EngineHost host;
    const std::array modules{Candidate()};
    ASSERT_TRUE(Start(host, {}, modules));
    const auto original = app::BuildLoaderRegistry(host);
    ASSERT_TRUE(original);
    auto& manager = *engine::detail::EngineHostTestAccess::Manager(host);
    const auto previous = HostResourceAccess::Find(host, kLoaderProviderId);
    ASSERT_TRUE(previous);
    module::ModuleOperationReport report;
    ASSERT_TRUE(manager.BeginUnload(*previous, report));
    EXPECT_FALSE(original->Resolve(kSample));
    ASSERT_TRUE(manager.TryFinishUnload(*previous, report));
    EXPECT_FALSE(HostResourceAccess::TryPin(host, kLoaderProviderId));
    const auto empty = app::BuildLoaderRegistry(host);
    ASSERT_TRUE(empty);
    EXPECT_FALSE(empty->Resolve(kSample));
    EXPECT_EQ(Observer().Count(Event::kStart), 1U);

    const auto loaded = manager.Load(modules, {}, report);
    ASSERT_TRUE(loaded);
    const auto next = loaded->Modules.front();
    ASSERT_NE(next, *previous);
    ASSERT_TRUE(manager.Register(next, report));
    EXPECT_FALSE(app::BuildLoaderRegistry(host));
    ASSERT_TRUE(manager.Activate(next, report));
    EXPECT_FALSE(HostResourceAccess::TryPin(host, kLoaderProviderId, *previous));
    EXPECT_TRUE(HostResourceAccess::TryPin(host, kLoaderProviderId));
    EXPECT_FALSE(original->Resolve(kSample));
    const auto current = app::BuildLoaderRegistry(host);
    ASSERT_TRUE(current);
    EXPECT_TRUE(current->Resolve(kSample));
    EXPECT_EQ(Observer().Count(Event::kStart), 2U);
    engine::HostOperationReport shutdown;
    ASSERT_TRUE(host.BeginShutdown(shutdown));
    EXPECT_FALSE(current->Resolve(kSample));
    ASSERT_TRUE(host.TryFinishShutdown(shutdown));
    EXPECT_FALSE(current->Resolve(kSample));
}

TEST(AssetLoader, PayloadPinsUntilWorkerDestruction)
{
    Observer().Reset();
    EngineHost host;
    const std::array modules{Candidate()};
    ASSERT_TRUE(Start(host, {}, modules));
    const auto registry = app::BuildLoaderRegistry(host);
    ASSERT_TRUE(registry);
    auto& manager = *engine::detail::EngineHostTestAccess::Manager(host);
    const auto owner = HostResourceAccess::Find(host, kLoaderProviderId);
    ASSERT_TRUE(owner);
    auto view = Bundle{}.Open();
    ASSERT_TRUE(view);
    const auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    const auto* product = source->FindKey("/Game/Action.input");
    ASSERT_NE(product, nullptr);
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    ASSERT_TRUE(tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 4});
    ASSERT_TRUE(dispatcher);
    const auto request = (*dispatcher)
                             ->Request(*source, {.Owner = product->Id}, task::Priority::kHigh,
                                       [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(request);
    const auto block = (*dispatcher)->Wait(*request, std::chrono::steady_clock::now() + std::chrono::seconds{5});
    ASSERT_TRUE(block);

    module::ModuleOperationReport report;
    std::optional<PreparedPayload> prepared;
    std::optional<PreparedPayload> replacement;
    {
        const auto lease = registry->Resolve(kSample);
        ASSERT_TRUE(lease);
        EXPECT_FALSE(manager.BeginUnload(*owner, report));
        const auto footprint = lease->Estimate(kSample);
        ASSERT_TRUE(footprint);
        EXPECT_EQ(footprint->ResidentBytes, sizeof(Sample));
        Result<DecodedPayload> data = std::unexpected(task::MakeTaskError(task::TaskError::kNoProgress));
        std::jthread worker(
            [&]
            {
                EXPECT_EQ(registry->Resolve(kSample),
                          std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread)));
                std::stop_source stop;
                stop.request_stop();
                EXPECT_FALSE(lease->Decode(kSample, *block, stop.get_token()));
                data = lease->Decode(kSample, *block, {});
            });
        worker.join();
        ASSERT_TRUE(data);
        auto result = lease->Finalize(std::move(*data), {});
        ASSERT_TRUE(result);
        EXPECT_EQ(result->Get<other::Sample>(), nullptr);
        ASSERT_NE(result->Get<Sample>(), nullptr);
        EXPECT_EQ(result->Get<Sample>()->Bytes, 4U);
        const auto second = registry->Resolve(kSample);
        ASSERT_TRUE(second);
        auto foreign = lease->Decode(kSample, *block, {});
        ASSERT_TRUE(foreign);
        EXPECT_FALSE(second->Finalize(std::move(*foreign), {}));
        auto decoded = second->Decode(kSample, *block, {});
        ASSERT_TRUE(decoded);
        const std::array children{DependencyPayload{.Id = product->Id, .Payload = *result}};
        auto otherResult = second->Finalize(std::move(*decoded), children);
        ASSERT_TRUE(otherResult);
        replacement.emplace(std::move(*otherResult));
        *result->Get<Sample>()->OnDestroy = [&]
        {
            // 第二份载荷也持有 Pin，回归时不会在提供方析构栈上触发原生释放。
            ASSERT_FALSE(manager.TryFinishUnload(*owner, report));
            ASSERT_GT(report.WaitReasonCount, 0U);
            const auto& reason = report.WaitReasons.at(report.WaitReasonCount - 1);
            EXPECT_EQ(reason.Kind, module::ModuleWaitKind::kModulePin);
            EXPECT_EQ(reason.Count, 2U);
        };
        prepared.emplace(std::move(*result));
    }
    ASSERT_TRUE(manager.BeginUnload(*owner, report));
    prepared = std::move(replacement);
    EXPECT_EQ(Observer().Count(Event::kDeleterDestroy), 1U);
    ASSERT_FALSE(manager.TryFinishUnload(*owner, report));
    ASSERT_GT(report.WaitReasonCount, 0U);
    EXPECT_EQ(report.WaitReasons.at(report.WaitReasonCount - 1).Kind, module::ModuleWaitKind::kModulePin);
    EXPECT_FALSE(registry->Resolve(kSample));
    EXPECT_EQ(report.WaitReasons.at(report.WaitReasonCount - 1).Count, 1U);
    std::jthread release([&] { prepared.reset(); });
    release.join();
    EXPECT_EQ(Observer().Count(Event::kDeleterDestroy), 2U);
    ASSERT_TRUE(manager.TryFinishUnload(*owner, report));
#ifdef PG_LOADER_PROVIDER_PATH
    EXPECT_EQ(Observer().NativeUnloadCount(), 1U);
#endif
}
} // namespace
} // namespace pg::asset::test
