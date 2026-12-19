#pragma once

#include <ActionSet.h>
#include <InputModule.h>
#include <ModuleDescriptor.h>
#include <array>

namespace input_project
{
inline constexpr pg::input::Action<bool, pg::input::Behavior::kState> kInteract{"game.interact"};
inline constexpr pg::input::Action<pg::input::Axis2, pg::input::Behavior::kState> kMove{"game.move"};
inline constexpr pg::input::Action<pg::input::Axis2, pg::input::Behavior::kDelta> kLook{"game.look"};

inline pg::Status Register(pg::module::RegistrationContext& registration) noexcept
{
    const std::array actions{Describe(kInteract), Describe(kMove), Describe(kLook)};
    return pg::input::DeclareActionSet(registration, {.Bytes = {std::byte{1}}}, actions);
}

inline const pg::module::ModuleDefinition* QueryGame() noexcept
{
    static constexpr pg::module::ModuleDependency kInput{.Id = pg::input::kInputModuleId, .Version = {.Major = 1}};
    static constexpr std::array kDependencies{kInput};
    static constexpr pg::module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xa1}}},
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "InputProject",
                .BuildIdentity = {},
            },
        .RegisterModule = Register,
    };
    return &kDefinition;
}
} // namespace input_project
