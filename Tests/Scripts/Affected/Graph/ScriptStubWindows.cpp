#include <string>
#include <windows.h> // IWYU pragma: keep

// Win32 SDK 通过 windows.h 公开这些进程、环境与句柄 API。
// NOLINTBEGIN(misc-include-cleaner)
int main()
{
    // 原样转交参数尾，保留空格、引号和 CTest 标签正则中的管道符。
    const std::wstring original{GetCommandLineW()};
    const auto split = original.front() == L'"' ? original.find(L'"', 1) + 1 : original.find(L' ');
    std::wstring command;
    for (const wchar_t* variable : {L"PANGU_STUB_PYTHON", L"PANGU_STUB_DRIVER"})
    {
        std::wstring value(32768, L'\0');
        const auto size = GetEnvironmentVariableW(variable, value.data(), static_cast<DWORD>(value.size()));
        if (size == 0 || size >= value.size())
        {
            return 1;
        }
        value.resize(size);
        command += L'"' + value + L"\" ";
    }
    command += L"analyze";
    if (split != std::wstring::npos)
    {
        command += original.substr(split);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process) == 0)
    {
        return 1;
    }
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}
// NOLINTEND(misc-include-cleaner)
