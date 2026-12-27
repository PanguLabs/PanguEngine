#pragma once

#include "BuiltinBuilder.h"
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pg::build
{
struct CandidateMember
{
    std::optional<asset_tools::ProductId> Id;
    std::string Path;
    std::string Purpose;
    std::uint64_t Length{};
    ddc::ContentHash Hash;
};

struct CandidateInputs
{
    std::optional<ddc::BuildKey> IndexKey;
    // 策略及工具读集使用相对逻辑名，调用方在交接前复核。
    std::span<const ddc::InputDigest> Additional;
    // 仅供写入、关闭及损坏故障测试使用。
    std::function<ddc::Result<void>(const std::filesystem::path&)> AfterWrite;
};

class Candidate
{
public:
    using MemberTable = std::map<asset_tools::CookOwner, std::vector<CandidateMember>>;

    Candidate(const Candidate&) = delete;
    Candidate& operator=(const Candidate&) = delete;
    Candidate(Candidate&&) noexcept;
    Candidate& operator=(Candidate&&) noexcept;
    ~Candidate();

    [[nodiscard]] const std::filesystem::path& Directory() const;
    [[nodiscard]] const MemberTable& Members() const;
    [[nodiscard]] const std::filesystem::path& OwnerDirectory(const asset_tools::CookOwner& owner) const;
    [[nodiscard]] const std::filesystem::path& InputManifest() const;
    [[nodiscard]] const ddc::ContentHash& ContentHash() const;
    [[nodiscard]] const ddc::ContentHash& InputManifestHash() const;
    [[nodiscard]] ddc::Result<void> Verify() const;
    // 成功接收候选后，目录的清理由接收方负责。
    void Release();

private:
    friend ddc::Result<Candidate> Materialize(const asset_tools::CookPlan& plan, std::span<const BoundProduct> products,
                                              const std::optional<ddc::Bytes>& index,
                                              const std::filesystem::path& scratch, const CandidateInputs& evidence);
    struct State;
    explicit Candidate(std::unique_ptr<State> state);
    std::unique_ptr<State> Data;
};

[[nodiscard]] ddc::Result<Candidate> Materialize(const asset_tools::CookPlan& plan,
                                                 std::span<const BoundProduct> products,
                                                 const std::optional<ddc::Bytes>& index,
                                                 const std::filesystem::path& scratch);
[[nodiscard]] ddc::Result<Candidate> Materialize(const asset_tools::CookPlan& plan,
                                                 std::span<const BoundProduct> products,
                                                 const std::optional<ddc::Bytes>& index,
                                                 const std::filesystem::path& scratch, const CandidateInputs& evidence);
[[nodiscard]] ddc::Result<void> VerifyBuildInputs(const asset_tools::BuildTask& task);
} // namespace pg::build
