#include "PathEncoding.h"
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#ifdef _WIN32
#include <corecrt_wprocess.h>
#include <corecrt_wstdlib.h>
#include <process.h>
#include <windows.h> // IWYU pragma: keep

// 这些 SDK 声明依赖 Windows.h 提供的基础类型。
#include <stringapiset.h>
#include <winnls.h>
#else
#include <cerrno>
#include <cstdlib>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace
{
namespace fs = std::filesystem;
using Arguments = std::vector<fs::path>;
using pg::build::plugin::PathToUtf8;

#ifdef _WIN32
// _wspawnv 将参数拼成 CRT 命令行；双引号前及结尾的反斜线必须成倍转义。
std::wstring Quote(const std::wstring& text)
{
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const auto letter : text)
    {
        if (letter == L'\\')
        {
            ++slashes;
            continue;
        }
        result.append(letter == L'"' ? (slashes * 2) + 1 : slashes, L'\\');
        result += letter;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}
#endif

int Run(const Arguments& command)
{
    std::vector<fs::path::string_type> strings;
    strings.reserve(command.size());
    for (const auto& argument : command)
    {
#ifdef _WIN32
        strings.push_back(Quote(argument.native()));
#else
        strings.push_back(argument.native());
#endif
    }
    std::vector<fs::path::value_type*> pointers;
    pointers.reserve(strings.size() + 1);
    for (auto& string : strings)
    {
        pointers.push_back(string.data());
    }
    pointers.push_back(nullptr);
#ifdef _WIN32
    const auto status = _wspawnv(_P_WAIT, command.front().c_str(), pointers.data());
    if (status >= 0)
    {
        return static_cast<int>(status);
    }
#else
    pid_t child{};
    if (posix_spawn(&child, command.front().c_str(), nullptr, nullptr, pointers.data(), environ) == 0)
    {
        int status{};
        while (waitpid(child, &status, 0) < 0)
        {
            if (errno != EINTR)
            {
                return 1;
            }
        }
        if (WIFEXITED(status))
        {
            return WEXITSTATUS(status);
        }
        if (WIFSIGNALED(status))
        {
            return 128 + WTERMSIG(status);
        }
    }
#endif
    std::cerr << "Cannot run " << PathToUtf8(command.front()) << '\n';
    return 1;
}

fs::path Utf8Path(std::string_view text) { return fs::path{std::u8string{text.begin(), text.end()}}; }

struct PathLess
{
    bool operator()(const fs::path& left, const fs::path& right) const
    {
#ifdef _WIN32
        constexpr int kIgnoreCase = 1;
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, kIgnoreCase) == CSTR_LESS_THAN;
#else
        return left < right;
#endif
    }
};

int SelectTargets(const fs::path& requestPath, const fs::path& inputsPath, const fs::path& directory)
{
    std::ifstream request(requestPath);
    std::ifstream inputs(inputsPath, std::ios::binary);
    if (!inputs || !request)
    {
        std::cerr << "Cannot read project request or Ninja input list\n";
        return 1;
    }
    std::set<fs::path, PathLess> paths;
    std::string input;
    while (std::getline(inputs, input, '\0'))
    {
        paths.insert((directory / Utf8Path(input)).lexically_normal());
    }
    std::set<std::string> selected;
    const auto json = nlohmann::json::parse(request, nullptr, false);
    const auto targets = json.find("targets");
    if (targets == json.end() || !targets->is_array() || inputs.bad())
    {
        std::cerr << "Invalid project artifact mapping or unreadable Ninja inputs\n";
        return 1;
    }
    for (const auto& artifact : *targets)
    {
        const auto path = artifact.find("input");
        const auto name = artifact.find("name");
        if (path == artifact.end() || !path->is_string() || name == artifact.end() || !name->is_string())
        {
            std::cerr << "Invalid engine artifact in project request\n";
            return 1;
        }
        if (paths.contains(Utf8Path(path->get_ref<const std::string&>()).lexically_normal()))
        {
            selected.insert(name->get_ref<const std::string&>());
        }
    }
    for (const auto& target : selected)
    {
        std::cout << target << '\n';
    }
    return 0;
}

