#pragma once

#include <InputSession.h>
#include <ModuleUse.h>
#include <RegistrationContext.h>

#include <functional>

namespace pg::input::detail
{
struct PG_INPUT_API SessionAccess
{
    using Acquire = std::function<Result<module::ModuleUse>(module::ModuleId)>;
    [[nodiscard]] static Result<InputSession> Open(std::span<const module::RegisteredDeclaration> declarations,
                                                   const Acquire& acquire, InputSystem& system,
                                                   std::span<const MappingContext> mappings,
                                                   std::span<const MappingActivation> initial);
};
} // namespace pg::input::detail
