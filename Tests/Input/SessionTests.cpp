#include "ActionSetData.h"
#include "Fixtures/SessionModules.h"
#include "HostOperation.h"
#include "HostStartupConfig.h"
#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputFixture.h"
#include "InputMapping.h"
#include "InputSystem.h"
#include "LogTypes.h"
#include "ModuleDeclaration.h"
#include "ModuleDescriptor.h"
#include "ModuleIdentity.h"
#include "ModuleManager.h"
#include "ModuleOperation.h"
#include "ModuleUse.h"
#include "RegistrationContext.h"
#include "Result.h"
#include "SessionAccess.h"

#include <ActionSet.h>
#include <EngineHost.h>
#include <EngineHostModule.h>
#include <InputModule.h>
#include <InputSession.h>
#include <ModuleBuiltin.h>
#include <ModuleError.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <iterator>
#include <ranges>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace pg::input::test
{
namespace
{
enum class GameSet : std::uint8_t
{
    kNormal,
    kLocalConflict,
    kPluginConflict,
    kTwoSets,
};

template <GameSet Case>
Status RegisterGame(module::RegistrationContext& registration) noexcept
{
    constexpr module::DeclarationId kId{.Bytes = {std::byte{1}}};
    std::vector actions{Describe(kGameAction), Describe(kLook)};
    for (std::size_t i = actions.size(); i < 300; ++i)
    {
        actions.push_back({.Key = "Game.Action" + std::to_string(i)});
    }
    if constexpr (Case == GameSet::kLocalConflict)
    {
        actions.back() = Describe(kGameAction);
    }
    if constexpr (Case == GameSet::kPluginConflict)
    {
        actions.back() = Describe(kPluginAction);
    }
    if (auto result = DeclareActionSet(registration, kId, actions); !result)
    {
        return result;
    }
    if constexpr (Case == GameSet::kTwoSets)
    {
        return DeclareActionSet(registration, {.Bytes = {std::byte{3}}}, {});
    }
    return {};
}

template <GameSet Case>
const module::ModuleDefinition* QueryGame() noexcept
{
    static constexpr std::array kDependencies{module::ModuleDependency{.Id = kInputModuleId, .Version = {.Major = 1}}};
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kGameId,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "SessionGame",
                .BuildIdentity = {},
            },
        .RegisterModule = RegisterGame<Case>,
    };
    return &kDefinition;
}

module::ModuleLoadCandidate Plugin(bool replacement = false)
{
#ifdef PG_INPUT_PLUGIN_PATH
    return module::SharedModuleCandidate{
        .ExpectedId = kPluginId,
        .Path = replacement ? PG_INPUT_REPLACEMENT_PATH : PG_INPUT_PLUGIN_PATH,
    };
#else
    return module::StaticModuleCandidate{replacement ? QueryReplacement : QueryPlugin};
#endif
}

// 插件映射通过显式 Module 依赖使用游戏的公开动作。
MappingContext PluginMapping()
{
    return {
        .Id = {.Bytes = {1}},
        .Bindings =
            {
                Bind(Describe(kPluginAction), DeviceKind::kKeyboard, PhysicalKey::kSpace),
                Bind(Describe(kGameAction), DeviceKind::kKeyboard, PhysicalKey::kE),
            },
    };
}

void Start(engine::EngineHost& host, module::QueryModuleFn game)
{
    const std::array<module::QueryModuleFn, 2> residents{QueryInputModule, game};
    const std::array plugins{Plugin()};
    engine::HostStartupConfig config{};
    config.Logging.Enabled = log::OutputMask::kNone;
    config.Logging.Required = log::OutputMask::kNone;
    config.AdditionalResidentQueries = residents;
    config.Modules = plugins;
    engine::HostOperationReport report;
    ASSERT_TRUE(host.Start(config, report));
}

void Shutdown(engine::EngineHost& host)
{
    engine::HostOperationReport report;
    ASSERT_TRUE(host.BeginShutdown(report));
    ASSERT_TRUE(host.TryFinishShutdown(report));
}

