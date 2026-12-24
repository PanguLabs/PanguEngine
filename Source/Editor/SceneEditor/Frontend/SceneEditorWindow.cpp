#include "EditorRuntime.h"
#include <PanguPlatform.h>
#include <Result.h>
#include <expected>

namespace pg::editor
{
pg::Status RunEditorLoop(EditorRuntime& runtime)
{
    for (;;)
    {
#if PG_PLATFORM_MACOS
        @autoreleasepool
        {
#endif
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
#if PG_PLATFORM_MACOS
        }
#endif
    }
}
} // namespace pg::editor
