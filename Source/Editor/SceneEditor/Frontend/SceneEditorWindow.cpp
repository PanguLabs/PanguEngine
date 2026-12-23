#include "EditorRuntime.h"
#include <Result.h>
#include <expected>

namespace pg::editor
{
pg::Status RunEditorLoop(EditorRuntime& runtime)
{
    for (;;)
    {
        const auto frame = runtime.NextFrame();
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (!*frame)
        {
            return {};
        }
        [[maybe_unused]] const auto presented = runtime.Present(**frame);
    }
}
} // namespace pg::editor
