#pragma once
#include <InputEvent.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>
struct ImFontAtlas;
struct ImGuiContext;
namespace pg::app::detail
{
struct TextInputSession;
}
namespace pg::editor
{
[[nodiscard]] std::string MergePlatformFont(ImFontAtlas& fonts);

namespace detail
{
template <typename NativeWindow>
[[nodiscard]] pg::Status UpdatePointerCapture(NativeWindow& native, bool enabled)
{
    const auto metrics = native.Current();
    // Captured 只反映合成器的确认，释放也要能撤销尚未确认的捕获。
    if (metrics.Id == 0 || (enabled && metrics.Captured))
    {
        return {};
    }
    return native.Apply(0, window::Capture{.Enabled = enabled});
}
} // namespace detail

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
    void FeedText(const input::Event& event, const std::weak_ptr<const app::detail::TextInputSession>& session);
    void Disconnect(input::DeviceId device);
    void NewFrame(const window::Metrics& metrics, float deltaSeconds);
    void EndText();
    void LeaveEditor();
    [[nodiscard]] bool AnyButtonDown() const noexcept;
    void ClearDrag();
    void SetFocus(bool focused);
    [[nodiscard]] std::string_view Preedit() const noexcept;
    [[nodiscard]] const std::string& Diagnostic() const noexcept { return Message; }
    [[nodiscard]] static bool HasPreedit();
    static void DrawPreedit();
    static bool InputText(const char* label, const char* hint, std::span<char> buffer, int flags = 0);

private:
    void UpdateTextInput();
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
    unsigned TextWidget{};
    using TextSession = std::weak_ptr<const app::detail::TextInputSession>;
    struct TextCommit
    {
        std::string Text;
        TextSession Session;
        unsigned BeforeEvent{};
    };
    std::optional<TextSession> PreeditSession;
    std::vector<TextCommit> PendingText;
    std::array<DeviceHolders, 5> Buttons;
    void ReleaseButtons();
};
} // namespace pg::editor
