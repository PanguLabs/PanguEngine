#include "EditorPlatform.h"
#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include <InputEvent.h>
#include <ModuleError.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
namespace pg::editor
{
namespace
{
constexpr const char* kBackend = "Pangu Window";
constexpr std::array kMouseButtons{0, 2, 1, 3, 4};
using KeyCode = input::PhysicalKey;
bool UpdateHolders(std::set<input::DeviceId>& holders, input::DeviceId device, bool down)
{
    const bool wasDown = !holders.empty();
    if (down)
    {
        holders.insert(device);
    }
    else
    {
        holders.erase(device);
    }
    return wasDown != !holders.empty();
}
ImGuiKey Translate(KeyCode key)
{
    using enum input::PhysicalKey;
    if (key >= kA && key <= kZ)
    {
        return static_cast<ImGuiKey>(ImGuiKey_A + (std::to_underlying(key) - std::to_underlying(kA)));
    }
    if (key >= kDigit1 && key <= kDigit9)
    {
        return static_cast<ImGuiKey>(ImGuiKey_1 + (std::to_underlying(key) - std::to_underlying(kDigit1)));
    }
    if (key >= kF1 && key <= kF12)
    {
        return static_cast<ImGuiKey>(ImGuiKey_F1 + (std::to_underlying(key) - std::to_underlying(kF1)));
    }
    if (key >= kLeftControl && key <= kRightGui)
    {
        return static_cast<ImGuiKey>(ImGuiKey_LeftCtrl + (std::to_underlying(key) - std::to_underlying(kLeftControl)));
    }
    switch (key)
    {
    case kEnter:
        return ImGuiKey_Enter;
    case kEscape:
        return ImGuiKey_Escape;
    case kBackspace:
        return ImGuiKey_Backspace;
    case kTab:
        return ImGuiKey_Tab;
    case kSpace:
        return ImGuiKey_Space;
    case kMinus:
        return ImGuiKey_Minus;
    case kEqual:
        return ImGuiKey_Equal;
    case kLeftBracket:
        return ImGuiKey_LeftBracket;
    case kRightBracket:
        return ImGuiKey_RightBracket;
    case kBackslash:
        return ImGuiKey_Backslash;
    case kSemicolon:
        return ImGuiKey_Semicolon;
    case kApostrophe:
        return ImGuiKey_Apostrophe;
    case kComma:
        return ImGuiKey_Comma;
    case kPeriod:
        return ImGuiKey_Period;
    case kSlash:
        return ImGuiKey_Slash;
    case kCapsLock:
        return ImGuiKey_CapsLock;
    case kPrintScreen:
        return ImGuiKey_PrintScreen;
    case kScrollLock:
        return ImGuiKey_ScrollLock;
    case kPause:
        return ImGuiKey_Pause;
    case kInsert:
        return ImGuiKey_Insert;
    case kHome:
        return ImGuiKey_Home;
    case kPageUp:
        return ImGuiKey_PageUp;
    case kDelete:
        return ImGuiKey_Delete;
    case kEnd:
        return ImGuiKey_End;
    case kPageDown:
        return ImGuiKey_PageDown;
    case kGrave:
        return ImGuiKey_GraveAccent;
    case kDigit0:
        return ImGuiKey_0;
    case kLeft:
        return ImGuiKey_LeftArrow;
    case kRight:
        return ImGuiKey_RightArrow;
    case kUp:
        return ImGuiKey_UpArrow;
    case kDown:
        return ImGuiKey_DownArrow;

    default:
        return ImGuiKey_None;
    }
}
window::CursorShape Cursor(ImGuiMouseCursor value)
{
    using enum window::CursorShape;
    switch (value)
    {
    case ImGuiMouseCursor_TextInput:
        return kText;
    case ImGuiMouseCursor_Hand:
        return kHand;
    case ImGuiMouseCursor_ResizeEW:
        return kResizeHorizontal;
    case ImGuiMouseCursor_ResizeNS:
        return kResizeVertical;
    case ImGuiMouseCursor_ResizeNESW:
        return kResizeNeSw;
    case ImGuiMouseCursor_ResizeNWSE:
        return kResizeNwSe;
    case ImGuiMouseCursor_NotAllowed:
        return kForbidden;
    default:
        return kArrow;
    }
}
EditorPlatform& Backend(const ImGuiContext* context)
{
    return *static_cast<EditorPlatform*>(context->IO.BackendPlatformUserData);
}
} // namespace
EditorPlatform::~EditorPlatform()
{
    if (Context != nullptr)
    {
        ReleaseButtons();
        EndText();
        Context->IO.BackendPlatformUserData = nullptr;
        Context->IO.BackendPlatformName = nullptr;
        ImGui::DestroyContext(Context);
    }
}
pg::Status EditorPlatform::Open(window::Window& window) { return Open(window, EditorLayoutPath()); }
pg::Status EditorPlatform::Open(window::Window& window, std::string layout)
{
    if (Context != nullptr || ImGui::GetCurrentContext() != nullptr)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    Native = &window;
    Context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.BackendPlatformName = kBackend;
    io.BackendPlatformUserData = this;
    Legacy = std::move(layout);
    io.IniFilename = nullptr;
    ConfigureEditorDocking();
    EditorOverlay::Configure();
    auto& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_WindowBg] = {0.10F, 0.11F, 0.14F, 1.0F};
    style.Colors[ImGuiCol_TitleBgActive] = {0.18F, 0.25F, 0.37F, 1.0F};
    io.Fonts->AddFontDefaultVector();
    Message = MergePlatformFont(*io.Fonts);
    auto& hooks = ImGui::GetPlatformIO();
    hooks.Platform_GetClipboardTextFn = [](ImGuiContext* context) -> const char*
    {
        auto& self = Backend(context);
        auto value = self.Native->ReadClipboard();
        if (!value)
        {
            self.Message = "读取剪贴板失败";
            return nullptr;
        }
        self.Clipboard = std::move(*value);
        return self.Clipboard.c_str();
    };
    hooks.Platform_SetClipboardTextFn = [](ImGuiContext* context, const char* text)
    {
        auto& self = Backend(context);
        if (!self.Native->WriteClipboard(text))
        {
            self.Message = "写入剪贴板失败";
        }
    };
    // 默认回调只在 IME 数据变化时运行。控件身份变化也必须结束原生会话。
    hooks.Platform_SetImeDataFn = nullptr;
    ImGuiContextHook imeHook;
    imeHook.Type = ImGuiContextHookType_EndFramePost;
    imeHook.Callback = [](ImGuiContext* context, ImGuiContextHook*) { Backend(context).UpdateTextInput(); };
    ImGui::AddContextHook(Context, &imeHook);
    return {};
}

