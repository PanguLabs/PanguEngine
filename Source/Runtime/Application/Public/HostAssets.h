#pragma once
#include <AssetBudget.h>
#include <AssetSource.h>
#include <PanguApplicationExport.h>
#include <Result.h>
#include <memory>
#include <string>

namespace pg::engine
{
class EngineHost;
}
namespace pg::module
{
class RegistrationContext;
}
namespace pg::asset
{
class AssetManager;
}
namespace pg::input
{
struct CookedMappingIndex;
}
namespace pg::app
{
// 可选的宿主诊断。只在宿主线程、管理器排空后同步观察一次。快照不持有来源或产品。
struct HostAssetObservation
{
    asset::AssetStats Opened;
    asset::AssetStats Loaded;
    asset::AssetStats Draining;
    asset::AssetStats Closed;
};
using HostAssetObserver = void (*)(const HostAssetObservation&) noexcept;
[[nodiscard]] PG_APPLICATION_API Status DeclareHostAssetObserver(module::RegistrationContext& registration,
                                                                 HostAssetObserver observer);

class HostAssets;
// 仅在 Ready 宿主线程装配。同一 Host 同时只有一份资产运行实例。
[[nodiscard]] PG_APPLICATION_API Result<std::unique_ptr<HostAssets>> OpenHostAssets(engine::EngineHost& host,
                                                                                    asset::AssetSource source,
                                                                                    asset::BudgetLimits limits,
                                                                                    std::string* diagnostic = nullptr);

class PG_APPLICATION_API HostAssets final
{
public:
    // 宿主线程释放所有消费者后析构，同步排空管理器，再关闭调度器。
    ~HostAssets();
    HostAssets(const HostAssets&) = delete;
    HostAssets& operator=(const HostAssets&) = delete;
    HostAssets(HostAssets&&) = delete;
    HostAssets& operator=(HostAssets&&) = delete;
    [[nodiscard]] asset::AssetManager& Manager() noexcept;
    // 启动资产交给消费者前在宿主线程取样。无观察者时不构造快照。
    void RecordStartup();
    [[nodiscard]] const asset::AssetSource& Source() const noexcept;
    [[nodiscard]] const input::CookedMappingIndex& MappingIndex() const noexcept;

private:
    friend PG_APPLICATION_API Result<std::unique_ptr<HostAssets>> OpenHostAssets(engine::EngineHost& host,
                                                                                 asset::AssetSource source,
                                                                                 asset::BudgetLimits limits,
                                                                                 std::string* diagnostic);
    struct State;
    explicit HostAssets(std::unique_ptr<State> state);
    std::unique_ptr<State> Data;
};
} // namespace pg::app
