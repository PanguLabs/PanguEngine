#include <windows.h> // IWYU pragma: keep

#include <array>
#include <cstdio>
#include <cstdlib>
#include <debugapi.h>
#include <errhandlingapi.h>
#include <fileapi.h>
#include <filesystem>
#include <handleapi.h>
#include <libloaderapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <print>
#include <processthreadsapi.h>
#include <psapi.h>
#include <span>
#include <string>
#include <string_view>
#include <winbase.h>
#include <winnt.h>

namespace
{
// 调试事件在目标线程恢复前交付，短暂映射也能留下记录。
bool ReportLoad(const LOAD_DLL_DEBUG_INFO& load, HANDLE process)
{
    std::array<wchar_t, 32768> path{};
    DWORD size{};
    if (load.hFile != nullptr)
    {
        size =
            GetFinalPathNameByHandleW(load.hFile, path.data(), static_cast<DWORD>(path.size()), FILE_NAME_NORMALIZED);
        CloseHandle(load.hFile);
    }
    if (size == 0 || size >= path.size())
    {
        size = K32GetMappedFileNameW(process, load.lpBaseOfDll, path.data(), static_cast<DWORD>(path.size()));
    }
    if (size == 0 || size >= path.size())
    {
        return false;
    }
    const auto name = std::filesystem::path(std::wstring_view(path.data(), size)).filename();
    const auto utf8 = name.u8string();
    std::println("loaded {}", std::string(utf8.begin(), utf8.end()));
    return true;
}

int Observe(const wchar_t* executable, std::wstring_view fixture, bool scene = false)
{
    std::wstring command = L"\"";
    command += executable;
    command += L'"';
    if (!fixture.empty())
    {
        command += scene ? L" --scene \"" : L" --probe \"";
        command += fixture;
        command += L'"';
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE, DEBUG_ONLY_THIS_PROCESS, nullptr, nullptr,
                       &startup, &child) == FALSE)
    {
        return EXIT_FAILURE;
    }
    CloseHandle(child.hThread);
    int result = EXIT_FAILURE;
    bool initialBreakpoint = true;
    DEBUG_EVENT event{};
    while (WaitForDebugEvent(&event, INFINITE) != FALSE)
    {
        DWORD disposition = DBG_CONTINUE;
        // Win32 要求按 dwDebugEventCode 读取 DEBUG_EVENT 对应的 union 成员。
        // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
        if (event.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT && event.u.CreateProcessInfo.hFile != nullptr)
        {
            CloseHandle(event.u.CreateProcessInfo.hFile);
        }
        if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT && !ReportLoad(event.u.LoadDll, child.hProcess))
        {
            break;
        }
        if (event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
        {
            if (initialBreakpoint && event.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT)
            {
                initialBreakpoint = false;
            }
            else
            {
                disposition = DBG_EXCEPTION_NOT_HANDLED;
            }
        }
        const bool exited = event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT;
        if (ContinueDebugEvent(event.dwProcessId, event.dwThreadId, disposition) == FALSE)
        {
            break;
        }
        if (exited)
        {
            result = event.u.ExitProcess.dwExitCode == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
            break;
        }
        // NOLINTEND(cppcoreguidelines-pro-type-union-access)
    }
    CloseHandle(child.hProcess);
    return result;
}

int Probe(const wchar_t* fixture)
{
    auto* const library = LoadLibraryW(fixture);
    if (library == nullptr || FreeLibrary(library) == FALSE || GetModuleHandleW(fixture) != nullptr)
    {
        return EXIT_FAILURE;
    }
    std::puts("probe-released");
    return EXIT_SUCCESS;
}
} // namespace

// Windows CRT 按固定名称查找宽字符入口。
// NOLINTNEXTLINE(misc-use-internal-linkage, readability-identifier-naming)
int wmain(int argc, wchar_t** argv)
{
    const auto args = std::span{argv, static_cast<std::size_t>(argc)};
    if (args.size() == 4 && std::wstring_view{args.subspan(2).front()} == L"--scene" &&
        !std::wstring_view{args.back()}.contains(L'"'))
    {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        return Observe(args.subspan(1).front(), args.back(), true);
    }
    if (args.size() == 2)
    {
        return Observe(args.back(), {});
    }
    if (args.size() == 3 && std::filesystem::path(args.back()).is_absolute())
    {
        const std::wstring_view option{args.subspan(1).front()};
        if (option == L"--control")
        {
            return Observe(args.front(), args.back());
        }
        if (option == L"--probe")
        {
            return Probe(args.back());
        }
    }
    return EXIT_FAILURE;
}
