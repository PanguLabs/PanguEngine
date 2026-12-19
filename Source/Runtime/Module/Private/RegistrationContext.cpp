#include "FailureContext.h"
#include "LogWriter.h"
#include "ModuleDeclaration.h"
#include <RegistrationContext.h>

#include <ModuleDescriptor.h>
#include <ModuleError.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::module
{
RegistrationContext::RegistrationContext(RegistrationScope& scope, ModuleId owner, std::uint64_t hostDomain,
                                         FailureContext& failure, log::LogWriter writer) noexcept
    : Scope(scope)
    , Owner(owner)
    , HostDomain(hostDomain)
    , Diagnostics(&failure)
    , Writer(std::move(writer))
{
}

pg::Status RegistrationContext::Declare(DeclarationId id, std::string_view displayName) noexcept
{
    if (RegistrationError)
    {
        return std::unexpected(*RegistrationError);
    }
    const auto reject = [&](ModuleError code) -> pg::Status
    {
        RegistrationError = MakeModuleError(code);
        Diagnostics->SetPrimary(*RegistrationError, "invalid registration declaration");
        return std::unexpected(*RegistrationError);
    };
    if (!id.IsValid())
    {
        return reject(ModuleError::kInvalidDeclaration);
    }
    if (displayName.size() > kMaxModuleTextBytes || Pending.size() >= kMaxRegistrationDeclarations ||
        Scope.Published.size() + Pending.size() >= kMaxScopeDeclarations)
    {
        return reject(ModuleError::kLimitExceeded);
    }
    if (std::ranges::find(Pending, id, &RegisteredDeclaration::Id) != Pending.end() ||
        std::ranges::find(Scope.Published, id, &RegisteredDeclaration::Id) != Scope.Published.end())
    {
        return reject(ModuleError::kDeclarationConflict);
    }
    Pending.push_back({.Owner = Owner, .Id = id, .DisplayName = std::string(displayName), .HostDomain = HostDomain});
    return {};
}

pg::Status RegistrationContext::DeclareData(DeclarationId id, DeclarationId kind, std::span<const std::byte> data,
                                            std::string_view displayName) noexcept
{
    if (const auto declared = Declare(id, displayName); !declared)
    {
        return declared;
    }
    if (!kind.IsValid())
    {
        RegistrationError = MakeModuleError(ModuleError::kInvalidDeclaration);
        Diagnostics->SetPrimary(*RegistrationError, "invalid data declaration kind");
        return std::unexpected(*RegistrationError);
    }
    auto& declaration = Pending.back();
    declaration.Kind = kind;
    declaration.Data.assign(data.begin(), data.end());
    return {};
}

pg::Status RegistrationContext::DeclareFactory(DeclarationId id, pg::service::Scope kind, ScopeFactory factory,
                                               std::span<const ScopeDependency> dependencies,
                                               std::string_view displayName) noexcept
{
    if (RegistrationError)
    {
        return std::unexpected(*RegistrationError);
    }
    const auto reject = [&](ModuleError error) -> pg::Status
    {
        RegistrationError = MakeModuleError(error);
        Diagnostics->SetPrimary(*RegistrationError, "invalid registration factory");
        return std::unexpected(*RegistrationError);
    };
    const auto validKind = [](pg::service::Scope value)
    {
        return value == pg::service::Scope::kHost || value == pg::service::Scope::kContext ||
               value == pg::service::Scope::kWorld;
    };
    if (!factory)
    {
        return reject(ModuleError::kInvalidDeclaration);
    }
    if (!validKind(kind))
    {
        return reject(ModuleError::kInvalidScope);
    }
    if (dependencies.size() > 64)
    {
        return reject(ModuleError::kLimitExceeded);
    }
    for (std::size_t index = 0; index < dependencies.size(); ++index)
    {
        const auto& dependency = dependencies.subspan(index).front();
        if (!validKind(dependency.Scope) || static_cast<unsigned>(dependency.Scope) > static_cast<unsigned>(kind))
        {
            return reject(ModuleError::kInvalidScope);
        }
        if (!dependency.Id.IsValid() || dependency.Id == id ||
            std::ranges::any_of(dependencies.first(index),
                                [&](const auto& previous) { return previous.Id == dependency.Id; }))
        {
            return reject(ModuleError::kInvalidDependency);
        }
    }
    if (const auto declared = Declare(id, displayName); !declared)
    {
        return declared;
    }
    auto recipe = std::make_unique<RegistrationScope::Recipe>();
    recipe->Owner = Owner;
    recipe->Id = id;
    recipe->HostDomain = HostDomain;
    recipe->Kind = kind;
    recipe->Factory = std::move(factory);
    recipe->Dependencies.assign(dependencies.begin(), dependencies.end());
    PendingRecipes.push_back(std::move(recipe));
    return {};
}
} // namespace pg::module