TEST(InputSession, Ownership)
{
    static_assert(!std::is_copy_constructible_v<InputSession> && !std::is_copy_assignable_v<InputSession>);
    static_assert(std::is_nothrow_move_constructible_v<InputSession> &&
                  std::is_nothrow_move_assignable_v<InputSession>);
    InputSystem system;
    engine::EngineHost host;
    ASSERT_NO_FATAL_FAILURE(Start(host, QueryGame<GameSet::kNormal>));
    auto declarations = host.InspectDeclarations();
    ASSERT_TRUE(declarations);
    auto actionSets = std::views::filter(*declarations, [](const module::RegisteredDeclaration& declaration)
                                         { return declaration.Kind == detail::kActionSetKind; });
    ASSERT_EQ(std::ranges::distance(actionSets), 2);
    constexpr module::DeclarationId kGameSetId{.Bytes = {std::byte{1}}};
    constexpr module::DeclarationId kPluginSetId{.Bytes = {std::byte{2}}};
    const auto gameSet = std::ranges::find(actionSets, kGameSetId, &module::RegisteredDeclaration::Id);
    ASSERT_NE(gameSet, actionSets.end());
    EXPECT_EQ(gameSet->Owner, kGameId);
    const auto pluginSet = std::ranges::find(actionSets, kPluginSetId, &module::RegisteredDeclaration::Id);
    ASSERT_NE(pluginSet, actionSets.end());
    EXPECT_EQ(pluginSet->Owner, kPluginId);
    std::array mappings{PluginMapping()};
    mappings.front().Bindings.push_back(
        Bind(Describe(Action<bool, Behavior::kState>{"Game.Action299"}), DeviceKind::kKeyboard, PhysicalKey::kA));
    const std::array initial{MappingActivation{.Id = mappings.front().Id}};
    ContextId id{};
    {
        auto session = OpenSession(host, system, mappings, initial);
        ASSERT_TRUE(session) << system.LastDiagnostic();
        id = session->Context();
        ASSERT_TRUE(system.SetFocus(id));
        ASSERT_TRUE(system.Submit({.Timestamp = {},
                                   .DeviceId = 1,
                                   .WindowId = {},
                                   .Payload = KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true}},
                                  id));
        auto step = system.BeginStep(id);
        ASSERT_TRUE(step);
        EXPECT_TRUE(step->Pressed(kGameAction));
        EXPECT_EQ(step->Value(kLook), Axis2{});
        EXPECT_TRUE(step->Changes(kLook).empty());
        ASSERT_TRUE(system.EndStep(id));
    }
    EXPECT_FALSE(system.BeginStep(id));
    ASSERT_NO_FATAL_FAILURE(Shutdown(host));
}

TEST(InputSession, DuplicateOwners)
{
    for (const auto query :
         {QueryGame<GameSet::kLocalConflict>, QueryGame<GameSet::kPluginConflict>, QueryGame<GameSet::kTwoSets>})
    {
        engine::EngineHost host;
        InputSystem system;
        ASSERT_NO_FATAL_FAILURE(Start(host, query));
        EXPECT_FALSE(OpenSession(host, system, {}, {}));
        const auto& diagnostic = system.LastDiagnostic();
        constexpr auto kGame = "aa000000000000000000000000000000";
        EXPECT_TRUE(diagnostic.contains(kGame)) << diagnostic;
        if (query == QueryGame<GameSet::kLocalConflict>)
        {
            EXPECT_TRUE(diagnostic.contains(kGameAction.Key));
            EXPECT_NE(diagnostic.find(kGame), diagnostic.rfind(kGame));
        }
        if (query == QueryGame<GameSet::kPluginConflict>)
        {
            EXPECT_TRUE(diagnostic.contains(kPluginAction.Key));
            EXPECT_TRUE(diagnostic.contains("bb000000000000000000000000000000"));
        }
        ASSERT_NO_FATAL_FAILURE(Shutdown(host));
    }
}

