#include "Result.h"
#include "Window.h"
#include "WindowState.h"
#include <algorithm>
#include <climits>
#include <cstddef>
#include <errhandlingapi.h>
#include <expected>
#include <memory>
#include <minwindef.h>
#include <span>
#include <string>
#include <string_view>
#include <stringapiset.h>
#include <tuple>
#include <type_traits>
#include <winbase.h>
#include <windef.h>
#include <winnls.h>
#include <winuser.h>

namespace pg::window
{
namespace detail
{
namespace
{
Result<std::string> Decode(std::span<const wchar_t> buffer)
{
    const auto end = std::ranges::find(buffer, L'\0');
    if (end == buffer.end() || end - buffer.begin() > INT_MAX)
    {
        return Fail(Failure::kInvalidArgument);
    }
    const int length = static_cast<int>(end - buffer.begin());
    if (length == 0)
    {
        return std::string{};
    }
    const int bytes =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, buffer.data(), length, nullptr, 0, nullptr, nullptr);
    if (bytes == 0)
    {
        return Fail(Failure::kInvalidArgument, GetLastError());
    }
    std::string text(static_cast<std::size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, buffer.data(), length, text.data(), bytes, nullptr,
                            nullptr) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return text;
}
} // namespace
Status WriteClipboardText(HWND owner, std::string_view text, const ClipboardApi& api)
{
    const auto wide = ToWide(text);
    if (!wide)
    {
        return std::unexpected(wide.error());
    }
    std::unique_ptr<std::remove_pointer_t<HGLOBAL>, decltype(&GlobalFree)> memory(
        GlobalAlloc(GMEM_MOVEABLE, (wide->size() + 1) * sizeof(wchar_t)), GlobalFree);
    if (!memory)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    auto* const dest = static_cast<wchar_t*>(GlobalLock(memory.get()));
    if (dest == nullptr)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    const std::span output(dest, wide->size() + 1);
    std::ranges::copy(*wide, output.begin());
    output.back() = L'\0';
    GlobalUnlock(memory.get());
    if (api.Open(owner) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    Status result;
    if ((api.Empty() == 0) || (api.Set(CF_UNICODETEXT, memory.get()) == nullptr))
    {
        result = Fail(Failure::kNative, GetLastError());
    }
    else
    {
        // 系统已接管此 HGLOBAL；此处有意放弃本地 RAII 所有权。
        std::ignore = memory.release();
    }
    if ((api.Close() == 0) && result)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return result;
}
Result<std::string> ReadClipboardText(HWND owner, const ClipboardApi& api)
{
    if (api.Open(owner) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    auto* const memory = api.Get(CF_UNICODETEXT);
    const auto* const chars = (memory != nullptr) ? static_cast<const wchar_t*>(GlobalLock(memory)) : nullptr;
    Result<std::string> result = Fail(Failure::kNative, GetLastError());
    if (chars != nullptr)
    {
        result = Decode({chars, GlobalSize(memory) / sizeof(wchar_t)});
        GlobalUnlock(memory);
    }
    if ((api.Close() == 0) && result)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return result;
}
} // namespace detail
Result<std::string> Window::ReadClipboard()
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return std::unexpected(ready.error());
    }
    return detail::ReadClipboardText(State->Handle, {});
}
Status Window::WriteClipboard(std::string_view text)
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return ready;
    }
    return detail::WriteClipboardText(State->Handle, text, {});
}
} // namespace pg::window
