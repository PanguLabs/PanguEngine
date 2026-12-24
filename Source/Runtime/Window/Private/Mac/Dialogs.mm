#include "WindowState.h"

namespace pg::window
{
namespace
{
[[nodiscard]] Result<NSModalResponse> ShowAlert(detail::WindowState& state, std::string_view message, bool confirm)
{
    if (const auto open = state.CheckOpen(); !open)
    {
        return std::unexpected(open.error());
    }
    NSString* const text = detail::ToNSString(message);
    if (text == nil)
    {
        return detail::Fail(detail::Failure::kInvalidArgument);
    }
    NSAlert* const alert = [NSAlert new];
    alert.alertStyle = confirm ? NSAlertStyleWarning : NSAlertStyleCritical;
    alert.messageText = text;
    if (confirm)
    {
        NSButton* const save = [alert addButtonWithTitle:NSLocalizedString(@"Save", @"保存文档")];
        [alert addButtonWithTitle:NSLocalizedString(@"Discard", @"放弃更改")];
        NSButton* const cancel = [alert addButtonWithTitle:NSLocalizedString(@"Cancel", @"取消关闭请求")];
        save.keyEquivalent = @"";
        cancel.keyEquivalent = @"\x1b";
        alert.window.defaultButtonCell = static_cast<NSButtonCell*>(cancel.cell);
    }
    else
    {
        [alert addButtonWithTitle:NSLocalizedString(@"OK", @"关闭错误提示")];
    }

    // AppKit 在同步对话框内继续分发原生事件。宿主帧循环和关闭请求保持暂停。
    if (const auto released = state.ReleasePointer(); !released)
    {
        return std::unexpected(released.error());
    }
    state.InModalDialog = true;
    const NSModalResponse choice = [alert runModal];
    state.InModalDialog = false;
    if (const auto dispatched = state.TakeResult(); !dispatched)
    {
        return std::unexpected(dispatched.error());
    }
    return choice;
}
} // namespace

Result<DialogChoice> Window::ConfirmUnsaved(std::string_view message)
{
    @autoreleasepool
    {
        const auto result = ShowAlert(*State, message, true);
        if (!result)
        {
            return std::unexpected(result.error());
        }
        switch (*result)
        {
        case NSAlertFirstButtonReturn:
            return DialogChoice::kSave;
        case NSAlertSecondButtonReturn:
            return DialogChoice::kDiscard;
        default:
            return DialogChoice::kCancel;
        }
    }
}

Status Window::ShowError(std::string_view message)
{
    @autoreleasepool
    {
        const auto result = ShowAlert(*State, message, false);
        return result ? Status{} : std::unexpected(result.error());
    }
}
} // namespace pg::window
