#include "DerivedDataCache.h"
#include "DerivedDataKey.h"
#include "DirectoryLink.h"
#include "RecordStore.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

namespace pg::ddc
{
namespace
{
namespace fs = std::filesystem;

const std::vector<Value> kOutputs{
    {.Spec = {.Name = "geometry", .Format = "GeometryTF", .Version = 1}, .Data = {std::byte{1}}, .Metadata = {}},
    {.Spec = {.Name = "material", .Format = "JSON", .Version = 2}, .Data = {std::byte{2}}, .Metadata = {std::byte{3}}},
};

Request MakeRequest(const std::byte key)
{
    Request request{.Key = {}, .ExpectedValues = {kOutputs.front().Spec, kOutputs.back().Spec}, .Validate = {}};
    request.Key.Bytes.front() = key;
    return request;
}

Result<Domain> MakeDomain()
{
    std::error_code error;
    const auto cwd = fs::current_path(error);
    if (error)
    {
        return std::unexpected(Error{.Stage = ErrorStage::kResolveDomain,
                                     .Path = {},
                                     .Key = {},
                                     .Reason = error.message(),
                                     .Code = ErrorCode::kIo});
    }
    const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto checkout = cwd / "Checkout";
    fs::create_directories(checkout, error);
    if (error)
    {
        return std::unexpected(Error{.Stage = ErrorStage::kResolveDomain,
                                     .Path = checkout,
                                     .Key = {},
                                     .Reason = error.message(),
                                     .Code = ErrorCode::kIo});
    }
    return ResolveDomain(
        {.Type = DomainType::kEngine, .BuildRoot = cwd / ("Build-" + std::to_string(run)), .Checkout = checkout});
}

fs::path FixturePath(fs::path path)
{
#ifdef _WIN32
    path.make_preferred();
    return L"\\\\?\\" + path.native();
#else
    return path;
#endif
}

void RewriteRecord(const fs::path& record, const std::function<void(std::span<char>)>& change)
{
    const auto path = FixturePath(record);
    std::ifstream input{path, std::ios::binary};
    ASSERT_TRUE(input);
    std::vector<char> bytes{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    input.close();

    // 记录格式 v1：版本、键、载荷摘要、载荷长度，然后是值列表。
    constexpr std::size_t kDigestOffset = 4 + 32;
    constexpr std::size_t kPayloadOffset = kDigestOffset + 32 + 8;
    ASSERT_GT(bytes.size(), kPayloadOffset);
    const auto payload = std::span{bytes}.subspan(kPayloadOffset);
    change(payload);
    const auto digest = HashBytes(std::as_bytes(payload));
    auto const digestField = std::as_writable_bytes(std::span{bytes}.subspan(kDigestOffset, digest.Bytes.size()));
    std::ranges::copy(digest.Bytes, digestField.begin());

    std::ofstream output{path, std::ios::binary};
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(output);
}

TEST(DerivedDataCache, CompleteResult)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    int calls = 0;
    const Generator generate = [&]
    {
        ++calls;
        return kOutputs;
    };
    const auto record = domain->Directory / "Records" / request.Key.ToHex();
    std::error_code error;
    {
        auto first = cache->GetOrBuild(request, generate);
        ASSERT_TRUE(first);
        ASSERT_EQ(first->Status(), Outcome::kBuilt)
            << (first->Degradation() ? first->Degradation()->Path.string() + " " + first->Degradation()->Reason : "");
        auto hot = cache->GetOrBuild(request, generate);
        ASSERT_TRUE(hot);
        EXPECT_EQ(hot->Status(), Outcome::kHit);
        EXPECT_EQ(calls, 1);

        fs::resize_file(FixturePath(record), 1, error);
        ASSERT_FALSE(error) << error.message();
        auto rebuilt = cache->GetOrBuild(request, generate);
        ASSERT_TRUE(rebuilt);
        EXPECT_EQ(rebuilt->Values().size(), 2U);
        EXPECT_EQ(calls, 2);
    }

    const auto output = domain->Directory / "Content" / HashBytes(kOutputs.front().Data).ToHex();
    ASSERT_TRUE(fs::remove(FixturePath(output), error)) << error.message();
    auto missing = cache->GetOrBuild(request, generate);
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing->Status(), Outcome::kBuilt);
    EXPECT_EQ(calls, 3);