int Build(const Arguments& args, const fs::path& workingDirectory)
{
    Arguments ninja{PG_REAL_NINJA};
    ninja.insert(ninja.end(), args.begin() + 1, args.end());
    Arguments flags;
    Arguments targets;
    std::string mutatingTool;
    fs::path directory = workingDirectory;
    fs::path buildFile{"build.ninja"};
#ifdef _WIN32
    std::size_t environmentValueSize{};
    const bool stopAtOperand =
        _wgetenv_s(&environmentValueSize, nullptr, 0, L"POSIXLY_CORRECT") == 0 && environmentValueSize != 0;
#else
    const bool stopAtOperand = std::getenv("POSIXLY_CORRECT") != nullptr;
#endif
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        const auto argument = PathToUtf8(args.at(i));
        const bool operand = !argument.starts_with('-') || argument == "-";
        if (argument == "--" || (stopAtOperand && operand))
        {
            const std::span remaining{args};
            const auto names = remaining.subspan(argument == "--" ? i + 1 : i);
            targets.insert(targets.end(), names.begin(), names.end());
            break;
        }
        if (operand)
        {
            targets.push_back(args.at(i));
            continue;
        }
        auto options = std::string_view{argument}.substr(1);
        if (options.starts_with('-'))
        {
            options.remove_prefix(1);
            const auto equals = options.find('=');
            const auto name = options.substr(0, equals);
            // 唯一前缀可命中长选项。version 与 verbose 的歧义前缀也直接交给 Ninja 诊断。
            if (std::string_view{"version"}.starts_with(name) || std::string_view{"help"}.starts_with(name))
            {
                return Run(ninja);
            }
            if (std::string_view{"verbose"}.starts_with(name) || std::string_view{"quiet"}.starts_with(name))
            {
#ifndef _WIN32
                if (equals != std::string_view::npos)
                {
                    return Run(ninja);
                }
#endif
                flags.push_back(args.at(i));
                continue;
            }
#ifndef _WIN32
            return Run(ninja);
#endif
            // Windows Ninja 内置的 getopt 对未匹配的长选项继续解析为一组短选项。
        }
        const auto offset = options.find_first_not_of('v');
        if (offset == std::string_view::npos)
        {
            flags.emplace_back("-v");
            continue;
        }
        const char option = options.at(offset);
        if (std::string_view{"hn"}.contains(option))
        {
            return Run(ninja);
        }
        if (!std::string_view{"Cfjkldwt"}.contains(option))
        {
            return Run(ninja);
        }
        if (offset != 0)
        {
            flags.emplace_back("-v");
        }
        auto embedded = options.substr(offset + 1);
#ifdef _WIN32
        // 嵌入值可带一个 '='。空嵌入值仍消费下一个完整参数。
        if (embedded.starts_with('='))
        {
            embedded.remove_prefix(1);
        }
#endif
        if (embedded.empty() && i + 1 == args.size())
        {
            return Run(ninja);
        }
        const auto value = embedded.empty() ? args.at(++i) : Utf8Path(embedded);
        if (option == 't')
        {
            if (value != "clean" && value != "cleandead" && value != "recompact" && value != "restat")
            {
                return Run(ninja);
            }
            mutatingTool = PathToUtf8(value);
            break;
        }
        if (option == 'C')
        {
            directory = workingDirectory / value;
        }
        else if (option == 'f')
        {
            buildFile = value;
        }
        else if ((option == 'd' || option == 'w') && value == "list")
        {
            return Run(ninja);
        }
        else
        {
            flags.emplace_back(std::string{"-"} + option);
            flags.push_back(value);
        }
    }
    std::error_code error;
    directory = fs::canonical(directory, error);
    if (error)
    {
        return Run(ninja);
    }
    auto identity = directory / "ProjectBuildIdentity.cmake";
    if (!fs::exists(identity, error) && !error)
    {
        identity = directory / "EngineBuildIdentity.cmake";
    }
    if (!fs::exists(identity, error))
    {
        // CMake 的编译器探测使用临时二进制目录，直接驱动其中的小图。
        if (error || fs::exists(directory / ".pangu-config-root", error) || error)
        {
            std::cerr << "Project build identity missing at " << PathToUtf8(directory) << '\n';
            return 1;
        }
        return Run(ninja);
    }
    // 交给文件系统判断大小写、硬链接和符号链接是否指向同一份正式图。
    if (!fs::equivalent(directory / buildFile, directory / "build.ninja", error))
    {
        if (error && error != std::errc::no_such_file_or_directory)
        {
            std::cerr << "Cannot identify Ninja build file: " << error.message() << '\n';
            return 1;
        }
        return Run(ninja);
    }
    if (mutatingTool.empty() && !targets.empty() &&
        std::ranges::all_of(targets, [](const fs::path& target) { return target == "help"; }))
    {
        ninja = {PG_REAL_NINJA, "-C", directory, "-f", buildFile};
        ninja.insert(ninja.end(), flags.begin(), flags.end());
        ninja.emplace_back("-t");
        ninja.emplace_back("targets");
        // Project 可直接查询已生成的消费图。Engine 的 help 先在锁内恢复本身的插件选择。
        if (identity.filename() == "ProjectBuildIdentity.cmake")
        {
            return Run(ninja);
        }
    }
    const auto operation =
        mutatingTool.empty() ? "-DprojectBuild=" + PathToUtf8(directory, true) : "-DnativeToolBuild=" + mutatingTool;
    Arguments prepare{
        PG_CMAKE,
        Utf8Path(operation),
        Utf8Path("-Dlauncher=" + PathToUtf8(args.front(), true)),
        "-P",
        identity,
        "--",
        std::to_string(flags.size()),
        std::to_string(targets.size()),
    };
    prepare.insert(prepare.end(), flags.begin(), flags.end());
    prepare.insert(prepare.end(), targets.begin(), targets.end());
    prepare.insert(prepare.end(), ninja.begin() + 1, ninja.end());
    return Run(prepare);
}

