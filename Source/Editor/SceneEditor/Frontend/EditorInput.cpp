#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "Win32KeyInput.h"
#include <WorldInput.h>
#include <algorithm>
#include <array>
#include <backends/imgui_impl_win32.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <minwindef.h>
#include <optional>
#include <processenv.h>
#include <string>
#include <system_error>
#include <utility>
#include <windef.h>
#include <windowsx.h>
#include <winuser.h>

// Win32 后端特意不在公共头中声明依赖 Windows 类型的入口。
// NOLINTNEXTLINE(readability-identifier-naming)
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

namespace pg::editor
{
namespace
{
using Kind = WindowInputEvent::Kind;
using Action = WindowInputEvent::Action;
using app::detail::kVirtualKeyE;
constexpr std::array kMouseKeys{app::Key::kMouseLeft, app::Key::kMouseRight, app::Key::kMouseMiddle, app::Key::kMouseX1,
                                app::Key::kMouseX2};

[[nodiscard]] std::filesystem::path EnvironmentPath(const wchar_t* name)
{
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0)
    {
        return {};
    }
    std::wstring value(size, L'\0');
    const auto length = GetEnvironmentVariableW(name, value.data(), size);
    if (length == 0 || length >= size)
    {
        return {};
    }
    value.resize(length);
    return std::filesystem::path{value};
}

[[nodiscard]] std::string LayoutPath()
{
    auto path = EnvironmentPath(L"PANGU_EDITOR_LAYOUT_PATH");
    if (path.empty())
    {
        const auto local = EnvironmentPath(L"LOCALAPPDATA");
        if (local.empty())
        {
            return {};
        }
        path = local / "PanguEngine" / "SceneEditor.ini";
    }
    std::error_code error;
    if (path.has_parent_path())
    {
        std::filesystem::create_directories(path.parent_path(), error);
    }
    const auto utf8 = path.u8string();
    return error ? std::string{} : std::string{utf8.begin(), utf8.end()};
}
} // namespace

EditorInput::~EditorInput()
{
    if (Window != nullptr)
    {
        SetWindowLongPtrW(Window, GWLP_USERDATA, 0);
    }
    if (Opened)
    {
        ImGui_ImplWin32_Shutdown();
    }
    if (Context != nullptr)
    {
        ImGui::DestroyContext(Context);
    }
}

bool EditorInput::Open(HWND window)
{
    Window = window;
    Context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    IniPath = LayoutPath();
    io.IniFilename = IniPath.empty() ? nullptr : IniPath.c_str();
    ConfigureEditorDocking();
    EditorOverlay::Configure();
    Opened = ImGui_ImplWin32_Init(window);
    return Opened;
}

void EditorInput::NewFrame(const EditorWindowMetrics& metrics)
{
    if (DpiScale != metrics.DpiScale)
    {
        DpiScale = metrics.DpiScale;
        auto& style = ImGui::GetStyle();
        style = ImGuiStyle{};
        ImGui::StyleColorsDark(&style);
        style.ScaleAllSizes(DpiScale);
        style.FontScaleDpi = DpiScale;
        style.Colors[ImGuiCol_WindowBg] = {0.10F, 0.11F, 0.14F, 1.0F};
        style.Colors[ImGuiCol_TitleBgActive] = {0.18F, 0.25F, 0.37F, 1.0F};
    }
    ImGui_ImplWin32_NewFrame();
    // Win32 后端的指针和 IME 坐标都是客户区像素。逻辑单位只用于 DPI 布局，绘制与命中共用像素空间。
    auto& io = ImGui::GetIO();
    io.DisplaySize = {metrics.LogicalWidth * metrics.DpiScale, metrics.LogicalHeight * metrics.DpiScale};
    io.DisplayFramebufferScale = {static_cast<float>(metrics.Framebuffer.Width) / io.DisplaySize.x,
                                  static_cast<float>(metrics.Framebuffer.Height) / io.DisplaySize.y};
    ImGui::NewFrame();
}

std::optional<WindowInputEvent> DecodeWindowInput(UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    const auto button = [](std::uint8_t code, Action action) -> WindowInputEvent
    { return {.Type = Kind::kButton, .Transition = action, .Code = code}; };
    switch (message)
    {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        return button(0, Action::kPress);
    case WM_LBUTTONUP:
        return button(0, Action::kRelease);
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        return button(1, Action::kPress);
    case WM_RBUTTONUP:
        return button(1, Action::kRelease);
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
        return button(2, Action::kPress);
    case WM_MBUTTONUP:
        return button(2, Action::kRelease);
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK:
    case WM_XBUTTONUP:
        return button(GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? 3 : 4,
                      message == WM_XBUTTONUP ? Action::kRelease : Action::kPress);
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        return WindowInputEvent{.Type = Kind::kWheel};
    case WM_CHAR:
    case WM_IME_CHAR:
    case WM_IME_COMPOSITION:
        return WindowInputEvent{.Type = Kind::kText};
    case WM_KILLFOCUS:
        return WindowInputEvent{.Type = Kind::kFocusLost};
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        return WindowInputEvent{.Type = Kind::kCaptureLost};
    default:
        if (const auto key = app::detail::DecodeWin32Key(message, wParam, lParam))
        {
            const auto down = key->Repeat ? Action::kRepeat : Action::kPress;
            return WindowInputEvent{
                .Type = Kind::kKey,
                .Transition = key->Pressed ? down : Action::kRelease,
                .Code = key->Code,
            };
        }
        return std::nullopt;
    }
}