TEST(InputSession, Rollback)
{
    engine::EngineHost host;
    InputSystem system;
    ASSERT_NO_FATAL_FAILURE(Start(host, QueryGame<GameSet::kNormal>));
    const std::array initial{MappingActivation{.Id = {.Bytes = {1}}}};
    const auto valid = PluginMapping();
    auto wrongType = StickAxis(Component::kX, Component::kX, 1, 0);
    wrongType.Action.Key = kGameAction.Key;
    auto wrongBehavior = wrongType;
    wrongBehavior.Action.Key = kLook.Key;
    for (const auto& binding : {
             Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kA),
             wrongType,
             wrongBehavior,
         })
    {
        const std::array mappings{valid, MappingContext{.Id = {.Bytes = {2}}, .Bindings = {binding}}};
        EXPECT_FALSE(OpenSession(host, system, mappings, initial));
        EXPECT_TRUE(system.LastDiagnostic().contains(binding.Action.Key));
    }
    EXPECT_FALSE(OpenSession(host, system, {}, initial));
    const std::array registered{valid};
    const std::array repeated{initial.front(), initial.front()};
    EXPECT_FALSE(OpenSession(host, system, registered, repeated));
    {
        auto session = OpenSession(host, system, {}, {});
        ASSERT_TRUE(session);
        EXPECT_EQ(session->Context(), 1U);
    }
    ASSERT_NO_FATAL_FAILURE(Shutdown(host));
}

