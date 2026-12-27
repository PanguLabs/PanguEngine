#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string_view>

#ifdef _WIN32
#include <process.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
#include <unistd.h>
#endif
#endif

namespace pg::asset_tools::test
{
namespace fs = std::filesystem;

inline int RunWorker(const fs::path& project, const fs::path& cache, const fs::path& output, std::string_view mode,
                     std::string_view configuration)
{
    const fs::path worker{PANGU_ASSET_DATABASE_WORKER};
    const std::array arguments{worker, project, cache, output, fs::path{mode}, fs::path{configuration}};
    std::array<fs::path::string_type, arguments.size()> strings;
    std::array<fs::path::value_type*, arguments.size() + 1U> pointers{};
    for (std::size_t index = 0; index < arguments.size(); ++index)
    {
#ifdef _WIN32
        // 用例参数均为文件，或没有结尾分隔符的目录。
        strings.at(index) = L"\"" + arguments.at(index).native() + L"\"";
#else
        strings.at(index) = arguments.at(index).native();
#endif
        pointers.at(index) = strings.at(index).data();
    }
#ifdef _WIN32
    return static_cast<int>(_wspawnv(_P_WAIT, worker.c_str(), pointers.data()));
#else
    pid_t process{};
#ifdef __APPLE__
    auto* const environment = *_NSGetEnviron();
#else
    auto* const environment = environ;
#endif
    if (posix_spawn(&process, worker.c_str(), nullptr, nullptr, pointers.data(), environment) != 0)
    {
        return -1;
    }
    int status{};
    while (waitpid(process, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            return -1;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

inline void ReadWorkerOutput(const fs::path& output, nlohmann::json& result)
{
    std::ifstream stream(output, std::ios::binary);
    ASSERT_TRUE(stream);
    result = nlohmann::json::parse(stream, nullptr, false);
    ASSERT_FALSE(result.is_discarded());
}
} // namespace pg::asset_tools::test
