#include "LoaderProvider.h"

#include <AssetError.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeTestSupport.h>
#include <cstddef>
#include <expected>
#include <memory>
#include <utility>

namespace pg::asset::test
{
Sample::~Sample()
{
    if (*OnDestroy)
    {
        (*OnDestroy)();
    }
    pg::test::Observer().Record(pg::test::Event::kDeleterDestroy);
}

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

class SampleLoader final : public LoaderOps
{
public:
    ~SampleLoader() override { pg::test::Observer().Record(pg::test::Event::kProviderDestroy); }
    SampleLoader() = default;
    SampleLoader(const SampleLoader&) = delete;
    SampleLoader& operator=(const SampleLoader&) = delete;
    SampleLoader(SampleLoader&&) = delete;
    SampleLoader& operator=(SampleLoader&&) = delete;
    [[nodiscard]] Result<Footprint> Estimate(const ProductInfo& /*product*/) const noexcept override
    {
        return Footprint{.ResidentBytes = sizeof(Sample), .ScratchBytes = sizeof(std::size_t)};
    }
    [[nodiscard]] Result<DecodedPayload> Decode(const DecodeInput& input) const noexcept override
    {
        if (input.Stop().stop_requested())
        {
            return std::unexpected(MakeAssetError(AssetError::kReadFailed));
        }
        if (auto result = input.Grow({.ScratchBytes = sizeof(std::size_t)}); !result)
        {
            return std::unexpected(result.error());
        }
        pg::test::Observer().Record(pg::test::Event::kDecodeAllocate);
        const auto options = pg::test::Observer().SharedOptions();
        if (options.LoaderEvent != nullptr)
        {
            options.LoaderEvent(options.LoaderContext, pg::test::Event::kDecodeAllocate);
        }
        if (options.FailDecode)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        if (!input.Product().Tags.empty() && input.Product().Tags.front() == "ExtraHard")
        {
            if (auto result = input.RequireDependency(0, input.Product().Id, "Sample", LoadPolicy::kHard); !result)
            {
                return std::unexpected(result.error());
            }
        }
        return input.Decoded(std::make_unique<std::size_t>(input.Block().View().size()), sizeof(std::size_t));
    }
    [[nodiscard]] Result<PreparedPayload> Finalize(DecodedPayload payload,
                                                   DependencyView children) const noexcept override
    {
        const auto* count = payload.Get<std::size_t>();
        if (count == nullptr)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        if (auto result = payload.Grow({.ResidentBytes = sizeof(Sample)}); !result)
        {
            return std::unexpected(result.error());
        }
        pg::test::Observer().Record(pg::test::Event::kFinalizeAllocate);
        auto sample = std::make_unique<Sample>();
        const auto options = pg::test::Observer().SharedOptions();
        if (options.LoaderEvent != nullptr)
        {
            options.LoaderEvent(options.LoaderContext, pg::test::Event::kFinalizeAllocate);
        }
        sample->Bytes = *count;
        for (const auto& child : children)
        {
            if (child.Payload.get().Get<Sample>() == nullptr)
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
            }
        }
        return payload.Prepare(std::move(sample), sizeof(Sample));
    }
};

Status Register(module::RegistrationContext& context) noexcept
{
    pg::test::Observer().Record(pg::test::Event::kRegister);
    return DeclareLoader(
        context,
        {.Kind = "Sample", .Encoding = "Recipe", .MinVersion = 1, .MaxVersion = 2, .FactoryId = kLoaderFactory},
        module::ScopeFactory(
            [](module::ScopeBuildContext& build) noexcept -> Status
            {
                pg::test::Observer().Record(pg::test::Event::kStart);
                std::unique_ptr<LoaderOps> instance = std::make_unique<SampleLoader>();
                if (const auto access = build.Own(std::move(instance)); !access)
                {
                    return std::unexpected(access.error());
                }
                return {};
            }));
}
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kLoaderProviderId,
            .Version = {.Major = 1},
            .Dependencies = {},
            .DisplayName = "LoaderProvider",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace
const module::ModuleDefinition* QueryLoaderProvider() noexcept { return &kDefinition; }
} // namespace pg::asset::test
