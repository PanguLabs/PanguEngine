#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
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

namespace pg::build::test
{
namespace fs = std::filesystem;
[[nodiscard]] inline int RunCMakeScript(const fs::path& script)
{
    const fs::path command{PANGU_COOK_CMAKE};
    const std::array arguments{command, fs::path("-P"), script};
    std::array<fs::path::string_type, arguments.size()> strings;
    std::array<fs::path::value_type*, arguments.size() + 1U> pointers{};
    for (std::size_t index{}; index < arguments.size(); ++index)
    {
#ifdef _WIN32
        strings.at(index) = L"\"" + arguments.at(index).native() + L"\"";
#else
        strings.at(index) = arguments.at(index).native();
#endif
        pointers.at(index) = strings.at(index).data();
    }
#ifdef _WIN32
    return static_cast<int>(_wspawnv(_P_WAIT, command.c_str(), pointers.data()));
#else
    pid_t process{};
#ifdef __APPLE__
    auto* const environment = *_NSGetEnviron();
#else
    auto* const environment = environ;
#endif
    if (posix_spawn(&process, command.c_str(), nullptr, nullptr, pointers.data(), environment) != 0)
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
} // namespace pg::build::test
