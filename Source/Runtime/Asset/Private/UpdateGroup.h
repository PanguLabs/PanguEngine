#pragma once
#include "RecordTable.h"
#include "Retirement.h"
#include <AssetUpdate.h>
#include <ModuleCodePin.h>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace pg::asset::detail
{
// 节点独立销毁，避免移动赋值在释放弱引用前先释放代码保护。
struct UpdateSubscription
{
    module::ModuleCodePin Protection;
    std::weak_ptr<UpdateParticipant> Listener;
};
using Participants = std::map<ProductId, std::list<UpdateSubscription>>;

class UpdateGroup final
{
public:
    UpdateGroup() = default;
    ~UpdateGroup();
    UpdateGroup(const UpdateGroup&) = delete;
    UpdateGroup& operator=(const UpdateGroup&) = delete;
    UpdateGroup(UpdateGroup&&) = delete;
    UpdateGroup& operator=(UpdateGroup&&) = delete;
    [[nodiscard]] static std::vector<std::unique_ptr<UpdateGroup>>
    Partition(const RecordTable& records, const AssetSource& source, const GroupParticipant* host);
    [[nodiscard]] Status Prepare(LoadGraph& graph, const AssetSource& source, UpdateReason reason,
                                 const Participants& participants, GroupParticipant* host);
    [[nodiscard]] Status Validate() const;
    [[nodiscard]] Status PublishLocked(LoadGraph& graph, const AssetSource& source);
    void Commit();
    void Notify(const AssetSource& source);
    void Fail(UpdateStage stage, Error cause, const AssetSource& source);
    [[nodiscard]] UpdateGroupReport TakeReport() { return std::move(Report); }
    [[nodiscard]] bool HasChanges() const { return !Changed.empty(); }
    void RejectLocked(RecordTable& records) const;

private:
    UpdateGroupReport Report;
    struct Candidate
    {
        RecordKey Expected;
        std::uint64_t Revision{};
        ProductChange Change;
        std::unique_ptr<Record> NewRecord;
        Reservation Held;
        std::unique_ptr<PayloadVersion> Version;
        std::vector<std::shared_ptr<External>> Holds;
    };
    [[nodiscard]] Status Assemble(LoadGraph& graph, const AssetSource& source, ProductId id);
    std::set<ProductId> Members;
    std::set<ProductId> Changed;
    std::set<ProductId> Requested;
    std::map<ProductId, Candidate> Items;
    std::vector<ProductId> Order;
    std::shared_ptr<UpdateBudget> Budget = std::make_shared<UpdateBudget>();
    struct Consumer
    {
        ProductId Id;
        std::shared_ptr<UpdateParticipant> Listener;
    };
    std::vector<Consumer> Ready;
    std::vector<Consumer> Dependents;
    std::optional<ProductId> Context;
    std::unique_ptr<GroupChange> Change;
    bool Committed{};
};

struct UpdateTransaction
{
    UpdateTransaction(AssetSource source, std::shared_ptr<GroupParticipant> host)
        : Source(std::move(source))
        , Host(std::move(host))
    {
    }
    ~UpdateTransaction();
    UpdateTransaction(const UpdateTransaction&) = delete;
    UpdateTransaction& operator=(const UpdateTransaction&) = delete;
    UpdateTransaction(UpdateTransaction&&) = delete;
    UpdateTransaction& operator=(UpdateTransaction&&) = delete;
    AssetSource Source;
    std::shared_ptr<GroupParticipant> Host;
    std::vector<std::unique_ptr<UpdateGroup>> Groups;
    std::optional<Error> Failure;
    UpdateReport Report;
};
} // namespace pg::asset::detail
