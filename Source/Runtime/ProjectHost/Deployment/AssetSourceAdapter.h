#pragma once

#include <AssetSource.h>
#include <ModuleCodePin.h>
#include <Result.h>
#include <memory>

namespace pg::deployment
{
struct DeploymentView;

// ProjectHost 自身常驻。可卸载的包读取器须附带代码保护，并持有并发读取所需的上下文。
// 此保护仅覆盖返回的来源。外部另行保留的 DeploymentView 或读取器别名须独立保护到析构结束。
[[nodiscard]] Result<asset::AssetSource> MakeAssetSource(std::shared_ptr<const DeploymentView> view,
                                                         module::ModuleCodePin pin = {});
} // namespace pg::deployment