void EditorInput::BeginPlay()
{
    Playing = true;
    Owner = InputFocus::kGame;
    Keys.clear();
    if (Context != nullptr)
    {
        ImGui::ClearActiveID();
    }
}

void EditorInput::EndPlay()
{
    Playing = false;
    GiveEditorFocus();
    Keys.clear();
}

void EditorInput::ReleaseMouseCapture() const
{
    if (Window != nullptr && GetCapture() == Window)
    {
        ReleaseCapture();
    }
}

void EditorInput::GiveEditorFocus()
{
    if (Owner == InputFocus::kEditor)
    {
        return;
    }
    Owner = InputFocus::kEditor;
    if (VirtualKeys.at(kVirtualKeyE) == InputRoute::kGame)
    {
        Keys.push_back({.Key = app::Key::kE, .Pressed = false});
    }
    for (auto& key : VirtualKeys)
    {
        if (key == InputRoute::kGame)
        {
            key = InputRoute::kFocusOnly;
        }
    }
    ReleaseGameButtons();
    ReleaseMouseCapture();
}

void EditorInput::ReleaseGameButtons()
{
    for (std::size_t index = 0; index < Buttons.size(); ++index)
    {
        auto& button = Buttons.at(index);
        if (button == InputRoute::kGame)
        {
            Keys.push_back({.Key = kMouseKeys.at(index), .Pressed = false});
            button = InputRoute::kFocusOnly;
        }
    }
}

void EditorInput::RequestClose()
{
    CloseRequested = true;
    ClosePending = true;
    GiveEditorFocus();
    ReleaseMouseCapture();
    // 关闭确认期间暂停模拟。取消时交付上一模拟步可能仍持有的释放。
    std::erase_if(Keys, [](const app::KeyTransition& key) { return key.Pressed; });
    if (Context != nullptr)
    {
        ImGui::ClearActiveID();
    }
}

bool EditorInput::TakeCloseRequest() noexcept { return std::exchange(CloseRequested, false); }

InputRoute EditorInput::Route(const WindowInputEvent& event, UiHit hit)
{
    switch (event.Type)
    {
    case Kind::kCaptureLost:
        ReleaseGameButtons();
        Buttons.fill(std::nullopt);
        return InputRoute::kEditor;
    case Kind::kFocusLost:
        GiveEditorFocus();
        ReleaseMouseCapture();
        for (auto& button : Buttons)
        {
            if (button)
            {
                button = InputRoute::kFocusOnly;
            }
        }
        for (auto& key : VirtualKeys)
        {
            if (key)
            {
                key = InputRoute::kFocusOnly;
            }
        }
        return InputRoute::kEditor;
    case Kind::kButton:
    {
        auto& button = Buttons.at(event.Code);
        if (event.Transition == Action::kRelease)
        {
            const auto route = std::exchange(button, std::nullopt).value_or(InputRoute::kFocusOnly);
            if (route == InputRoute::kGame)
            {
                Keys.push_back({.Key = kMouseKeys.at(event.Code), .Pressed = false});
            }
            return route;
        }
        if (button && *button != InputRoute::kFocusOnly)
        {
            return *button;
        }
        const bool editorDrag = std::ranges::find(Buttons, InputRoute::kEditor) != Buttons.end();
        if (!Playing || ClosePending || hit == UiHit::kEditor || editorDrag)
        {
            GiveEditorFocus();
            button = InputRoute::kEditor;
        }
        else if (Owner == InputFocus::kEditor)
        {
            Owner = InputFocus::kGame;
            button = InputRoute::kFocusOnly;
            if (Context != nullptr)
            {
                ImGui::ClearActiveID();
            }
        }
        else
        {
            button = InputRoute::kGame;
            Keys.push_back({.Key = kMouseKeys.at(event.Code), .Pressed = true});
        }
        return *button;
    }
    case Kind::kKey:
    {
        auto& key = VirtualKeys.at(event.Code);
        if (event.Transition == Action::kRelease)
        {
            const auto route = std::exchange(key, std::nullopt).value_or(InputRoute::kEditor);
            if (route == InputRoute::kGame && event.Code == kVirtualKeyE)
            {
                Keys.push_back({.Key = app::Key::kE, .Pressed = false});
            }
            return route;
        }
        if (event.Transition == Action::kRepeat)
        {
            return key.value_or(Owner == InputFocus::kEditor ? InputRoute::kEditor : InputRoute::kFocusOnly);
        }
        if (Owner == InputFocus::kGame && event.Code == VK_ESCAPE)
        {
            GiveEditorFocus();
            key = InputRoute::kFocusOnly;
        }
        else if (Owner == InputFocus::kGame)
        {
            if (key != InputRoute::kGame && event.Code == kVirtualKeyE)
            {
                Keys.push_back({.Key = app::Key::kE, .Pressed = true});
            }
            key = InputRoute::kGame;
        }
        else
        {
            key = InputRoute::kEditor;
        }
        return *key;
    }
    case Kind::kWheel:
        return Owner == InputFocus::kGame && hit == UiHit::kScene ? InputRoute::kGame : InputRoute::kEditor;
    case Kind::kText:
        return Owner == InputFocus::kGame ? InputRoute::kGame : InputRoute::kEditor;
    }
    return InputRoute::kEditor;
}

