#pragma once
#include "LoadGraph.h"
#include "RecordTable.h"
#include "UpdateGroup.h"
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <ModuleCodePin.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <typeinfo>
#include <vector>

namespace pg::asset::detail
{
// 宿主销毁回调和捕获后再解除这次装配用到的 Loader 访问保护。
struct Delivery
{
    std::vector<std::shared_ptr<LoaderLease>> Leases;
    LoadOptions Options;
};

// 请求状态和记录共用 RecordGate。通知只能由宿主移出并在锁外销毁。
struct LoadRequest
{
    LoadGroup* Group{};
    std::uint64_t Serial{};
    std::uint64_t LastSubmission{};
    std::uint64_t RetryAttempt{};
    task::Priority Priority{};
    bool Active{true};
    bool Cancelling{};
    bool Complete{};
    LoadReport Report;
    // 已就绪的前置到装配结束前不可被 TrimIdle 回收。完成后仅保留根记录。
    std::vector<Record*> Held;

    [[nodiscard]] bool Waiting() const noexcept { return Active && !Cancelling && !Complete; }
    void DropLocked() noexcept;
    void FinishLocked(LoadReport result, Record* ready = nullptr);
};

// Items 在发布前一次构造，之后地址固定。图中用同一控制块的别名指针保活各项和整组。
struct LoadGroup
{
    std::shared_ptr<RecordGate> Gate;
    ClientId Client;
    BatchPolicy Policy{};
    std::unique_ptr<Delivery> Notice;
    std::vector<LoadRequest> Items;
    std::size_t Remaining{};
    std::optional<Error> Failure;
    bool Active{true};
    void ReleaseLocked() noexcept;
    void FinishedLocked();
};

class RequestTable final
{
public:
    RequestTable(RecordTable& records, std::unique_ptr<IoDispatcher> io);
    ~RequestTable() = default;
    void Destroy();
    RequestTable(const RequestTable&) = delete;
    RequestTable& operator=(const RequestTable&) = delete;
    RequestTable(RequestTable&&) = delete;
    RequestTable& operator=(RequestTable&&) = delete;

    [[nodiscard]] Status AddParticipant(ProductId id, std::shared_ptr<UpdateParticipant> participant,
                                        module::ModuleCodePin protection);
    [[nodiscard]] Status RemoveParticipant(ProductId id, const std::shared_ptr<UpdateParticipant>& participant);
    [[nodiscard]] Status SetGroupParticipant(std::weak_ptr<GroupParticipant> participant);
    [[nodiscard]] Result<BlockLease> ReopenBlock(ProductId id);
    [[nodiscard]] Result<UpdateTicket> PrepareUpdate(AssetSource source, UpdateReason reason, UpdateReport& failure);
    [[nodiscard]] Status FinishUpdate(const UpdateTicket& ticket, UpdateReport* report);
    [[nodiscard]] Result<ClientId> OpenClient();
    [[nodiscard]] Status CloseClient(const ClientId& client);
    [[nodiscard]] Status BeginClose();
    [[nodiscard]] Status Drain(module::ModuleId provider, DrainReport& report);
    [[nodiscard]] Result<AssetLoadHandle> Submit(LoadSpec spec, LoadOptions options, const LoadReport* retry = nullptr);
    [[nodiscard]] Result<AssetLoadHandle> SubmitBatch(std::span<const LoadSpec> specs, BatchPolicy policy,
                                                      LoadOptions options, const LoadReport* retry = nullptr);
    [[nodiscard]] Result<External> LoadSynchronous(LoadSpec spec, const std::type_info& type);
    [[nodiscard]] Result<std::size_t> Pump(std::size_t limit);
    [[nodiscard]] bool ShouldRefreshFailure(const LoadReport& failure) const;
    [[nodiscard]] AssetStats Inspect() const;

private:
    [[nodiscard]] Status CheckUpdate() const;
    void StopUpdates(module::ModuleId provider = {});
    void ReleaseInputs();
    void RevokeLocked(module::ModuleId provider, const std::set<ProductId>* affected,
                      std::vector<std::unique_ptr<Delivery>>& revoked);
    [[nodiscard]] Status FinishDrain(module::ModuleId provider, const std::set<ProductId>* affected,
                                     DrainReport& report);
    RecordTable& Records;
    LoadGraph Graph;
    std::uint64_t NextClient{};
    std::set<std::uint64_t> Clients;
    std::set<module::ModuleId> StoppedProviders;
    std::map<std::uint64_t, std::shared_ptr<LoadGroup>> Entries;
    std::optional<ProductId> SyncTarget;
    bool Driving{};
    Participants Listeners;
    std::weak_ptr<GroupParticipant> GroupListener;
    std::uint64_t UpdateSequence{};
    std::unique_ptr<UpdateTransaction> PendingUpdate;
};
} // namespace pg::asset::detail