void EditorPlatform::UpdateTextInput()
{
    const auto& data = Context->PlatformImeData;
    const auto id = data.WantVisible && Context->InputTextState.ID == Context->ActiveId ? Context->ActiveId : 0;
    if (id != TextWidget)
    {
        EndText();
        TextWidget = id;
    }
    if (id == 0 || Native->Current().Id == 0)
    {
        return;
    }
    const auto& previous = Context->PlatformImeDataPrev;
    if (TextActive && data.InputPos.x == previous.InputPos.x && data.InputPos.y == previous.InputPos.y &&
        data.InputLineHeight == previous.InputLineHeight)
    {
        return;
    }
    TextActive = true;
    if (!Native->SetTextInput(true, {.X = data.InputPos.x, .Y = data.InputPos.y}, data.InputLineHeight))
    {
        Message = "输入法候选框定位失败";
    }
}

void EditorPlatform::EndText()
{
    Composition.clear();
    Selection = {};
    TextWidget = 0;
    PendingText.clear();
    PreeditSession.reset();
    constexpr window::Point kOrigin{};
    if (std::exchange(TextActive, false) && !Native->SetTextInput(false, kOrigin, 0))
    {
        Message = "关闭输入法失败";
    }
}
void EditorPlatform::ReleaseButtons()
{
    if (AnyButtonDown())
    {
        for (auto& holders : Buttons)
        {
            holders.clear();
        }
        UpdateCapture(false);
    }
}
bool EditorPlatform::AnyButtonDown() const noexcept
{
    return std::ranges::any_of(Buttons, [](const auto& holders) { return !holders.empty(); });
}
void EditorPlatform::UpdateCapture(bool enabled)
{
    if (!detail::UpdatePointerCapture(*Native, enabled))
    {
        Message = "更新编辑器鼠标捕获失败";
    }
}
void EditorPlatform::Disconnect(input::DeviceId device)
{
    if (Context == nullptr)
    {
        return;
    }
    for (auto& [key, holders] : Keys)
    {
        if (UpdateHolders(holders, device, false))
        {
            SetKey(key, false);
        }
    }
    const bool wasDown = AnyButtonDown();
    for (std::size_t index = 0; index < Buttons.size(); ++index)
    {
        if (UpdateHolders(Buttons.at(index), device, false))
        {
            CancelEditorMouseButton(kMouseButtons.at(index));
        }
    }
    if (wasDown && !AnyButtonDown())
    {
        UpdateCapture(false);
    }
}
void EditorPlatform::LeaveEditor()
{
    if (Context == nullptr)
    {
        return;
    }
    ReleaseButtons();
    EndText();
    ClearEditorDrag(true);
    ImGui::ClearActiveID();
    Keys.clear();
    Modifiers.fill(false);
}
void EditorPlatform::ClearDrag()
{
    if (Context != nullptr)
    {
        ReleaseButtons();
        ClearEditorDrag(false);
    }
}
void EditorPlatform::SetFocus(bool focused)
{
    if (Context == nullptr)
    {
        return;
    }
    if (!focused)
    {
        LeaveEditor();
    }
    ImGui::GetIO().AddFocusEvent(focused);
}
void EditorPlatform::SetKey(input::PhysicalKey key, bool down)
{
    auto& io = ImGui::GetIO();
    const auto value = Translate(key);
    if (value == ImGuiKey_None)
    {
        return;
    }
    if (value >= ImGuiKey_LeftCtrl && value <= ImGuiKey_RightSuper)
    {
        constexpr std::array kMods{ImGuiMod_Ctrl, ImGuiMod_Shift, ImGuiMod_Alt, ImGuiMod_Super};
        const auto index = static_cast<std::size_t>(value - ImGuiKey_LeftCtrl);
        Modifiers.at(index) = down;
        const auto mod = index % kMods.size();
        io.AddKeyEvent(kMods.at(mod), Modifiers.at(mod) || Modifiers.at(mod + kMods.size()));
    }
    io.AddKeyEvent(value, down);
}
void EditorPlatform::Feed(const input::Event& event)
{
    if (Context == nullptr)
    {
        return;
    }
    auto& io = ImGui::GetIO();
    const auto& payload = event.Payload;
    if (const auto* key = std::get_if<input::KeyEvent>(&payload))
    {
        if (!key->Repeat && (!key->Down || !key->ConsumedByIme) &&
            UpdateHolders(Keys[key->Physical], event.DeviceId, key->Down))
        {
            SetKey(key->Physical, key->Down);
        }
    }
    else if (const auto* pos = std::get_if<input::MousePositionEvent>(&payload))
    {
        io.AddMousePosEvent(pos->Position.X, pos->Position.Y);
    }
    else if (const auto* button = std::get_if<input::MouseButtonEvent>(&payload))
    {
        const auto index = std::to_underlying(button->Button);
        const bool wasDown = AnyButtonDown();
        if (UpdateHolders(Buttons.at(index), event.DeviceId, button->Down))
        {
            const bool isDown = AnyButtonDown();
            if (wasDown != isDown)
            {
                UpdateCapture(isDown);
            }
            io.AddMouseButtonEvent(kMouseButtons.at(index), button->Down);
        }
    }
    else if (const auto* wheel = std::get_if<input::MouseWheelEvent>(&payload))
    {
        io.AddMouseWheelEvent(wheel->Delta.X, wheel->Delta.Y);
    }
    else if (const auto* text = std::get_if<input::TextCommitEvent>(&payload))
    {
        Composition.clear();
        Selection = {};
        io.AddInputCharactersUTF8(text->Text.c_str());
    }
    else if (const auto* composition = std::get_if<input::TextCompositionEvent>(&payload))
    {
        PreeditSession.reset();
        Composition = composition->Text;
        Selection = {};
    }
    else if (const auto* selection = std::get_if<input::TextSelectionEvent>(&payload))
    {
        Selection = *selection;
    }
}

