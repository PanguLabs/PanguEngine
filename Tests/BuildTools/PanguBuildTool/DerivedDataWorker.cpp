#include "CacheObserver.h"
#include "DerivedDataCache.h"
#include "DerivedDataKey.h"
#include "RecordStore.h"

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace
{
namespace fs = std::filesystem;
using namespace pg::ddc;

bool Signal(const fs::path& path)
{
    std::ofstream signal(path, std::ios::binary);
    signal.close();
    return static_cast<bool>(signal);
}

bool Await(const fs::path& path)
{
    const auto deadline = std::chrono::steady_clock::now() + 15s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::error_code error;
        if (fs::exists(path, error))
        {
            return true;
        }
        std::this_thread::sleep_for(5ms);
    }
    return false;
}

int Run(const fs::path& root, const fs::path& mailbox, const std::string& mode, const std::string& variant)
{
    const Domain domain{.Type = DomainType::kEngine, .Root = root, .Directory = root / "Cache"};
    const bool other = variant == "b";
    const Value value{.Spec = {.Name = other ? "name-b" : "name-a", .Format = "raw", .Version = 1},
                      .Data = {std::byte{'P'}},
                      .Metadata = {other ? std::byte{'b'} : std::byte{'a'}}};
    Request request{};
    request.ExpectedValues.push_back(value.Spec);
    request.Key.Bytes.front() = other ? std::byte{2} : std::byte{1};
    const bool multiValue = mode == "pause-multi";
    auto secondary = value;
    secondary.Spec.Name = "secondary";
    secondary.Data = {std::byte{'Q'}};
    if (multiValue)
    {
        request.ExpectedValues.push_back(secondary.Spec);
    }
    const bool verify = mode == "conflict";
    CacheOptions options{};
    if (verify)
    {
        options.Mode = CacheMode::kVerify;
    }
    else if (mode == "readonly")
    {
        options.Mode = CacheMode::kReadOnly;
    }
    bool synchronized = true;
    bool signaledInstall = false;
    auto cache = detail::CacheAccess::Open(
        domain, options,
        {
            .BeforeOperation = [&](const detail::StoreOperation operation, const fs::path& path) -> Result<void>
            {
                if (mode == "pause-cleanup" && operation == detail::StoreOperation::kRemove &&
                    path.parent_path().filename() == "Content")
                {
                    synchronized = Signal(mailbox / "deleting") && Await(mailbox / "release");
                }
                if (verify && operation != detail::StoreOperation::kRead &&
                    path.parent_path().filename() == "Quarantine")
                {
                    return std::unexpected(Error{.Stage = ErrorStage::kWriteRecord,
                                                 .Path = path,
                                                 .Key = {},
                                                 .Reason = "quarantine unavailable",
                                                 .Code = ErrorCode::kIo});
                }
                return {};
            },
            .Observer = {.Callback =
                             [&](const detail::Checkpoint point, const BuildKey&)
                         {
                             if (point == detail::Checkpoint::kKeyContended)
                             {
                                 synchronized = Signal(mailbox / "contended");
                             }
                             if ((mode == "pause-install" || multiValue) &&
                                 point == detail::Checkpoint::kObjectInstalled && !signaledInstall)
                             {
                                 signaledInstall = true;
                                 synchronized = Signal(mailbox / "installed") && Await(mailbox / "release");
                             }
                         }},
        });
    if (!cache || !Signal(mailbox / "started"))
    {
        return 1;
    }
    if (mode == "pause-cleanup")
    {
        return cache->Cleanup() && synchronized ? 0 : 5;
    }
    const auto result = cache->GetOrBuild(
        request,
        [&] -> Result<std::vector<Value>>
        {
            if (!Signal(mailbox / "generated") || ((mode == "pause" || mode == "fail") && !Await(mailbox / "release")))
            {
                return std::unexpected(Error{
                    .Stage = ErrorStage::kGenerate, .Path = mailbox, .Key = {}, .Reason = "worker barrier failed"});
            }
            if (mode == "fail")
            {
                return std::unexpected(Error{.Stage = ErrorStage::kGenerate,
                                             .Path = root / "failure-input",
                                             .Key = {},
                                             .Reason = "injected failure",
                                             .Code = ErrorCode::kIo});
            }
            auto actual = value;
            if (verify)
            {
                actual.Metadata = {std::byte{'c'}};
            }
            if (multiValue)
            {
                return std::vector{std::move(actual), secondary};
            }
            return std::vector{std::move(actual)};
        });
    if (!synchronized)
    {
        return 5;
    }
    std::ofstream output(mailbox / "result", std::ios::binary);
    if (!result)
    {
        const auto& error = result.error();
        output << static_cast<int>(error.Stage) << ' ' << static_cast<int>(error.Code) << ' ' << error.Key << ' '
               << error.Path.filename().string() << ' ' << error.Reason << '\n';
        output.close();
        return output ? 2 : 3;
    }
    const auto& actual = result->Values().front();
    output << actual.Spec.Name << ' ' << std::to_integer<char>(actual.Data.front()) << ' '
           << std::to_integer<char>(actual.Metadata.front()) << ' ' << static_cast<int>(result->Status());
    if (const auto& failure = result->Degradation())
    {
        output << ' ' << failure->Path.string() << ' ' << failure->Reason;
    }
    output << '\n';
    output.close();
    if (!output)
    {
        return 3;
    }
    if (mode == "hold" && (!Signal(mailbox / "leased") || !Await(mailbox / "release")))
    {
        return 5;
    }
    return 0;
}
} // namespace

#ifdef _WIN32
// Windows CRT 查找宽字符入口，保留其名称与外部链接。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 5)
    {
        return 4;
    }
    const std::span arguments(argv, static_cast<std::size_t>(argc));
    return Run(arguments.subspan(1).front(), arguments.subspan(2).front(),
               fs::path{arguments.subspan(3).front()}.string(), fs::path{arguments.subspan(4).front()}.string());
}
