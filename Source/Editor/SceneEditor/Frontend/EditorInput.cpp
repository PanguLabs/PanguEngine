#include "EditorInput.h"
#include <PanguPlatform.h>
#include <WindowTypes.h>
#include <algorithm>
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>
namespace pg::editor
{
bool SaveShortcut()
{
#if PG_PLATFORM_MACOS
    // ImGui 的 macOS 模式在接收按键时把物理 Command 映射到 ImGuiMod_Ctrl。
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    return ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal);
#else
    return false;
#endif
}

UiHit HitTest(unsigned dockspace, window::Point client)
{
    const auto* center = ImGui::DockBuilderGetCentralNode(dockspace);
    const ImVec2 point{client.X, client.Y};
    if (center == nullptr || !center->Rect().Contains(point) || ImGui::GetTopMostPopupModal() != nullptr)
    {
        return UiHit::kEditor;
    }
    ImGuiWindow* hovered{};
    ImGui::FindHoveredWindowEx(point, false, &hovered, nullptr);
    return hovered != nullptr ? UiHit::kEditor : UiHit::kScene;
}

namespace
{
void CancelEditorDrag(const ImGuiContext& context, std::optional<int> button)
{
    // ImGui 会将已接受的载荷遇到未按下的鼠标解释为交付。先取消拖拽及关联的窗口移动。
    const auto* payload = ImGui::GetDragDropPayload();
    const auto* movingWindow = context.MovingWindow;
    const bool cancelPayload = payload != nullptr && (!button || context.DragDropMouseButton == *button);
    const bool cancelMoving = movingWindow != nullptr && (!button || *button == ImGuiMouseButton_Left);
    const auto activeId = ImGui::GetActiveID();
    const bool cancelActive = (button && context.ActiveIdMouseButton == *button) ||
                              (cancelPayload && activeId == payload->SourceId) ||
                              (cancelMoving && activeId == movingWindow->MoveId);
    if (cancelPayload)
    {
        ImGui::ClearDragDrop();
    }
    if (cancelMoving)
    {
        ImGui::StopMouseMovingWindow();
    }
    if (cancelActive)
    {
        ImGui::ClearActiveID();
    }
}
} // namespace

void ClearEditorDrag(bool focusLost)
{
    auto* context = ImGui::GetCurrentContext();
    auto& io = ImGui::GetIO();
    CancelEditorDrag(*context, std::nullopt);

    // 丢弃尚未消费的鼠标事件。只有窗口失焦才同时清除键盘和文本事件。
    auto& pending = context->InputEventsQueue;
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
void CancelEditorMouseButton(int button)
{
    auto& context = *ImGui::GetCurrentContext();
    if (const auto* latest = ImGui::FindLatestInputEvent(&context, ImGuiInputEventType_MouseButton, button))
    {
        // 保留前面已配对的点击，仅移除队尾未消费的按下。
        // FindLatestInputEvent 已按类型筛选联合体成员。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
        if (latest->MouseButton.Down)
        {
            context.InputEventsQueue.erase(latest);
        }
        return;
    }

    CancelEditorDrag(context, button);
    context.IO.AddMouseButtonEvent(button, false);
}
} // namespace pg::editor
