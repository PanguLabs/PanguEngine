#pragma once
#include <AssetHandle.h>
#include <AssetLoader.h>
#include <ModuleIdentity.h>
#include <PanguAssetExport.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pg::asset::detail
{
class RecordTable;
struct ReleaseIdentity
{
    PG_ASSET_API void operator()(Record* record) const noexcept;
};
struct ReleaseDependency
{
    PG_ASSET_API void operator()(PayloadVersion* version) const noexcept;
};

// Finalize 前锁定去重后的具体子版本。借用视图只在此对象有效时使用。
class HardDependencies final
{
public:
    void KeepIdentities();
    [[nodiscard]] DependencyView View() const noexcept { return Views; }
    [[nodiscard]] bool Reaches(const Record& target) const;

private:
    friend class RecordTable;
    friend struct UpdateBudget;
    friend class UpdateGroup;
    [[nodiscard]] Status BindLocked(PayloadVersion& version);
    std::vector<std::unique_ptr<Record, ReleaseIdentity>> Identities;
    friend class Residency;
    RecordKey Parent;
    std::vector<std::unique_ptr<PayloadVersion, ReleaseDependency>> Pins;
    std::vector<DependencyPayload> Views;
};

struct PayloadVersion
{
    PayloadVersion(Record& record, HardDependencies children, PreparedPayload value);
    Record* Owner;
    // 退役后 Owner 的槽位可能已经复用。
    ProductId Id;
    std::string Kind;
    module::ModuleId Provider;
    std::uint64_t Borrows{};
    std::uint64_t Parents{};
    // 逆序析构，先销毁父对象和代码保护，随后才允许释放子版本。
    HardDependencies Children;
    PreparedPayload Value;
};
} // namespace pg::asset::detail
