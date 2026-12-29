#pragma once

#include <AssetLoader.h>
#include <AssetSource.h>
#include <ModuleCodePin.h>
#include <ModuleHandle.h>
#include <ModuleIdentity.h>
#include <ModuleUse.h>
#include <PanguAssetExport.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

namespace pg::asset
{
namespace detail
{
[[nodiscard]] PG_ASSET_API Status DeclareLoaderData(module::RegistrationContext& context,
                                                    const LoaderDeclaration& declaration) noexcept;

struct Charge;
struct LoaderBinding
{
    module::ModuleId Owner;
    module::ModuleHandle Handle;
    module::ScopeAccess<LoaderOps> Access;
};
} // namespace detail

class PG_ASSET_API LoaderLease final
{
public:
    LoaderLease(const detail::LoaderBinding& binding, module::ModuleUse use, module::ModuleCodePin pin,
                module::ScopeBorrow<LoaderOps> borrow);
    ~LoaderLease() = default;
    LoaderLease(const LoaderLease&) = delete;
    LoaderLease& operator=(const LoaderLease&) = delete;
    LoaderLease(LoaderLease&&) noexcept = default;
    LoaderLease& operator=(LoaderLease&& other) noexcept;

    [[nodiscard]] module::ModuleId Owner() const noexcept { return Provider; }
    [[nodiscard]] module::ModuleHandle Handle() const noexcept { return Generation; }
    [[nodiscard]] const LoaderOps* Instance() const noexcept { return Borrow.Get(); }
    [[nodiscard]] Result<Footprint> Estimate(const ProductInfo& product) const noexcept;
    [[nodiscard]] Result<DecodedPayload> Decode(const ProductInfo& product, BlockLease block, std::stop_token stop,
                                                const detail::Charge* ticket = nullptr) const noexcept;
    [[nodiscard]] Result<PreparedPayload> Finalize(DecodedPayload payload, DependencyView children,
                                                   const detail::Charge* ticket = nullptr) const noexcept;

private:
    module::ModuleId Provider;
    module::ModuleHandle Generation;
    std::shared_ptr<const module::ModuleCodePin> Pin;
    module::ModuleUse Use;
    module::ScopeBorrow<LoaderOps> Borrow;
};

// 只保留宿主提供的受控查询与 ScopeAccess。宿主必须活过注册表；仅宿主线程可解析新租约。
class PG_ASSET_API LoaderRegistry final
{
public:
    using Bind = std::function<Result<detail::LoaderBinding>(module::ModuleId, module::DeclarationId)>;
    using Acquire = std::function<Result<LoaderLease>(const detail::LoaderBinding&)>;
    [[nodiscard]] static Result<LoaderRegistry> Create(std::span<const module::RegisteredDeclaration> declarations,
                                                       const Bind& bind, Acquire acquire);
    [[nodiscard]] Result<LoaderLease> Resolve(const ProductInfo& product) const;
    [[nodiscard]] module::ModuleId ProviderOf(const ProductInfo& product) const;
    [[nodiscard]] Status Stop(module::ModuleId provider);

private:
    explicit LoaderRegistry(Acquire acquire);
    struct Entry
    {
        LoaderDeclaration Declaration;
        detail::LoaderBinding Binding;
        bool Stopped{};
    };
    [[nodiscard]] const Entry* Find(const ProductInfo& product) const;
    std::thread::id HostThread;
    Acquire AcquireLease;
    std::vector<Entry> Entries;
};
} // namespace pg::asset
