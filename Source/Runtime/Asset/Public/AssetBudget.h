#pragma once
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
namespace pg::asset
{
struct BudgetLimits
{
    std::uint64_t Resident{};
    std::uint64_t ReplacementExtra{};
    std::uint64_t Hard{Resident};
    // 分类按 Kind 匹配。未配置的扩展与其他未分类产品共用 Others。
    std::map<std::string, std::uint64_t> Soft;
};

enum class ResidencyState : std::uint8_t
{
    kUnloaded,
    kLoading,
    kReady,
    kIdle,
    kFailed,
    kRetiring,
};

struct AssetHolders
{
    ProductId Id;
    std::uint64_t Bytes{};
    std::uint64_t External{};
    std::uint64_t Requests{};
    std::uint64_t Dependencies{};
    std::uint64_t Borrows{};
    bool InFlight{};
    bool Retired{};
    ResidencyState State{};
    std::uint64_t Generation{};
    std::uint64_t Revision{};
    std::vector<ProductId> Children;
};

struct AssetStats
{
    // 固定创建身份。更新后每个产品的实际来源以 LoadReport::Batch 为准。
    std::uint64_t Domain{};
    std::uint64_t InitialBatch{};
    std::uint64_t ResidentBytes{};
    std::uint64_t ReservedBytes{};
    std::uint64_t PeakBytes{};
    std::uint64_t IdleBytes{};
    std::uint64_t RetiredBytes{};
    std::uint64_t LastRequired{};
    std::uint64_t LastAvailable{};
    std::uint64_t AdmissionAttempts{};
    // 仅统计本管理器的产品操作，包括已执行但失败的读取、摘要校验和解码。
    std::uint64_t PhysicalReads{};
    std::uint64_t HashChecks{};
    std::uint64_t CpuReservations{};
    std::uint64_t Decodes{};
    std::uint64_t Hits{};
    std::uint64_t Evictions{};
    std::uint64_t External{};
    std::uint64_t Requests{};
    std::uint64_t Dependencies{};
    std::uint64_t Borrows{};
    std::uint64_t InFlight{};
    std::uint64_t Loading{};
    std::uint64_t Ready{};
    std::uint64_t Idle{};
    std::uint64_t Failed{};
    std::uint64_t Retiring{};
    std::chrono::nanoseconds ReadTime{};
    std::chrono::nanoseconds VerifyTime{};
    std::chrono::nanoseconds DecodeTime{};
    std::chrono::nanoseconds FinalizeTime{};
    std::chrono::nanoseconds CommitTime{};
    std::map<std::string, std::uint64_t> Categories;
    std::vector<AssetHolders> Holders;
    std::vector<LoadReport> Failures;
};
} // namespace pg::asset
