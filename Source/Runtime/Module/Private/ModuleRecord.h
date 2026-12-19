#pragma once
#include "ModuleCodeControl.h"
#include "NativeModuleLibrary.h"
#include <ModuleManager.h>
#include <atomic>
#include <cstdint>
#include <optional>
namespace pg::module::detail
{
struct ModuleRecord
{
    OwnedModuleDescriptor Descriptor;
    std::vector<DependencyBinding> Bindings;
    ModuleState State{ModuleState::kLoaded};
    bool Resident{};
    ModuleHandle Handle{};
    RegisterModuleFn RegisterModule{};
    const ModuleMetaProvider* Metadata{};
    std::optional<NativeModuleLibrary> Library;
    std::optional<pg::Error> OriginalError;
    ModuleId OriginalModule{};
    ScopeHandle OriginalScope{};
    DeclarationId OriginalDeclaration{};
    bool FailureHistoryTruncated{};
    bool ResourcesDrained{};
    bool Delivered{};
    std::atomic<std::uint64_t> Uses;
    std::shared_ptr<ModuleCodeControl> Code = MakeModuleCodeControl();
};
} // namespace pg::module::detail
