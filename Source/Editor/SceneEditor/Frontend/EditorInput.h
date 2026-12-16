#pragma once

#include <windows.h> // IWYU pragma: keep

#include <RendererTypes.h>
#include <WorldInput.h>
#include <array>
#include <cstdint>
#include <minwindef.h>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <windef.h>

struct ImGuiContext;

namespace pg::editor
{
struct EditorWindowMetrics
{
    float LogicalWidth{};
    float LogicalHeight{};
    float DpiScale{};
    renderer::PixelSize Framebuffer;
};

enum class InputFocus : std::uint8_t
{
    kEditor,
    kGame,
};

enum class UiHit : std::uint8_t
{
    kEditor,
    kScene,
};

enum class InputRoute : std::uint8_t
{
    kEditor,
    kFocusOnly,
    kGame,
};

struct WindowInputEvent
{
    enum class Kind : std::uint8_t
    {
        kKey,
        kButton,
        kWheel,
        kText,
        kCaptureLost,
        kFocusLost,
    };

    enum class Action : std::uint8_t
    {
        kPress,
        kRelease,
        kRepeat,
    };

    Kind Type{};
    Action Transition{};
    std::uint8_t Code{};
};

[[nodiscard]] std::optional<WindowInputEvent> DecodeWindowInput(UINT message, WPARAM wParam, LPARAM lParam) noexcept;

class EditorInput
{
public:
    EditorInput() = default;
    EditorInput(const EditorInput&) = delete;
    EditorInput& operator=(const EditorInput&) = delete;
    EditorInput(EditorInput&&) = delete;
    EditorInput& operator=(EditorInput&&) = delete;
    ~EditorInput();

    [[nodiscard]] bool Open(HWND window);
    void NewFrame(const EditorWindowMetrics& metrics);
    void SetSceneHitRegion(unsigned dockspace) noexcept { Dockspace = dockspace; }
    [[nodiscard]] LRESULT HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Dispatch(const MSG& message);

    void BeginPlay();
    void EndPlay();
    void GiveEditorFocus();
    void RequestClose();
    [[nodiscard]] bool TakeCloseRequest() noexcept;
    void CancelClose() noexcept { ClosePending = false; }
    [[nodiscard]] InputFocus Focus() const noexcept { return Owner; }
    [[nodiscard]] InputRoute Route(const WindowInputEvent& event, UiHit hit);
    [[nodiscard]] std::span<const app::KeyTransition> GameKeys() const noexcept { return Keys; }
    void ConsumeGameKeys() noexcept { Keys.clear(); }

private:
    [[nodiscard]] UiHit HitTest(POINT client) const;
    void ReleaseMouseCapture() const;
    void ReleaseGameButtons();

    ImGuiContext* Context{};
    HWND Window{};
    std::string IniPath;
    float DpiScale{};
    unsigned Dockspace{};
    bool Opened{};
    bool Playing{};
    bool CloseRequested{};
    bool ClosePending{};
    bool TranslateKey{};
    bool ForwardingButtonRelease{};
    InputFocus Owner{InputFocus::kEditor};
    // 保留每个按下的去向，鼠标跨区域或键盘转移焦点时仍能消费配对释放。
    std::array<std::optional<InputRoute>, 5> Buttons{};
    std::array<std::optional<InputRoute>, 256> VirtualKeys{};
    std::vector<app::KeyTransition> Keys;
};
} // namespace pg::editor
