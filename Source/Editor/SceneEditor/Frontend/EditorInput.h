#pragma once
#include <WindowTypes.h>
#include <cstdint>
#include <string>
namespace pg::editor
{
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

void ClearEditorDrag(bool focusLost);
void CancelEditorMouseButton(int button);
[[nodiscard]] std::string EditorLayoutPath();
[[nodiscard]] bool SaveShortcut();
[[nodiscard]] UiHit HitTest(unsigned dockspace, window::Point client);

} // namespace pg::editor