    constexpr std::size_t kFirstName = 4 + 4;
    constexpr auto kFirstNameLength = 8U;
    constexpr auto kFirstFormatLength = 10U;
    constexpr auto kFirstFormat = kFirstName + kFirstNameLength + 4;
    constexpr auto kFirstLength = kFirstFormat + kFirstFormatLength + 4 + 32;
    constexpr auto kSecondName = kFirstLength + 8 + 4 + 4;
    // 撰写合法封套，故障只落在值字段。
    ASSERT_NO_FATAL_FAILURE(RewriteRecord(record,
                                          [](std::span<char> payload)
                                          {
                                              std::ranges::copy(payload.subspan(kFirstName, kFirstNameLength),
                                                                payload.subspan(kSecondName, kFirstNameLength).begin());
                                          }));
    auto duplicate = cache->GetOrBuild(request, generate);
    ASSERT_TRUE(duplicate);
    EXPECT_EQ(duplicate->Status(), Outcome::kBuilt);
    EXPECT_EQ(calls, 4);

    ASSERT_NO_FATAL_FAILURE(
        RewriteRecord(record, [](std::span<char> payload) { payload.subspan(kFirstFormat).front() = 'X'; }));
    auto wrongFormat = cache->GetOrBuild(request, generate);
    ASSERT_TRUE(wrongFormat);
    EXPECT_EQ(wrongFormat->Status(), Outcome::kBuilt);
    EXPECT_EQ(calls, 5);

    ASSERT_NO_FATAL_FAILURE(
        RewriteRecord(record, [](std::span<char> payload) { payload.subspan(kFirstLength + 7).front() = '\x7f'; }));
    auto tooLong = cache->GetOrBuild(request,
                                     [&]
                                     {
                                         EXPECT_TRUE(fs::exists(FixturePath(output), error)) << error.message();
                                         return generate();
                                     });
    ASSERT_TRUE(tooLong);
    EXPECT_EQ(tooLong->Status(), Outcome::kBuilt);
    EXPECT_EQ(calls, 6);

    auto validated = request;
    validated.Validate = [](std::span<const Value> values) -> Result<void>
    {
        if (values.front().Metadata != Bytes{std::byte{4}})
        {
            return std::unexpected(
                Error{.Stage = ErrorStage::kValidate, .Path = {}, .Key = {}, .Reason = "metadata cannot be decoded"});
        }
        return {};
    };
    auto const invalidRebuild = cache->GetOrBuild(validated, generate);
    EXPECT_FALSE(invalidRebuild);
    EXPECT_EQ(calls, 7);
    EXPECT_FALSE(fs::exists(FixturePath(record), error)) << error.message();
    const auto repaired = cache->GetOrBuild(validated,
                                            [&]
                                            {
                                                ++calls;
                                                auto valid = kOutputs;
                                                valid.front().Metadata = {std::byte{4}};
                                                return valid;
                                            });
    ASSERT_TRUE(repaired);
    EXPECT_EQ(repaired->Status(), Outcome::kBuilt);
    EXPECT_EQ(calls, 8);
    const auto hit = cache->GetOrBuild(validated, generate);
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->Status(), Outcome::kHit);
    EXPECT_EQ(calls, 8);
}

