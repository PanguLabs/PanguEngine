#include "AssetLoaderBridge.h"

#include <AssetLoader.h>
#include <EngineHost.h>
#include <HostError.h>
#include <HostOperation.h>
#include <HostServiceAccess.h>
#include <LoaderRegistry.h>
#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <expected>
#include <utility>

namespace pg::app
{
Result<asset::LoaderRegistry> BuildLoaderRegistry(const engine::EngineHost& host)
{
    using asset::detail::LoaderBinding;
    using engine::detail::HostResourceAccess;

    if (host.GetState() != engine::HostState::kReady)
    {
        return std::unexpected(engine::MakeHostError(engine::HostError::kInvalidState));
    }
    const auto declarations = host.InspectDeclarations();
    if (!declarations)
    {
        return std::unexpected(declarations.error());
    }

    // Scope 查询同时检查 Owner、工厂、Host Scope、已激活状态和 LoaderOps 的精确 RTTI。
    const auto bind = [&host](module::ModuleId owner, module::DeclarationId factory) -> Result<LoaderBinding>
    {
        const auto handle = HostResourceAccess::Find(host, owner);
        if (!handle)
        {
            return std::unexpected(handle.error());
        }
        auto access = HostResourceAccess::Acquire<asset::LoaderOps>(
            host, {.Scope = host.HostScope(), .Owner = owner, .Declaration = factory});
        if (!access)
        {
            return std::unexpected(access.error());
        }
        return LoaderBinding{.Owner = owner, .Handle = *handle, .Access = std::move(*access)};
    };
    const auto acquire = [&host](const LoaderBinding& binding) -> Result<asset::LoaderLease>
    {
        auto pin = HostResourceAccess::TryPin(host, binding.Owner, binding.Handle);
        if (!pin)
        {
            return std::unexpected(pin.error());
        }
        auto use = host.AcquireModuleUse(binding.Owner);
        if (!use)
        {
            return std::unexpected(use.error());
        }
        auto borrow = binding.Access.TryBorrow();
        if (!borrow)
        {
            return std::unexpected(borrow.error());
        }
        return asset::LoaderLease(binding, std::move(*use), std::move(*pin), std::move(*borrow));
    };
    return asset::LoaderRegistry::Create(*declarations, bind, acquire);
}
} // namespace pg::app