UiHit EditorInput::HitTest(POINT client) const
{
    const auto* center = ImGui::DockBuilderGetCentralNode(Dockspace);
    const ImVec2 point{static_cast<float>(client.x), static_cast<float>(client.y)};
    if (center == nullptr || !center->Rect().Contains(point) || ImGui::GetTopMostPopupModal() != nullptr)
    {
        return UiHit::kEditor;
    }
    ImGuiWindow* hovered{};
    ImGui::FindHoveredWindowEx(point, false, &hovered, nullptr);
    return hovered != nullptr ? UiHit::kEditor : UiHit::kScene;
}

LRESULT EditorInput::HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    // 后端在提交最后一个按钮的释放前同步调用 ReleaseCapture。保留这次正常释放及其当前归属。
    if (!Opened || (message == WM_CAPTURECHANGED && lParam == 0 && ForwardingButtonRelease))
    {
        return 0;
    }
    auto& io = ImGui::GetIO();
    auto route = InputRoute::kEditor;
    const auto event = DecodeWindowInput(message, wParam, lParam);
    if (event)
    {
        auto hit = UiHit::kEditor;
        if (event->Type == Kind::kButton || event->Type == Kind::kWheel)
        {
            POINT point{.x = GET_X_LPARAM(lParam), .y = GET_Y_LPARAM(lParam)};
            if (event->Type == Kind::kButton || ScreenToClient(window, &point) != FALSE)
            {
                io.AddMousePosEvent(static_cast<float>(point.x), static_cast<float>(point.y));
                hit = HitTest(point);
            }
        }
        route = Route(*event, hit);
        if (event->Type == Kind::kKey)
        {
            TranslateKey = route == InputRoute::kEditor;
        }
        const bool focusLost = event->Type == Kind::kFocusLost;
        if (focusLost || event->Type == Kind::kCaptureLost)
        {
            // ImGui 会将已接受的载荷遇到未按下的鼠标解释为交付。先取消拖拽及关联的窗口移动。
            const auto* payload = ImGui::GetDragDropPayload();
            const auto* movingWindow = Context->MovingWindow;
            const auto activeId = ImGui::GetActiveID();
            const bool activeDrag = (payload != nullptr && activeId == payload->SourceId) ||
                                    (movingWindow != nullptr && activeId == movingWindow->MoveId);
            if (payload != nullptr)
            {
                ImGui::ClearDragDrop();
            }
            if (movingWindow != nullptr)
            {
                ImGui::StopMouseMovingWindow();
            }
            if (activeDrag)
            {
                ImGui::ClearActiveID();
            }

            // 丢弃尚未消费的鼠标事件。只有窗口失焦才同时清除键盘和文本事件。
            auto& pending = Context->InputEventsQueue;
            const auto retained = std::ranges::remove_if(
                pending,
                [focusLost](const ImGuiInputEvent& queued)
                {
                    const auto type = queued.Type;
                    return type == ImGuiInputEventType_MouseButton || type == ImGuiInputEventType_MouseWheel ||
                           (focusLost && (type == ImGuiInputEventType_Key || type == ImGuiInputEventType_Text));
                });
            const auto* retainedEnd = retained.begin();
            if (retainedEnd != pending.end())
            {
                pending.erase(retainedEnd, pending.end());
            }
            if (focusLost)
            {
                io.ClearInputKeys();
            }
            io.ClearInputMouse();
        }
    }
    // 保留 Win32 后端内部的设备和捕获状态，仅屏蔽交给游戏或用于切换焦点的业务事件。
    const bool release = event && event->Type == Kind::kButton && event->Transition == Action::kRelease;
    const bool previousRelease = std::exchange(ForwardingButtonRelease, release);
    io.SetAppAcceptingEvents(route == InputRoute::kEditor);
    const auto result = ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
    ForwardingButtonRelease = previousRelease;
    io.SetAppAcceptingEvents(true);
    return result;
}

void EditorInput::Dispatch(const MSG& message)
{
    TranslateKey = true;
    DispatchMessageW(&message);
    if (TranslateKey)
    {
        TranslateMessage(&message);
    }
}
} // namespace pg::editor
