#include "DesktopPublish.h"
#include "PathEncoding.h"
#include "StageCommand.h"

#include <DerivedDataKey.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace
{
namespace fs = std::filesystem;
using pg::build::DesktopPublishPoint;
using namespace std::chrono_literals;

[[nodiscard]] pg::ddc::Result<void> Synchronize(const fs::path& directory, const fs::path& name, bool pause)
{
    if (pause)
    {
        std::ofstream marker(directory / name);
        marker.close();
        const auto deadline = std::chrono::steady_clock::now() + 20s;
        while (marker && std::chrono::steady_clock::now() < deadline)
        {
            std::error_code error;
            if (fs::is_regular_file(directory / "resume", error))
            {
                return {};
            }
            std::this_thread::sleep_for(5ms);
        }
    }
    return std::unexpected(pg::ddc::Error{.Key = pg::build::plugin::PathToUtf8(name), .Reason = "同步点注入故障"});
}
} // namespace

#ifdef _WIN32
// Windows CRT 宽字符入口保留测试路径。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 6)
    {
        return 2;
    }
    const std::span args(argv, static_cast<std::size_t>(argc));
    const fs::path request = args.subspan<1, 1>().front();
    const fs::path batch = args.subspan<2, 1>().front();
    const fs::path mailbox = args.subspan<3, 1>().front();
    const fs::path point = args.subspan<4, 1>().front();
    const fs::path operation = args.subspan<5, 1>().front();
    const auto requestName = pg::build::plugin::PathToUtf8(request, true);
    const auto batchName = pg::build::plugin::PathToUtf8(batch);
    const std::array<std::string_view, 4> command{"--request", requestName, "--batch", batchName};
    using Point = std::pair<DesktopPublishPoint, std::string_view>;
    constexpr std::array kPoints{
        Point{DesktopPublishPoint::kWriteSupportMarker, "write-support-marker"},
        Point{DesktopPublishPoint::kWriteSupportFile, "write-support-file"},
        Point{DesktopPublishPoint::kCopy, "copy"},
        Point{DesktopPublishPoint::kSynchronize, "synchronize"},
        Point{DesktopPublishPoint::kReplaceEntry, "replace-entry"},
        Point{DesktopPublishPoint::kVerifyTarget, "verify-target"},
        Point{DesktopPublishPoint::kRevalidateInputs, "revalidate-inputs"},
        Point{DesktopPublishPoint::kReopenFrameworkSources, "reopen-framework-sources"},
        Point{DesktopPublishPoint::kRecordPublication, "record-publication"},
        Point{DesktopPublishPoint::kReceipt, "receipt"},
    };
    const auto observer = [&](DesktopPublishPoint reached) -> pg::ddc::Result<void>
    {
        for (const auto& [phase, name] : kPoints)
        {
            if (reached == phase && point == name)
            {
                return Synchronize(mailbox, point, operation == "pause");
            }
        }
        return {};
    };
    const std::ofstream output(mailbox / "stdout", std::ios::binary);
    const std::ofstream errors(mailbox / "stderr", std::ios::binary);
    if (!output || !errors)
    {
        return 2;
    }
    auto* const previousOutput = std::cout.rdbuf(output.rdbuf());
    auto* const previousErrors = std::cerr.rdbuf(errors.rdbuf());
    const auto result = pg::build::RunAssetStage(command, observer);
    std::cout.rdbuf(previousOutput);
    std::cerr.rdbuf(previousErrors);
    if (result == 0)
    {
        const std::ofstream downstream(mailbox / "downstream");
        if (!downstream)
        {
            return 2;
        }
    }
    return result;
}