bool IsLauncherVersion(std::string_view version)
{
    return version.size() == 20 && version.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}
} // namespace

#ifdef _WIN32
// Windows CRT 的宽字符入口保留原生 Unicode 参数。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    std::error_code error;
    const auto directory = fs::current_path(error);
    if (error)
    {
        std::cerr << "Cannot determine working directory: " << error.message() << '\n';
        return 1;
    }
    const std::span raw(argv, static_cast<std::size_t>(argc));
    Arguments arguments(raw.begin(), raw.end());
    const auto entry = directory / arguments.front();
    arguments.front() = entry;
    if (entry.parent_path().filename() == "Launcher")
    {
        std::string version;
        if (!(std::ifstream(entry.parent_path() / "Current") >> version) || !IsLauncherVersion(version))
        {
            std::cerr << "Missing or invalid project launcher version\n";
            return 1;
        }
        arguments.front() = entry.parent_path() / version / entry.filename();
        return Run(arguments);
    }
#ifdef _WIN32
    if (arguments.size() == 3 && arguments.at(1) == "--pangu-update-current")
    {
        // 旧固定入口在等待子进程时保持 Current 打开，只允许原位写。定长更新避免临时截断为零字节。
        const auto version = PathToUtf8(arguments.at(2));
        const auto pointer = entry.parent_path() / "Launcher" / "Current";
        std::fstream current(pointer);
        current.seekg(0, std::ios::end);
        if (!IsLauncherVersion(version) || current.tellg() != static_cast<std::streamoff>(version.size()))
        {
            return 1;
        }
        current.seekp(0);
        current << version;
        current.close();
        return current ? 0 : 1;
    }
#endif
    if (arguments.size() == 4 && arguments.at(1) == "--pangu-select")
    {
        return SelectTargets(arguments.at(2), arguments.at(3), directory);
    }
    return Build(arguments, directory);
}
