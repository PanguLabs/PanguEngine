#include "MigrationJournal.h"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <span>
#include <string_view>
#include <system_error>

// 仅测试子进程在真实持久化边界退出。生产 CLI 不接受注入参数。
#ifdef _WIN32
// Windows CRT 宽字符入口保留测试路径。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    namespace fs = std::filesystem;
    if (argc != 3)
    {
        return 2;
    }
    const std::span args(argv, static_cast<std::size_t>(argc));
    const fs::path root{args.subspan<1>().front()};
    const auto point = fs::path(args.back()).generic_string();
    const auto receipt = root / "Copy/Build/StageReceipt.json";
    const auto result = pg::build::migration::Apply(
        root / "Migration/plan.json", root / "Copy", root / "Migration/Validation/request.json",
        [&](std::string_view event)
        {
            std::error_code error;
            const bool inject = point == "publish-failed" || point == "publish-error";
            if (inject && event == "publishing")
            {
                fs::rename(receipt, root / "held", error);
            }
            if (inject && event == "publish-failed")
            {
                fs::rename(root / "held", receipt, error);
            }
            if (error || point == event)
            {
                std::_Exit(error ? 3 : 42);
            }
        });
    if (!result)
    {
        std::cerr << result.error() << '\n';
    }
    return result ? 0 : 1;
}
