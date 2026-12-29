#pragma once

#include <EngineHost.h>
#include <LoaderRegistry.h>
#include <RegistrationContext.h>
#include <Result.h>

namespace pg::app
{
[[nodiscard]] Status RegisterHostAssets(module::RegistrationContext& context) noexcept;
// 在宿主线程装配并使用，注册表须早于宿主和 Application 释放。
[[nodiscard]] Result<asset::LoaderRegistry> BuildLoaderRegistry(const engine::EngineHost& host);
} // namespace pg::app