TEST(DerivedDataCache, NoPartialRecord)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    EXPECT_FALSE(cache->GetOrBuild(request, [] { return std::vector<Value>{kOutputs.front()}; }));
    EXPECT_FALSE(cache->GetOrBuild(request,
                                   []
                                   {
                                       auto extra = kOutputs;
                                       extra.push_back(kOutputs.back());
                                       return extra;
                                   }));
    int writesInReadOnly = 0;
    auto readOnly = detail::CacheAccess::Open(
        *domain, {.Mode = CacheMode::kReadOnly},
        {
            .BeforeOperation = [&](const detail::StoreOperation operation, const fs::path&) -> Result<void>
            {
                if (operation != detail::StoreOperation::kRead)
                {
                    ++writesInReadOnly;
                }
                return {};
            },
        });
    ASSERT_TRUE(readOnly);
    auto miss = readOnly->GetOrBuild(request, [] { return kOutputs; });
    ASSERT_TRUE(miss);
    EXPECT_EQ(miss->Status(), Outcome::kDirect);
    ASSERT_TRUE(cache->GetOrBuild(request, [] { return kOutputs; }));
    auto hit = readOnly->GetOrBuild(request, [] { return kOutputs; });
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->Status(), Outcome::kHit);
    EXPECT_EQ(writesInReadOnly, 0);
}

TEST(DerivedDataCache, StorageFailures)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    const auto request = MakeRequest(std::byte{1});
    const auto other = MakeRequest(std::byte{2});
    const auto recordPath = domain->Directory / "Records" / request.Key.ToHex();
    const auto file = FixturePath(recordPath);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);

    int objectInstalls = 0;
    const auto failedObject = HashBytes(kOutputs.back().Data).ToHex();
    auto restricted = detail::CacheAccess::Open(
        *domain, CacheOptions{},
        {
            .BeforeOperation = [&](const detail::StoreOperation operation, const fs::path& path) -> Result<void>
            {
                if (operation == detail::StoreOperation::kWrite && path.filename() == failedObject)
                {
                    return std::unexpected(Error{.Stage = ErrorStage::kWriteRecord,
                                                 .Path = path,
                                                 .Key = {},
                                                 .Reason = "injected write failure",
                                                 .Code = ErrorCode::kIo});
                }
                return {};
            },
            .Observer = {.Callback =
                             [&](const detail::CommitPoint point, const BuildKey&)
                         {
                             if (point == detail::CommitPoint::kObjectInstalled)
                             {
                                 ++objectInstalls;
                             }
                         }},
        });
    ASSERT_TRUE(restricted);
    const auto direct = restricted->GetOrBuild(request, [] { return kOutputs; });
    ASSERT_TRUE(direct);
    ASSERT_TRUE(direct->Degradation());
    EXPECT_EQ(direct->Status(), Outcome::kDirect);
    EXPECT_EQ(direct->Values().size(), 2U);
    EXPECT_EQ(objectInstalls, 1);
    std::error_code error;
    EXPECT_FALSE(fs::exists(file, error)) << error.message();

    ASSERT_TRUE(cache->GetOrBuild(other, [] { return kOutputs; }));
    const Generator fail = [] -> Result<std::vector<Value>>
    {
        return std::unexpected(
            Error{.Stage = ErrorStage::kGenerate, .Path = {}, .Key = {}, .Reason = "injected generation failure"});
    };
    EXPECT_FALSE(cache->GetOrBuild(request, fail));
    EXPECT_FALSE(fs::exists(file, error)) << error.message();
    const auto hot = cache->GetOrBuild(other, fail);
    ASSERT_TRUE(hot);
    EXPECT_EQ(hot->Status(), Outcome::kHit);

    auto unreadable = detail::CacheAccess::Open(
        *domain, CacheOptions{},
        {
            .BeforeOperation = [&](const detail::StoreOperation operation, const fs::path& path) -> Result<void>
            {
                if (operation == detail::StoreOperation::kRead && path.filename() == other.Key.ToHex())
                {
                    return std::unexpected(Error{.Stage = ErrorStage::kReadRecord,
                                                 .Path = path,
                                                 .Key = {},
                                                 .Reason = "injected read failure",
                                                 .Code = ErrorCode::kIo});
                }
                return {};
            },
        });
    ASSERT_TRUE(unreadable);
    const auto unavailable = unreadable->GetOrBuild(other, [] { return kOutputs; });
    ASSERT_TRUE(unavailable);
    ASSERT_TRUE(unavailable->Degradation());
    EXPECT_EQ(unavailable->Status(), Outcome::kDirect);
}

