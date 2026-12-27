#include "GeometryOutput.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <thread>

int main()
{
    // Forge 将验证子进程的工作目录设为私有暂存目录。
    std::error_code error;
    const auto work = std::filesystem::current_path(error);
    if (error)
    {
        return 1;
    }
    std::ofstream started(work.parent_path() / "validator-started");
    started.close();
    if (!started)
    {
        return 1;
    }
    if (std::filesystem::exists(work.parent_path() / "validator-exit-3", error))
    {
        // 模拟 UCRT abort 的退出码，不出具完成凭据。
        return 3;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
    const auto release = work.parent_path() / "validator-release";
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (std::filesystem::exists(release, error) || error)
        {
            if (error || !std::filesystem::create_directory(work / pg::build::kValidGeometryCompletion, error))
            {
                return 1;
            }
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    return 1;
}
