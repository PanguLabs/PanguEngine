#pragma once

#include <InputAction.h>
#include <ModuleDeclaration.h>
#include <PanguInputExport.h>
#include <Result.h>

#include <span>

namespace pg::module
{
class RegistrationContext;
}

namespace pg::input
{
// 在当前 Module 的注册事务中复制整个集合，每个所有者只应贡献一个集合。
[[nodiscard]] PG_INPUT_API Status DeclareActionSet(module::RegistrationContext& registration, module::DeclarationId id,
                                                   std::span<const ActionDefinition> actions);
} // namespace pg::input