void EditorPlatform::FeedText(const input::Event& event, const TextSession& session)
{
    if (TextWidget == 0 || session.expired())
    {
        return;
    }
    if (const auto* text = std::get_if<input::TextCommitEvent>(&event.Payload))
    {
        Composition.clear();
        Selection = {};
        PendingText.push_back({.Text = text->Text, .Session = session, .BeforeEvent = Context->InputEventsNextEventId});
        return;
    }
    Feed(event);
    if (std::holds_alternative<input::TextCompositionEvent>(event.Payload))
    {
        PreeditSession = session;
    }
}

bool EditorPlatform::InputText(const char* label, const char* hint, std::span<char> buffer, int flags)
{
    const auto draw = [&] { return ImGui::InputTextWithHint(label, hint, buffer.data(), buffer.size(), flags); };
    const auto* context = ImGui::GetCurrentContext();
    if (context->IO.BackendPlatformName != kBackend)
    {
        return draw();
    }
    auto& self = Backend(context);
    if (self.PendingText.empty() || self.TextWidget != context->ActiveId || self.TextWidget != ImGui::GetID(label))
    {
        return draw();
    }
    const auto before = [](unsigned left, unsigned right) { return static_cast<std::int32_t>(left - right) < 0; };
    const auto nextEvent =
        context->InputEventsQueue.empty() ? context->InputEventsNextEventId : context->InputEventsQueue.front().EventId;
    const auto end = std::ranges::find_if(self.PendingText, [&](const TextCommit& commit)
                                          { return before(nextEvent, commit.BeforeEvent); });
    if (end == self.PendingText.begin())
    {
        return draw();
    }
    // 普通字符由 ImGui 逐帧分发。按事件 ID 合并当前帧可达的系统提交，且只对所属控件生效。
    auto& characters = ImGui::GetIO().InputQueueCharacters;
    const std::span ordinary{characters.Data, static_cast<std::size_t>(characters.Size)};
    ImVector<ImWchar> combined;
    std::size_t copied{};
    for (auto commit = self.PendingText.begin(); commit != end; ++commit)
    {
        if (commit->Session.expired())
        {
            continue;
        }
        const auto after = std::ranges::count_if(
            context->InputEventsTrail, [&](const ImGuiInputEvent& event)
            { return event.Type == ImGuiInputEventType_Text && !before(event.EventId, commit->BeforeEvent); });
        const auto split = ordinary.size() - std::min(ordinary.size(), static_cast<std::size_t>(after));
        for (const auto character : ordinary.subspan(copied, split - copied))
        {
            combined.push_back(character);
        }
        copied = split;
        for (std::string_view remaining = commit->Text; !remaining.empty();)
        {
            unsigned codepoint{};
            const auto used =
                ImTextCharFromUtf8(&codepoint, std::to_address(remaining.begin()), std::to_address(remaining.end()));
            if (used <= 0)
            {
                break;
            }
            combined.push_back(
                static_cast<ImWchar>(codepoint <= IM_UNICODE_CODEPOINT_MAX ? codepoint : IM_UNICODE_CODEPOINT_INVALID));
            remaining.remove_prefix(static_cast<std::size_t>(used));
        }
    }
    self.PendingText.erase(self.PendingText.begin(), end);
    for (const auto character : ordinary.subspan(copied))
    {
        combined.push_back(character);
    }
    characters.swap(combined);
    const bool changed = draw();
    if (!characters.empty())
    {
        characters.swap(combined);
    }
    return changed;
}

