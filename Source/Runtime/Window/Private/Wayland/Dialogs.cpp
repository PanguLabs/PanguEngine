#include "Dialogs.h"
#include "Clipboard.h"
#include "WindowState.h"
#include <Result.h>
#include <Window.h>
#include <array>
#include <cerrno>
#include <cstddef>
#include <expected>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/types.h> // IWYU pragma: keep
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace pg::window::detail
{
namespace
{
// 文本与选项全部独立传参。stdout 只用于接收 zenity 的额外按钮标签。
// glibc 通过内部头转发 <sys/types.h> 中的 pid_t。
// NOLINTNEXTLINE(misc-include-cleaner)
[[nodiscard]] Result<pid_t> SpawnDialog(const char* tool, std::vector<std::string> arguments, int output)
{
    posix_spawn_file_actions_t actions{};
    if (const int error = posix_spawn_file_actions_init(&actions); error != 0)
    {
        return FailErrno(Failure::kDialog, error);
    }
    pid_t pid{};
    int error = posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO);
    if (error == 0)
    {
        std::vector<char*> argv;
        argv.reserve(arguments.size() + 1);
        for (auto& argument : arguments)
        {
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);
        error = posix_spawnp(&pid, tool, &actions, nullptr, argv.data(), environ);
    }
    posix_spawn_file_actions_destroy(&actions);
    return error == 0 ? Result<pid_t>{pid} : FailErrno(Failure::kDialog, error);
}
} // namespace

Result<DialogChoice> InterpretDialog(int exitCode, std::string_view output)
{
    if ((exitCode == 0 || exitCode == 1) && output == "Discard\n")
    {
        return DialogChoice::kDiscard;
    }
    if (exitCode == 0 && output.empty())
    {
        return DialogChoice::kSave;
    }
    if (exitCode == 1 && output.empty())
    {
        return DialogChoice::kCancel;
    }
    return Fail(Failure::kDialog);
}

Result<DialogChoice> RunDialog(const char* tool, std::string_view message, bool confirm)
{
    if (message.contains('\0'))
    {
        return Fail(Failure::kInvalidArgument);
    }
    std::vector<std::string> args{
        tool,
        confirm ? "--question" : "--error",
        "--no-markup",
        "--text=" + std::string(message),
    };
    if (confirm)
    {
        args.insert(args.end(),
                    {"--ok-label=Save", "--cancel-label=Cancel", "--extra-button=Discard", "--default-cancel"});
    }
    std::array<int, 2> fds{};
    if (pipe2(fds.data(), O_CLOEXEC) < 0)
    {
        return FailErrno(Failure::kDialog, errno);
    }
    const ClipboardFd reader{fds.front()};
    const auto child = [&]
    {
        const ClipboardFd writer{fds.back()};
        return SpawnDialog(tool, std::move(args), writer.Get());
    }();
    if (!child)
    {
        return std::unexpected(child.error());
    }
    std::string output;
    std::array<char, 128> buffer{};
    int readError{};
    while (true)
    {
        const auto count = read(reader.Get(), buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            readError = count < 0 ? errno : 0;
            break;
        }
        // 只保存可匹配按钮标签的短输出，继续排空，保证子进程能退出。
        if (output.size() < buffer.size())
        {
            output.append(buffer.data(), static_cast<std::size_t>(count));
        }
    }
    int status{};
    auto ended = waitpid(*child, &status, 0);
    while (ended < 0 && errno == EINTR)
    {
        ended = waitpid(*child, &status, 0);
    }
    if (ended < 0)
    {
        return FailErrno(Failure::kDialog, errno);
    }
    if (readError != 0)
    {
        return FailErrno(Failure::kDialog, readError);
    }
    // POSIX 通过 <sys/wait.h> 提供用于解释子进程退出状态的宏。
    // NOLINTBEGIN(misc-include-cleaner)
    if (!WIFEXITED(status))
    {
        return Fail(Failure::kDialog);
    }
    return InterpretDialog(WEXITSTATUS(status), output);
    // NOLINTEND(misc-include-cleaner)
}
} // namespace pg::window::detail

namespace pg::window
{
Result<DialogChoice> Window::ConfirmUnsaved(std::string_view message)
{
    if (auto ready = State->CheckIdle(); !ready)
    {
        return std::unexpected(ready.error());
    }
    return detail::RunDialog("zenity", message, true);
}

Status Window::ShowError(std::string_view message)
{
    if (auto ready = State->CheckIdle(); !ready)
    {
        return ready;
    }
    const auto result = detail::RunDialog("zenity", message, false);
    return result ? Status{} : std::unexpected(result.error());
}
} // namespace pg::window
