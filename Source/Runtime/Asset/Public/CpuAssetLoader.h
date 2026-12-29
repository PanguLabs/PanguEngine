#pragma once
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <ModuleDeclaration.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace pg::asset
{
// 仅用于解码值可直接移入常驻载荷的 CPU 产品。整个解码过程先按领域上界预留，提交时按实际占用结算。
template <class T, class Codec>
class CpuAssetLoader final : public LoaderOps
{
public:
    [[nodiscard]] bool BindsPayloads() const noexcept override
    {
        return requires(T& value, DependencyView children) { Codec::Bind(value, children); };
    }
    [[nodiscard]] Result<Footprint> Estimate(const ProductInfo& product) const noexcept override
    {
        if (product.Kind != AssetType<T>::kKind || product.EncodingVersion != 1 || product.Id.SubId != 0)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        return Codec::Estimate(product);
    }

    [[nodiscard]] Result<DecodedPayload> Decode(const DecodeInput& input) const noexcept override
    {
        const auto peak = Estimate(input.Product());
        if (!peak)
        {
            return std::unexpected(peak.error());
        }
        if (input.Block().View().size() != input.Product().BlockSize)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        if (auto status = input.Grow(*peak); !status)
        {
            return std::unexpected(status.error());
        }
        auto value = Codec::Read(input);
        if (!value)
        {
            return std::unexpected(value.error());
        }
        const auto actual = Codec::Size(*value);
        if (actual > peak->ResidentBytes)
        {
            return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
        }
        return input.Decoded(std::make_unique<T>(std::move(*value)), actual);
    }

    [[nodiscard]] Result<PreparedPayload> Finalize(DecodedPayload payload,
                                                   DependencyView children) const noexcept override
    {
        auto* value = payload.Get<T>();
        if (value == nullptr)
        {
            return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
        }
        if (auto status = payload.Grow({.ResidentBytes = payload.Size(), .ScratchBytes = sizeof(T)}); !status)
        {
            return std::unexpected(status.error());
        }
        if constexpr (requires { Codec::Bind(*value, children); })
        {
            if (auto bound = Codec::Bind(*value, children); !bound)
            {
                return std::unexpected(bound.error());
            }
        }
        // 管理器将去重的 Hard 子版本与父载荷共同提交，返回的对象无需持有其他记录的句柄。
        return payload.Prepare(std::make_unique<T>(std::move(*value)), payload.Size());
    }
};

template <class T, class Codec>
[[nodiscard]] Status DeclareCpuLoader(module::RegistrationContext& context, module::DeclarationId factory,
                                      std::string_view encoding) noexcept
{
    return DeclareLoader(context,
                         {
                             .Kind = std::string{AssetType<T>::kKind},
                             .Encoding = std::string{encoding},
                             .MinVersion = 1,
                             .MaxVersion = 1,
                             .FactoryId = factory,
                         },
                         module::ScopeFactory(
                             [](module::ScopeBuildContext& build) noexcept -> Status
                             {
                                 std::unique_ptr<LoaderOps> instance = std::make_unique<CpuAssetLoader<T, Codec>>();
                                 const auto access = build.Own(std::move(instance));
                                 if (!access)
                                 {
                                     return std::unexpected(access.error());
                                 }
                                 return {};
                             }));
}
} // namespace pg::asset