std::string_view EditorPlatform::Preedit() const noexcept
{
    if (PreeditSession && (PreeditSession->expired() || TextWidget != Context->ActiveId))
    {
        return {};
    }
    return Composition;
}

bool EditorPlatform::HasPreedit()
{
    const auto* context = ImGui::GetCurrentContext();
    return context != nullptr && context->IO.BackendPlatformName == kBackend && !Backend(context).Preedit().empty();
}
void EditorPlatform::DrawPreedit()
{
    const auto* context = ImGui::GetCurrentContext();
    if (context->IO.BackendPlatformName == kBackend)
    {
        Backend(context).DrawComposition();
    }
}
void EditorPlatform::DrawComposition() const
{
    const auto& ime = Context->PlatformImeData;
    if (!ime.WantVisible || Preedit().empty())
    {
        return;
    }
    auto* draw = ImGui::GetForegroundDrawList();
    const auto start = ime.InputPos;
    const auto end = ImVec2(start.x + ImGui::CalcTextSize(Composition.c_str()).x, start.y + ime.InputLineHeight);
    draw->AddRectFilled(start, end, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const auto offset = [&](std::size_t index)
    {
        const auto prefix = std::string_view(Composition).substr(0, index);
        return start.x + ImGui::CalcTextSize(Composition.c_str(), std::to_address(prefix.end())).x;
    };
    const auto anchor = offset(Selection.Anchor);
    const auto caret = offset(Selection.Caret);
    draw->AddRectFilled({std::min(anchor, caret), start.y}, {std::max(anchor, caret), end.y},
                        ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
    draw->AddText(start, ImGui::GetColorU32(ImGuiCol_Text), Composition.c_str());
    draw->AddLine({caret, start.y}, {caret, end.y}, ImGui::GetColorU32(ImGuiCol_Text));
}
namespace
{
// 历史 ini 没有 DPI 标记。首次读取时按当前比例迁移像素字段，保留原始文件。
void ConvertLayout(std::string& data, float scale)
{
    if (scale <= 0 || scale == 1)
    {
        return;
    }
    for (const std::string_view field : {"Pos=", "Size=", "SizeRef="})
    {
        std::size_t cursor{};
        while ((cursor = data.find(field, cursor)) != std::string::npos)
        {
            cursor += field.size();
            for (int part = 0; part < 2; ++part)
            {
                const auto remaining = std::string_view(data).substr(cursor);
                int value{};
                const auto parsed =
                    std::from_chars(std::to_address(remaining.begin()), std::to_address(remaining.end()), value);
                if (parsed.ec != std::errc{})
                {
                    break;
                }
                const auto replacement = std::to_string(std::lround(static_cast<float>(value) / scale));
                data.replace(cursor, static_cast<std::size_t>(parsed.ptr - std::to_address(remaining.begin())),
                             replacement);
                cursor += replacement.size();
                if (cursor == data.size() || data.at(cursor) != ',')
                {
                    break;
                }
                ++cursor;
            }
        }
    }
}
} // namespace
void EditorPlatform::LoadLayout(float scale)
{
    if (Legacy.empty())
    {
        return;
    }
    const auto legacy = std::exchange(Legacy, {});
    Ini = legacy + ".v2.ini";
    ImGui::GetIO().IniFilename = Ini.c_str();
    const std::ifstream current(std::filesystem::path(std::u8string(Ini.begin(), Ini.end())));
    if (current)
    {
        return;
    }
    std::ifstream previous(std::filesystem::path(std::u8string(legacy.begin(), legacy.end())));
    if (previous)
    {
        std::string data(std::istreambuf_iterator<char>{previous}, {});
        ConvertLayout(data, scale);
        ImGui::LoadIniSettingsFromMemory(data.data(), data.size());
    }
}
void EditorPlatform::NewFrame(const window::Metrics& metrics, float deltaSeconds)
{
    LoadLayout(metrics.Scale);
    auto& io = ImGui::GetIO();
    io.DisplaySize = {static_cast<float>(metrics.Content.Width), static_cast<float>(metrics.Content.Height)};
    io.DisplayFramebufferScale = {static_cast<float>(metrics.Framebuffer.Width) / std::max(1.F, io.DisplaySize.x),
                                  static_cast<float>(metrics.Framebuffer.Height) / std::max(1.F, io.DisplaySize.y)};
    io.DeltaTime = deltaSeconds > 0 ? deltaSeconds : 1.F / 60.F;
    if (metrics.Id != 0 && !metrics.Relative && metrics.Focused)
    {
        const auto cursor = ImGui::GetMouseCursor();
        if (!Native->SetCursor(Cursor(cursor), cursor != ImGuiMouseCursor_None && !io.MouseDrawCursor))
        {
            Message = "设置光标失败";
        }
    }
    ImGui::NewFrame();
}
} // namespace pg::editor
