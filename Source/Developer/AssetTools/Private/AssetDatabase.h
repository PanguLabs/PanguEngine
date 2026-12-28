#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pg::asset_tools::detail
{
struct CacheFileStamp
{
    std::string Key;
    std::string Path;
    FileRole Role{};
    std::string PairedKey;
    std::uint64_t Length{};
    std::uint64_t Digest{};

    bool operator==(const CacheFileStamp&) const = default;
};

struct CacheInput
{
    CacheFileStamp File;
    std::string Location;
};

struct CachedAnalysis
{
    CacheFileStamp Source;
    std::uint64_t Configuration{};
    SourceAnalysis Analysis;
    std::vector<CacheInput> Inputs;
};

struct CacheRead
{
    AssetCacheRead Status{};
    std::map<std::string, CachedAnalysis, std::less<>> Records;
};

struct CacheWrite
{
    AssetCacheWrite Status{};
    std::string Reason;
};

class AssetDatabase
{
public:
    explicit AssetDatabase(const ScanRequest& request, const std::function<void()>* beforeReplace);
    ~AssetDatabase();

    AssetDatabase(const AssetDatabase&) = delete;
    AssetDatabase& operator=(const AssetDatabase&) = delete;
    AssetDatabase(AssetDatabase&&) = delete;
    AssetDatabase& operator=(AssetDatabase&&) = delete;

    [[nodiscard]] const CacheWrite& WriteAccess() const { return InitialWrite; }
    [[nodiscard]] CacheWrite LockDestination(const std::filesystem::path& destination);
    [[nodiscard]] const std::filesystem::path& Destination() const { return DestinationRoot; }
    [[nodiscard]] const std::filesystem::path& CacheDirectory() const { return Directory; }
    void BeginRefresh() { Pending.clear(); }

    [[nodiscard]] CacheRead ReadAnalysis() const;
    [[nodiscard]] std::optional<SourceAnalysis> Reuse(const CacheRead& cache, const FileRecord& file,
                                                      const AnalysisContext& context) const;
    void Record(const FileRecord& file, const SourceAnalysis& analysis, const AnalysisContext& context);
    [[nodiscard]] CacheWrite StoreAnalysis(bool complete) const;

private:
    struct WriterLock;
    std::filesystem::path Directory;
    std::span<const AssetMount> Mounts;
    std::uint64_t Context{};
    std::uint64_t SceneConfiguration{};
    const std::function<void()>* BeforeReplace{};
    std::unique_ptr<WriterLock> Writer;
    std::vector<std::unique_ptr<WriterLock>> DestinationWriters;
    std::filesystem::path DestinationRoot;
    CacheWrite InitialWrite;
    std::map<std::string, CachedAnalysis, std::less<>> Pending;
};
} // namespace pg::asset_tools::detail