TEST(DerivedDataCache, RefusesReplacedDirectory)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto destination = domain->Root / "Outside";
    std::error_code error;
    fs::create_directories(destination, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::create_directories(FixturePath(domain->Directory), error)) << error.message();
    const auto link = domain->Directory / "Records";
    error = pg::test::CreateDirectoryLink(destination, link);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(OpenCache(*domain, {}));
    const auto lease = cache->GetOrBuild(MakeRequest(std::byte{1}), [] { return kOutputs; });
    if (lease)
    {
        EXPECT_EQ(lease->Status(), Outcome::kDirect);
    }
    EXPECT_TRUE(fs::is_empty(destination, error)) << error.message();
}

#ifndef _WIN32
void ExpectRebuiltLeafLink(const bool content)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    int calls = 0;
    const Generator generate = [&]
    {
        ++calls;
        return kOutputs;
    };
    {
        const auto first = cache->GetOrBuild(request, generate);
        ASSERT_TRUE(first);
        ASSERT_EQ(first->Status(), Outcome::kBuilt);
    }

    const auto leaf = content ? domain->Directory / "Content" / HashBytes(kOutputs.front().Data).ToHex()
                              : domain->Directory / "Records" / request.Key.ToHex();
    const auto outside = domain->Root / "OutsideCache";
    std::error_code error;
    fs::rename(leaf, outside, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink(outside, leaf, error);
    ASSERT_FALSE(error) << error.message();

    auto readOnly = OpenCache(*domain, {.Mode = CacheMode::kReadOnly});
    ASSERT_TRUE(readOnly);
    const auto direct = readOnly->GetOrBuild(request, generate);
    ASSERT_TRUE(direct);
    EXPECT_EQ(direct->Status(), Outcome::kDirect);
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(fs::read_symlink(leaf, error), outside) << error.message();

    const auto rebuilt = cache->GetOrBuild(request, generate);
    ASSERT_TRUE(rebuilt);
    EXPECT_EQ(rebuilt->Status(), Outcome::kBuilt);
    EXPECT_EQ(calls, 3);
    EXPECT_FALSE(fs::is_symlink(fs::symlink_status(leaf, error))) << error.message();
    EXPECT_TRUE(fs::exists(outside, error)) << error.message();
    const auto hot = cache->GetOrBuild(request, generate);
    ASSERT_TRUE(hot);
    EXPECT_EQ(hot->Status(), Outcome::kHit);
    EXPECT_EQ(calls, 3);
}

TEST(DerivedDataCache, RebuildsLinkedRecord) { ExpectRebuiltLeafLink(false); }

TEST(DerivedDataCache, RebuildsLinkedContent) { ExpectRebuiltLeafLink(true); }
#endif

TEST(DerivedDataCache, Nondeterministic)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    ASSERT_TRUE(cache->GetOrBuild(request, [] { return kOutputs; }));
    auto verifier = OpenCache(*domain, {.Mode = CacheMode::kVerify});
    ASSERT_TRUE(verifier);
    const auto conflict = verifier->GetOrBuild(request,
                                               []
                                               {
                                                   auto values = kOutputs;
                                                   values.front().Metadata.push_back(std::byte{9});
                                                   return values;
                                               });
    ASSERT_FALSE(conflict);
    EXPECT_EQ(conflict.error().Code, ErrorCode::kConflict);
    const auto blocked = cache->GetOrBuild(request, [] { return kOutputs; });
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error().Code, ErrorCode::kConflict);
}

void ReplaceIndexWithDirectory(const fs::path& index)
{
    std::error_code error;
    fs::rename(FixturePath(index), FixturePath(index.parent_path() / "index-backup"), error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::create_directory(FixturePath(index), error)) << error.message();
}