TEST(InputSession, PluginLifetime)
{
    module::RegistrationScope declarations;
    module::ModuleOperationReport report;
    const auto builtins = module::BuiltinResidentQueries();
    std::vector<module::QueryModuleFn> residents(builtins.begin(), builtins.end());
    residents.insert(residents.end(), {engine::QueryEngineHostModule, QueryInputModule, QueryGame<GameSet::kNormal>});
    auto manager = module::ModuleManager::Create(declarations, residents, {}, report);
    ASSERT_TRUE(manager);
    const std::array plugins{Plugin()};
    auto loaded = manager->Load(plugins, {}, report);
    ASSERT_TRUE(loaded);
    auto handle = loaded->Modules.front();
    for (const auto entry : manager->RegistrationOrder())
    {
        ASSERT_TRUE(manager->Register(entry, report));
        ASSERT_TRUE(manager->Activate(entry, report));
    }
    InputSystem system;
    std::array mappings{PluginMapping()};
    const std::array initial{MappingActivation{.Id = mappings.front().Id}};
    const auto open = [&]
    {
        return detail::SessionAccess::Open(
            declarations.Declarations(), [&](module::ModuleId owner)
            { return manager->AcquireUse(manager->Find(owner).value()); }, system, mappings, initial);
    };
    const auto protectedOwner = [&]
    {
        EXPECT_FALSE(manager->BeginUnload(handle, report));
        EXPECT_EQ(report.PrimaryError, module::MakeModuleError(module::ModuleError::kDependencyInUse));
        EXPECT_EQ(manager->Inspect(handle)->State, module::ModuleState::kActive);
        EXPECT_TRUE(manager->TryPinForBusiness(handle));
    };
    auto first = open();
    ASSERT_TRUE(first);
    const auto id = first->Context();
    ASSERT_TRUE(system.SetFocus(id));
    protectedOwner();
    const auto change = [&](MappingRequest request)
    {
        ASSERT_TRUE(system.QueueMappings(id, std::span{&request, 1U}));
        ASSERT_TRUE(system.BeginStep(id));
        ASSERT_TRUE(system.EndStep(id));
    };
    ASSERT_NO_FATAL_FAILURE(change(DeactivateMapping{.Id = mappings.front().Id}));
    auto inactive = system.BeginStep(id);
    ASSERT_TRUE(inactive);
    EXPECT_FALSE(inactive->IsMappingActive(mappings.front().Id));
    ASSERT_TRUE(system.EndStep(id));
    protectedOwner();
    ASSERT_NO_FATAL_FAILURE(change(initial.front()));
    ASSERT_TRUE(system.Submit({.Timestamp = {},
                               .DeviceId = 1,
                               .WindowId = {},
                               .Payload = KeyEvent{.Physical = PhysicalKey::kSpace, .Logical = {}, .Down = true}},
                              id));
    auto step = system.BeginStep(id);
    ASSERT_TRUE(step);
    auto second = open();
    ASSERT_TRUE(second);
    // 移动赋值结束旧会话，借用快照必须可读到 EndStep。
    *first = std::move(*second);
    EXPECT_TRUE(step->Pressed(kPluginAction));
    protectedOwner();
    {
        const InputSession last(std::move(*first));
        EXPECT_NE(last.Context(), id);
    }
    protectedOwner();
    ASSERT_TRUE(system.EndStep(id));
    EXPECT_FALSE(system.BeginStep(id));

    // 先取得可卸载插件的凭证，再让游戏所有者的获取失败。
    const auto published = declarations.Declarations();
    const auto plugin = std::ranges::find(published, kPluginId, &module::RegisteredDeclaration::Owner);
    const auto game = std::ranges::find(published, kGameId, &module::RegisteredDeclaration::Owner);
    ASSERT_NE(plugin, published.end());
    ASSERT_NE(game, published.end());
    const std::array ordered{*plugin, *game};
    const auto missingOwner = module::MakeModuleError(module::ModuleError::kNotFound);
    const auto rejectGame = [&](module::ModuleId owner) -> Result<module::ModuleUse>
    {
        if (owner == kPluginId)
        {
            return manager->AcquireUse(handle);
        }
        EXPECT_EQ(owner, kGameId);
        EXPECT_FALSE(manager->BeginUnload(handle, report));
        EXPECT_EQ(report.PrimaryError, module::MakeModuleError(module::ModuleError::kDependencyInUse));
        return std::unexpected(missingOwner);
    };
    const auto failed = detail::SessionAccess::Open(ordered, rejectGame, system, mappings, initial);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), missingOwner);
    EXPECT_TRUE(system.LastDiagnostic().contains("aa000000000000000000000000000000"));
    ASSERT_TRUE(manager->BeginUnload(handle, report));
    ASSERT_TRUE(manager->TryFinishUnload(handle, report));

    const std::array replacements{Plugin(true)};
    loaded = manager->Load(replacements, {}, report);
    ASSERT_TRUE(loaded);
    handle = loaded->Modules.front();
    ASSERT_TRUE(manager->Register(handle, report));
    ASSERT_TRUE(manager->Activate(handle, report));
    EXPECT_FALSE(open());
    EXPECT_TRUE(system.LastDiagnostic().contains(kPluginAction.Key));
    ASSERT_TRUE(manager->BeginUnload(handle, report));
    ASSERT_TRUE(manager->TryFinishUnload(handle, report));
    loaded = manager->Load(replacements, {}, report);
    ASSERT_TRUE(loaded);
    handle = loaded->Modules.front();
    ASSERT_TRUE(manager->Register(handle, report));
    ASSERT_TRUE(manager->Activate(handle, report));
    mappings.front().Bindings.front() = Bind(Describe(kReplacementAction), DeviceKind::kMouse, MouseAxis::kMotion);
    {
        auto session = open();
        ASSERT_TRUE(session);
        auto fresh = system.BeginStep(session->Context());
        ASSERT_TRUE(fresh);
        EXPECT_EQ(fresh->Value(kReplacementAction), Axis2{});
        EXPECT_TRUE(fresh->Changes().empty());
        ASSERT_TRUE(system.EndStep(session->Context()));
    }
    ASSERT_TRUE(manager->BeginShutdown(report));
    ASSERT_TRUE(manager->TryFinishShutdown(report));
}
} // namespace
} // namespace pg::input::test
