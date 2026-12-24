#include "Clipboard.h"
#include "WindowState.h"

namespace pg::window::detail
{
std::optional<std::string> ToUtf8(NSString* text)
{
    NSData* const data = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (data == nil)
    {
        return std::nullopt;
    }
    return data.length == 0 ? std::string{} : std::string(static_cast<const char*>(data.bytes), data.length);
}

Result<std::string> ReadPasteboardText(id<PanguMacTextPasteboard> pasteboard)
{
    if (pasteboard == nil)
    {
        return Fail(Failure::kNative);
    }
    NSString* const text = [pasteboard stringForType:NSPasteboardTypeString];
    if (text == nil)
    {
        return std::string{};
    }
    if (auto utf8 = ToUtf8(text))
    {
        return std::move(*utf8);
    }
    return Fail(Failure::kNative);
}

Status WritePasteboardText(id<PanguMacTextPasteboard> pasteboard, std::string_view text)
{
    if (pasteboard == nil)
    {
        return Fail(Failure::kNative);
    }
    NSString* const native = text.empty() ? @""
                                          : [[NSString alloc] initWithBytes:text.data()
                                                                     length:text.size()
                                                                   encoding:NSUTF8StringEncoding];
    if (native == nil)
    {
        return Fail(Failure::kInvalidArgument);
    }
    [pasteboard clearContents];
    return [pasteboard setString:native forType:NSPasteboardTypeString] == YES ? Status{} : Fail(Failure::kNative);
}
} // namespace pg::window::detail

namespace pg::window
{
Result<std::string> Window::ReadClipboard()
{
    @autoreleasepool
    {
        if (const auto open = State->CheckOpen(); !open)
        {
            return std::unexpected(open.error());
        }
        return detail::ReadPasteboardText(NSPasteboard.generalPasteboard);
    }
}

Status Window::WriteClipboard(std::string_view text)
{
    @autoreleasepool
    {
        if (const auto open = State->CheckOpen(); !open)
        {
            return open;
        }
        return detail::WritePasteboardText(NSPasteboard.generalPasteboard, text);
    }
}
} // namespace pg::window