TEST(DerivedDataCache, IndexFailurePreservesProcessConflict)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    auto verifier = OpenCache(*domain, {.Mode = CacheMode::kVerify});
    ASSERT_TRUE(cache);
    ASSERT_TRUE(verifier);
    const auto request = MakeRequest(std::byte{1});
    const auto generate = [] { return kOutputs; };
    ASSERT_TRUE(cache->GetOrBuild(request, generate));
    const auto index = domain->Directory / "Locks" / "index";
    const auto conflict = verifier->GetOrBuild(request,
                                               [&]
                                               {
                                                   EXPECT_NO_FATAL_FAILURE(ReplaceIndexWithDirectory(index));
                                                   auto values = kOutputs;
                                                   values.front().Metadata.push_back(std::byte{9});
                                                   return values;
                                               });
    ASSERT_FALSE(conflict);
    EXPECT_EQ(conflict.error().Code, ErrorCode::kConflict);
    EXPECT_NE(conflict.error().Reason.find("current process"), std::string::npos);

    const auto whileUnavailable = cache->GetOrBuild(request, generate);
    EXPECT_FALSE(whileUnavailable);
    if (!whileUnavailable)
    {
        EXPECT_EQ(whileUnavailable.error().Code, ErrorCode::kConflict);
    }

    std::error_code error;
    ASSERT_TRUE(fs::remove(FixturePath(index), error)) << error.message();
    fs::rename(FixturePath(index.parent_path() / "index-backup"), FixturePath(index), error);
    ASSERT_FALSE(error) << error.message();
    const auto afterRecovery = cache->GetOrBuild(request, generate);
    ASSERT_FALSE(afterRecovery);
    EXPECT_EQ(afterRecovery.error().Code, ErrorCode::kConflict);
}

TEST(DerivedDataCache, IndexFailurePreservesPersistentConflict)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    ASSERT_TRUE(cache->GetOrBuild(request, [] { return kOutputs; }));

    // 直接建立磁盘标记，排除本进程登记的影响。
    const auto marker = domain->Directory / "Records" / (request.Key.ToHex() + ".conflict");
    std::ofstream file(FixturePath(marker), std::ios::binary);
    file.close();
    ASSERT_TRUE(file);
    ASSERT_NO_FATAL_FAILURE(ReplaceIndexWithDirectory(domain->Directory / "Locks" / "index"));

    for (const auto mode : {CacheMode::kReadWrite, CacheMode::kReadOnly, CacheMode::kVerify})
    {
        auto reader = OpenCache(*domain, {.Mode = mode});
        ASSERT_TRUE(reader);
        const auto result = reader->GetOrBuild(request,
                                               []
                                               {
                                                   ADD_FAILURE() << "conflict must prevent generation";
                                                   return kOutputs;
                                               });
        EXPECT_FALSE(result);
        if (!result)
        {
            EXPECT_EQ(result.error().Code, ErrorCode::kConflict);
            EXPECT_EQ(result.error().Path, marker);
        }
    }
}

TEST(DerivedDataCache, LowerReadBudgetPreservesRecord)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    const Generator generate = [] { return kOutputs; };
    ASSERT_TRUE(cache->GetOrBuild(request, generate));
    for (const auto budget : {1U, 2U})
    {
        auto restricted = OpenCache(*domain, {.MaxResultBytes = budget});
        ASSERT_TRUE(restricted);
        const auto overBudget = restricted->GetOrBuild(request, {});
        ASSERT_FALSE(overBudget);
        EXPECT_EQ(overBudget.error().Code, ErrorCode::kBudgetExceeded);
    }
    const auto hot = cache->GetOrBuild(request, {});
    ASSERT_TRUE(hot);
    EXPECT_EQ(hot->Status(), Outcome::kHit);
}

enum class ConflictStorage : std::uint8_t
{
    kQuarantineMove,
    kRecordsMove,
    kUnwritable,
};

