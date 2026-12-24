#include "ContentView.h"
#include "WindowState.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace pg::window::detail
{
namespace
{
constexpr NSRange kNoRange{.location = NSNotFound, .length = 0};

bool IsTextBoundary(NSString* text, NSUInteger offset)
{
    return offset == 0 || offset == text.length || CFStringIsSurrogateLowCharacter([text characterAtIndex:offset]) == 0;
}

bool IsTextRange(NSString* text, NSRange range)
{
    return range.location <= text.length && range.length <= text.length - range.location &&
           IsTextBoundary(text, range.location) && IsTextBoundary(text, NSMaxRange(range));
}

NSString* PlainString(id text)
{
    if ([text isKindOfClass:NSAttributedString.class] == YES)
    {
        return [static_cast<NSAttributedString*>(text) string];
    }
    return [text isKindOfClass:NSString.class] == YES ? static_cast<NSString*>(text) : nil;
}

std::optional<EncodedText> EncodeString(NSString* text, NSRange selection)
{
    if (text == nil || !IsTextRange(text, selection))
    {
        return std::nullopt;
    }
    auto utf8 = ToUtf8(text);
    if (!utf8 || utf8->size() > std::numeric_limits<std::uint32_t>::max())
    {
        return std::nullopt;
    }
    const auto byteOffset = [&](NSUInteger index)
    {
        const auto bytes = index == text.length
                               ? utf8->size()
                               : [[text substringToIndex:index] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        return static_cast<std::uint32_t>(bytes);
    };
    const auto anchor = byteOffset(selection.location);
    const auto caret = byteOffset(NSMaxRange(selection));
    return EncodedText{.Text = std::move(*utf8), .Anchor = anchor, .Caret = caret};
}
} // namespace

std::optional<EncodedText> EncodeText(std::u16string_view text, Utf16Range range)
{
    @autoreleasepool
    {
        constexpr auto kEncoding = std::endian::native == std::endian::little ? NSUTF16LittleEndianStringEncoding
                                                                              : NSUTF16BigEndianStringEncoding;
        NSString* const string = text.empty() ? @""
                                              : [[NSString alloc] initWithBytes:text.data()
                                                                         length:text.size() * sizeof(char16_t)
                                                                       encoding:kEncoding];
        return EncodeString(string, NSMakeRange(range.Start, range.Length));
    }
}
} // namespace pg::window::detail

using pg::window::detail::IsTextRange;
using pg::window::detail::kNoRange;
using pg::window::detail::TextAction;
using pg::window::detail::TextSample;
using pg::window::detail::WindowState;

@implementation PanguMacTextClient
{
    WindowState* State;
    NSString* Marked;
    NSRange Selection;
    bool Discarding;
}

- (instancetype)initWithState:(WindowState*)state
{
    self = [super init];
    if (self != nil)
    {
        State = state;
        Marked = @"";
    }
    return self;
}

- (void)detach
{
    State = nullptr;
    Marked = @"";
    Selection = {};
}

- (BOOL)hasMarkedText
{
    return Marked.length != 0 ? YES : NO;
}

- (NSRange)markedRange
{
    return self.hasMarkedText == YES ? NSMakeRange(0, Marked.length) : kNoRange;
}

- (NSRange)selectedRange
{
    return State != nullptr ? Selection : kNoRange;
}

- (void)setMarkedText:(id)text selectedRange:(NSRange)selection replacementRange:(NSRange)replacement
{
    if (State == nullptr || Discarding || !State->AcceptsTextInput())
    {
        return;
    }
    NSString* const incoming = pg::window::detail::PlainString(text);
    if (incoming == nil)
    {
        return;
    }
    if (selection.location == NSNotFound)
    {
        selection = NSMakeRange(incoming.length, 0);
    }
    if (replacement.location == NSNotFound)
    {
        replacement = NSMakeRange(0, Marked.length);
    }
    // 宿主接口只提供候选点位，虚拟文档包含当前预编辑串。
    if (!IsTextRange(incoming, selection) || !IsTextRange(Marked, replacement))
    {
        return;
    }
    NSString* const updated = [Marked stringByReplacingCharactersInRange:replacement withString:incoming];
    const auto selected = NSMakeRange(replacement.location + selection.location, selection.length);
    auto encoded = pg::window::detail::EncodeString(updated, selected);
    if (!encoded)
    {
        return;
    }
    if (updated.length == 0)
    {
        [self cancelMarkedText];
        return;
    }
    Marked = updated;
    Selection = selected;
    State->SendText(TextSample{
        .Action = TextAction::kMarked,
        .Text = std::move(encoded->Text),
        .Anchor = encoded->Anchor,
        .Caret = encoded->Caret,
    });
}

- (void)insertText:(id)text replacementRange:(NSRange)replacement
{
    if (State == nullptr || Discarding || !State->AcceptsTextInput())
    {
        return;
    }
    NSString* incoming = pg::window::detail::PlainString(text);
    if (incoming == nil)
    {
        return;
    }
    if (replacement.location != NSNotFound)
    {
        if (!IsTextRange(Marked, replacement))
        {
            return;
        }
        incoming = [Marked stringByReplacingCharactersInRange:replacement withString:incoming];
    }
    if (auto utf8 = pg::window::detail::ToUtf8(incoming))
    {
        Marked = @"";
        Selection = {};
        State->SendText(TextSample{.Action = TextAction::kCommit, .Text = std::move(*utf8)});
    }
}

- (void)unmarkText
{
    if (self.hasMarkedText == YES)
    {
        // AppKit 解除标记即接受现有文本。insertText 已完成提交时，标记串为空。
        [self insertText:Marked replacementRange:kNoRange];
    }
}

- (void)cancelMarkedText
{
    if (self.hasMarkedText == YES)
    {
        Marked = @"";
        Selection = {};
        State->SendText(TextSample{.Action = TextAction::kCancel});
    }
}

- (void)doCommandBySelector:(SEL)selector
{
    if (State == nullptr || Discarding || !State->AcceptsTextInput())
    {
        return;
    }
    State->TextCommand = true;
    if (selector == @selector(cancelOperation:) && self.hasMarkedText == YES)
    {
        [self cancelMarkedText];
        Discarding = true;
        [State->TextContext discardMarkedText];
        Discarding = false;
    }
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText
{
    return @[];
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual
{
    const bool valid = State != nullptr && IsTextRange(Marked, range);
    if (actual != nullptr)
    {
        *actual = valid ? range : kNoRange;
    }
    return valid ? [[NSAttributedString alloc] initWithString:[Marked substringWithRange:range]] : nil;
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual
{
    if (actual != nullptr)
    {
        *actual = State != nullptr && IsTextRange(Marked, range) ? range : kNoRange;
    }
    if (State == nullptr)
    {
        return NSZeroRect;
    }
    const NSRect bounds = State->View.bounds;
    const auto height = static_cast<CGFloat>(State->TextLineHeight);
    const NSRect caret =
        NSMakeRect(NSMinX(bounds) + State->TextCaret.X, NSMaxY(bounds) - State->TextCaret.Y - height, 1, height);
    return [State->Handle convertRectToScreen:[State->View convertRect:caret toView:nil]];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
    // 真实控件负责排版和鼠标选区，原生输入法只获得候选点位。
    static_cast<void>(point);
    return NSNotFound;
}
@end

@implementation PanguMacContentView (TextInput)
- (PanguMacTextClient*)textClient
{
    const auto* const state = self.windowState;
    return state != nullptr ? state->TextClient : nil;
}

- (NSTextInputContext*)inputContext
{
    const auto* const state = self.windowState;
    return state != nullptr ? state->TextContext : nil;
}

- (BOOL)hasMarkedText
{
    return [self.textClient hasMarkedText];
}

- (NSRange)markedRange
{
    return self.textClient != nil ? [self.textClient markedRange] : kNoRange;
}

- (NSRange)selectedRange
{
    return self.textClient != nil ? [self.textClient selectedRange] : kNoRange;
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText
{
    return @[];
}

// 文本系统通过每会话独立的 inputContext.client 写入。复用视图的写入回调没有会话身份。
- (void)setMarkedText:(id)text selectedRange:(NSRange)selected replacementRange:(NSRange)replacement
{
    static_cast<void>(text);
    static_cast<void>(selected);
    static_cast<void>(replacement);
}

- (void)insertText:(id)text replacementRange:(NSRange)replacement
{
    static_cast<void>(text);
    static_cast<void>(replacement);
}

- (void)unmarkText
{
}

- (void)doCommandBySelector:(SEL)selector
{
    static_cast<void>(selector);
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual
{
    if (actual != nullptr)
    {
        *actual = kNoRange;
    }
    return [self.textClient attributedSubstringForProposedRange:range actualRange:actual];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual
{
    // 候选框坐标由绑定会话的客户端提供。复用视图无法判断坐标查询所属的会话。
    static_cast<void>(range);
    if (actual != nullptr)
    {
        *actual = kNoRange;
    }
    return NSZeroRect;
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
    static_cast<void>(point);
    return NSNotFound;
}
@end

namespace pg::window::detail
{
PanguMacTextClient* WindowState::MakeTextClient() { return [[PanguMacTextClient alloc] initWithState:this]; }

bool WindowState::AcceptsTextInput() const
{
    return TextClient != nil && Actual.Id != 0 && Actual.Focused && !Actual.Minimized && !InModalDialog &&
           !InCallback && NSApp.active == YES && Handle.keyWindow == YES && Handle.firstResponder == View;
}

bool WindowState::HasMarkedText() const { return AcceptsTextInput() && TextClient.hasMarkedText == YES; }

bool WindowState::InterpretTextKey(NSEvent* event)
{
    if (!AcceptsTextInput())
    {
        return false;
    }
    const bool composing = HasMarkedText();
    if ((event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0)
    {
        return composing;
    }
    const auto code = event.keyCode;
    if (code >= TextKeys.size() || (event.ARepeat == YES && !TextKeys.test(code)))
    {
        // 切换控件后，仍按住的旧按键不能在新会话中重复触发输入。
        return composing || event.ARepeat == YES;
    }
    TextKeys.set(code);
    TextCommand = false;
    TextProduced = false;
    const bool handled = [TextContext handleEvent:event] == YES;
    return composing || TextProduced || (handled && !TextCommand);
}

void WindowState::SendText(TextSample sample)
{
    if (!AcceptsTextInput())
    {
        return;
    }
    if (!TextAnnounced)
    {
        TextAnnounced = true;
        SendInput(TextSample{.Action = TextAction::kBegin, .Session = TextSession});
    }
    TextProduced = true;
    sample.Session = TextSession;
    SendInput(sample);
}

void WindowState::ResetTextInput()
{
    if (TextClient == nil)
    {
        return;
    }
    // NSTextInputContext 不持有客户端，清理完成前必须保持它存活。
    [[clang::objc_precise_lifetime]] PanguMacTextClient* const client = TextClient;
    NSTextInputContext* const context = TextContext;
    TextClient = nil;
    TextContext = nil;
    TextAnnounced = false;
    TextKeys.reset();
    // AppKit 在清除或停用上下文时可以回调旧客户端。
    [client detach];
    if (NativeSink != nullptr && !InCallback)
    {
        InCallback = true;
        NativeSink->OnTextInputReset(Actual);
        InCallback = false;
    }
    [context discardMarkedText];
    [context deactivate];
}
} // namespace pg::window::detail

namespace pg::window
{
Status Window::SetTextInput(bool enabled, Point caret, float lineHeight)
{
    @autoreleasepool
    {
        if (const auto open = State->CheckOpen(); !open)
        {
            return open;
        }
        if (!enabled)
        {
            State->ResetTextInput();
            return {};
        }
        if (!std::isfinite(caret.X) || !std::isfinite(caret.Y) || !std::isfinite(lineHeight) || lineHeight < 0)
        {
            return detail::Fail(detail::Failure::kInvalidArgument);
        }
        State->TextCaret = caret;
        State->TextLineHeight = lineHeight;
        if (State->TextContext == nil)
        {
            // 每个 AppKit 上下文持有独立的回调身份，控件切换后不会借用新会话。
            PanguMacTextClient* const client = State->MakeTextClient();
            NSTextInputContext* const context = [[NSTextInputContext alloc] initWithClient:client];
            if (client == nil || context == nil)
            {
                return detail::Fail(detail::Failure::kNative);
            }
            State->TextClient = client;
            State->TextContext = context;
            ++State->TextSession;
            if (State->AcceptsTextInput())
            {
                [context activate];
            }
        }
        [State->TextContext invalidateCharacterCoordinates];
        return State->TakeResult();
    }
}
} // namespace pg::window
