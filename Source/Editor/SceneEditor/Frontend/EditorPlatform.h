#pragma once
#include <InputEvent.h>
#include <Window.h>
#include <array>
#include <map>
#include <set>
#include <string>
#include <string_view>
struct ImGuiContext;
namespace pg::editor
{
class EditorPlatform final
{
public:
    EditorPlatform() = default;
    ~EditorPlatform();
    EditorPlatform(const EditorPlatform&) = delete;
    EditorPlatform& operator=(const EditorPlatform&) = delete;
    EditorPlatform(EditorPlatform&&) = delete;
    EditorPlatform& operator=(EditorPlatform&&) = delete;
    [[nodiscard]] pg::Status Open(window::Window& window);
    [[nodiscard]] pg::Status Open(window::Window& window, std::string layout);
    void Feed(const input::Event& event);
    void Disconnect(input::DeviceId device);
    void NewFrame(const window::Metrics& metrics, float deltaSeconds);
    void EndText();
    void LeaveEditor();
    [[nodiscard]] bool AnyButtonDown() const noexcept;
    void ClearDrag();
    void SetFocus(bool focused);
    [[nodiscard]] std::string_view Preedit() const noexcept { return Composition; }
    [[nodiscard]] const std::string& Diagnostic() const noexcept { return Message; }
    [[nodiscard]] static bool HasPreedit();
    static void DrawPreedit();

private:
    void DrawComposition() const;
    void LoadLayout(float scale);
    void SetKey(input::PhysicalKey key, bool down);
    void UpdateCapture(bool enabled);
    using DeviceHolders = std::set<input::DeviceId>;
    ImGuiContext* Context{};
    window::Window* Native{};
    std::array<bool, 8> Modifiers{};
    std::map<input::PhysicalKey, DeviceHolders> Keys;
    std::string Clipboard;
    std::string Composition;
    std::string Message;
    std::string Legacy;
    std::string Ini;
    input::TextSelectionEvent Selection;
    bool TextActive{};
    std::array<DeviceHolders, 5> Buttons;
    void ReleaseButtons();
};
} // namespace pg::editor