void ExpectConflictAfterMarkerWriteFailure(const ConflictStorage storage)
{
    const auto domain = MakeDomain();
    ASSERT_TRUE(domain);
    auto cache = OpenCache(*domain, {});
    ASSERT_TRUE(cache);
    const auto request = MakeRequest(std::byte{1});
    const Generator generate = [] { return kOutputs; };
    ASSERT_TRUE(cache->GetOrBuild(request, generate));
    auto verifier = detail::CacheAccess::Open(
        *domain, {.Mode = CacheMode::kVerify},
        {
            .BeforeOperation = [storage](const detail::StoreOperation operation, const fs::path& path) -> Result<void>
            {
                const bool quarantine = path.parent_path().filename() == "Quarantine";
                if ((operation == detail::StoreOperation::kWrite && quarantine) ||
                    (operation == detail::StoreOperation::kMove && quarantine &&
                     storage != ConflictStorage::kQuarantineMove) ||
                    (operation == detail::StoreOperation::kRemove && storage == ConflictStorage::kUnwritable))
                {
                    return std::unexpected(Error{
                        .Stage = ErrorStage::kWriteRecord,
                        .Path = path,
                        .Key = {},
                        .Reason = "injected conflict persistence failure",
                        .Code = ErrorCode::kIo,
                    });
                }
                return {};
            },
        });
    ASSERT_TRUE(verifier);
    const auto conflict = verifier->GetOrBuild(request,
                                               []
                                               {
                                                   auto values = kOutputs;
                                                   values.front().Metadata.push_back(std::byte{9});
                                                   return values;
                                               });
    ASSERT_FALSE(conflict);
    EXPECT_EQ(conflict.error().Code, ErrorCode::kConflict);
    const auto blocked = cache->GetOrBuild(request, generate);
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error().Code, ErrorCode::kConflict);

    const auto markerName = request.Key.ToHex() + ".conflict";
    const auto quarantineMarker = domain->Directory / "Quarantine" / markerName;
    const auto recordsMarker = domain->Directory / "Records" / markerName;
    const auto record = domain->Directory / "Records" / request.Key.ToHex();
    std::error_code error;
    EXPECT_EQ(fs::exists(FixturePath(quarantineMarker), error), storage == ConflictStorage::kQuarantineMove)
        << error.message();
    EXPECT_EQ(fs::exists(FixturePath(recordsMarker), error), storage == ConflictStorage::kRecordsMove)
        << error.message();
    EXPECT_EQ(fs::exists(FixturePath(record), error), storage == ConflictStorage::kUnwritable) << error.message();
    if (storage == ConflictStorage::kUnwritable)
    {
        EXPECT_NE(conflict.error().Reason.find("current process"), std::string::npos);
        return;
    }

    // 新缓存域只拷贝磁盘标记，以排除原缓存域的进程内封禁。
    const auto separate = MakeDomain();
    ASSERT_TRUE(separate);
    ASSERT_NE(domain->Directory, separate->Directory);
    const auto& marker = storage == ConflictStorage::kQuarantineMove ? quarantineMarker : recordsMarker;
    const auto copy = separate->Directory / marker.parent_path().filename() / markerName;
    fs::create_directories(FixturePath(copy.parent_path()), error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::copy_file(FixturePath(marker), FixturePath(copy), error)) << error.message();
    auto reader = OpenCache(*separate, {.Mode = CacheMode::kReadOnly});
    ASSERT_TRUE(reader);
    const auto persisted = reader->GetOrBuild(request, generate);
    ASSERT_FALSE(persisted);
    EXPECT_EQ(persisted.error().Code, ErrorCode::kConflict);
    EXPECT_EQ(persisted.error().Path, copy);
}

TEST(DerivedDataCache, ConflictMarkerFallsBackToRecordMove)
{
    ExpectConflictAfterMarkerWriteFailure(ConflictStorage::kQuarantineMove);
}

TEST(DerivedDataCache, UnwritableQuarantineFallsBackToRecords)
{
    ExpectConflictAfterMarkerWriteFailure(ConflictStorage::kRecordsMove);
}

TEST(DerivedDataCache, UnwritableConflictBlocksOtherCacheInstances)
{
    ExpectConflictAfterMarkerWriteFailure(ConflictStorage::kUnwritable);
}
} // namespace
} // namespace pg::ddc
