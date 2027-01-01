#pragma once
#include <AssetBudget.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <ModuleCodePin.h>
#include <ModuleIdentity.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <vector>

namespace pg::task
{
class TaskScheduler;
}
namespace pg::asset
{
class LoaderRegistry;
namespace detail
{
class RecordTable;
class RequestTable;
} // namespace detail

// 由常驻的宿主装配代码登记，类型 RTTI 必须活过管理器。可卸载 Loader 的具体载荷另有独立 Pin。
struct AssetTypeRegistration
{
    std::string Kind;
    std::type_index Type;
    template <class T>
    [[nodiscard]] static AssetTypeRegistration For()
    {
        return {.Kind = std::string(AssetType<T>::kKind), .Type = typeid(T)};
    }
};

struct ManagerDesc
{
    AssetSource Source;
    std::uint64_t Domain{};
    BudgetLimits Limits;
    std::shared_ptr<LoaderRegistry> Loaders;
    std::reference_wrapper<task::TaskScheduler> Scheduler;
    std::vector<AssetTypeRegistration> Types;
    // 设为多路前须确认来源后端允许并发读取。
    std::size_t Readers{1};
};

enum class DrainHolder : std::uint8_t
{
    kExternal,
    kRequest,
    kDependency,
    kBorrow,
    kDecode,
    kBlock,
    kRetiring,
};

// 按产品版本和持有类型列出，多个持有可指向同一份字节。快照不续租。
struct DrainBlocker
{
    ProductId Id;
    module::ModuleId Provider;
    DrainHolder Holder{};
    std::uint64_t Count{};
    std::uint64_t Bytes{};
};
struct DrainReport
{
    std::vector<DrainBlocker> Blockers;
};

// 在调度器宿主线程创建和析构。宿主及调度器必须活得更久，析构前须归还强句柄和借用。
// 查询和持有可并发，修改同一引用或句柄变量须由调用方同步。
class PG_ASSET_API AssetManager final
{
public:
    [[nodiscard]] static Result<std::unique_ptr<AssetManager>> Create(ManagerDesc desc);
    ~AssetManager();
    // 仅在宿主安全点调用。参与方由宿主持有，过期后不再接收新提案。
    // 同一实例只可登记在一个管理器的一个产品上。原管理器撤销准备并关闭登记后可重新登记。
    [[nodiscard]] Status AddUpdateParticipant(ProductId id, std::shared_ptr<UpdateParticipant> participant);
    // 可卸载模块须传入代码保护，宿主撤销登记前先结束待决提案。
    [[nodiscard]] Status AddUpdateParticipant(ProductId id, std::shared_ptr<UpdateParticipant> participant,
                                              module::ModuleCodePin protection);
    [[nodiscard]] Status RemoveUpdateParticipant(ProductId id, const std::shared_ptr<UpdateParticipant>& participant);
    // 每个管理器登记一个整组参与方，空弱引用撤销。存在待决票据时不可变更。
    [[nodiscard]] Status SetGroupParticipant(std::weak_ptr<GroupParticipant> participant);
    // 仅宿主安全点。同步重读已驻留产品当前接纳的 Main 0，块租约归还前会阻止关闭。
    [[nodiscard]] Result<BlockLease> ReopenBlock(ProductId id);
    [[nodiscard]] Result<UpdateTicket> PrepareUpdate(AssetSource source, UpdateReason reason);
    // 无组可提交时仍返回原错误，失败报告保留逐组拒绝证据。取得票据后统一从 CommitUpdate 读取报告。
    [[nodiscard]] Result<UpdateTicket> PrepareUpdate(AssetSource source, UpdateReason reason, UpdateReport& report);
    // 有独立组通过时返回票据。Commit 消费票据并报告首个组错误，已通过的组仍然提交。
    [[nodiscard]] Status CommitUpdate(UpdateTicket ticket);
    // 即使返回错误也应读取逐组结果。通知失败记录在已接纳组中，不改变返回值。
    [[nodiscard]] Status CommitUpdate(UpdateTicket ticket, UpdateReport& report);
    [[nodiscard]] Status AbortUpdate(UpdateTicket ticket);
    // LoadAsync 和 Retry 可从 Worker 提交。客户端管理、接纳、装配和通知在宿主线程进行。
    [[nodiscard]] Result<ClientId> OpenClient();
    [[nodiscard]] Status CloseClient(const ClientId& client);
    // 仅宿主安全点。先停止接纳该提供方，排空成功后外层才能申请 Module 卸载。
    [[nodiscard]] Status DrainLoader(module::ModuleId provider, DrainReport& report);
    // TryClose 可直接发起关闭。Busy 时归还持有后重试，成功后由宿主关闭借入的 TaskScheduler 和 EngineHost。
    [[nodiscard]] Status BeginClose();
    [[nodiscard]] Status TryClose(DrainReport& report);
    [[nodiscard]] Result<AssetLoadHandle> LoadAsync(LoadSpec spec, LoadOptions options);
    // 可从 Worker 提交，复制非空输入。默认全部成功才交付。IO 槽满时对应项报告容量不足，其他项继续。
    [[nodiscard]] Result<AssetLoadHandle> LoadBatch(std::span<const LoadSpec> specs, LoadOptions options);
    [[nodiscard]] Result<AssetLoadHandle> LoadBatch(std::span<const LoadSpec> specs, BatchPolicy policy,
                                                    LoadOptions options);
    [[nodiscard]] Result<AssetLoadHandle> Retry(const LoadReport& failure, LoadOptions options);
    // 仅在宿主安全点查询本管理器签发的报告。失败已被替代或临时阻塞解除时可重新求值。
    // 不发起加载、不持有载荷，也不授予同源重试权限。
    [[nodiscard]] bool ShouldRefreshFailure(const LoadReport& failure) const;
    // 每次最多领取 limit 份请求的通知（含空通知）。回调中可提交和释放，禁止重入推进。
    [[nodiscard]] Result<std::size_t> Pump(std::size_t limit);
    // 仅宿主执行退役和回收。快照可从任意线程获取，不延长载荷寿命。
    // 返回 Busy 时通过 Inspect().Holders 核对该产品当前的持有来源。
    [[nodiscard]] Status TryUnload(ProductId id);
    [[nodiscard]] Result<std::uint64_t> TrimIdle(std::uint64_t targetIdleBytes);
    [[nodiscard]] Result<std::uint64_t> ClearIdle();
    [[nodiscard]] AssetStats Inspect() const;
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;
    AssetManager(AssetManager&&) = delete;
    AssetManager& operator=(AssetManager&&) = delete;

private:
    friend class detail::RecordTable;
    friend class detail::RequestTable;
    template <class T>
    friend class AssetRef;
    AssetManager(ManagerDesc desc, std::unique_ptr<class IoDispatcher> io);
    [[nodiscard]] Result<detail::External> LoadSynchronous(LoadSpec spec, const std::type_info& type);
    [[nodiscard]] Result<bool> Resolve(ProductId id, std::string_view kind, const std::type_info& type,
                                       detail::RecordKey& cache, detail::External* acquire) const;
    std::unique_ptr<detail::RecordTable> Records;
    std::unique_ptr<detail::RequestTable> Requests;
};
} // namespace pg::asset
