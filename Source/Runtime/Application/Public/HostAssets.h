#pragma once
#include <AssetBudget.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <PanguApplicationExport.h>
#include <Result.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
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
struct LoadReport;
} // namespace pg::asset
namespace pg::input
{
struct CookedMappingIndex;
}
namespace pg::app
{
namespace detail
{
struct DefaultSelection
{
    std::optional<asset::ProductId> BaseColor;
    std::optional<asset::ProductId> Normal;
    std::optional<asset::ProductId> Geometry;
    std::optional<asset::ProductId> ErrorMaterial;
    std::set<asset::ProductId> OptionalTextures;
};
} // namespace detail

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
struct ShaderPipelineBinding;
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
    // 仅在首次绑定场景前启用。推迟可见网格变更，材质与已安装的 Soft 纹理统一切换来源。
    void UseConservativeRenderUpdates() noexcept;
    // 宿主安全点为使用中的管线加载指定 Shader 接口。释放最后一份绑定后停止重验，须在宿主关闭前释放。
    [[nodiscard]] Result<std::shared_ptr<const ShaderPipelineBinding>>
    BindShaderPipeline(std::span<const asset::ProductId> stages, std::uint64_t availableBindings);
    // 仅在启动产品交付前调用。失败时不发布部分选择。
    [[nodiscard]] Status AcquireRenderDefaults(const detail::DefaultSelection& selection, std::string& diagnostic);
    // 在宿主安全点让仍等待本次读取的场景共同重试。解码失败须通过新的发布版本修复。
    [[nodiscard]] Status RetryVisibleAsset(const asset::LoadReport& failure);
    // 启动资产交给消费者前在宿主线程取样。无观察者时不构造快照。
    void RecordStartup();
    // 启动目录或最近有组提交的提案目录。混合批次的产品重开须经 Manager。
    [[nodiscard]] const asset::AssetSource& Source() const noexcept;
    [[nodiscard]] bool UsesCatalog(const asset::AssetSource& source) const noexcept;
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
