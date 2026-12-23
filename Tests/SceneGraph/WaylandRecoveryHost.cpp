#include "DesktopSurface.h"
#include "EditorRuntime.h"
#include "WaylandRecoveryProbe.h"
#include <RendererSession.h>
#include <Result.h>
#include <expected>

namespace pg::editor
{
pg::Status RunEditorLoop(EditorRuntime& runtime)
{
    auto& session = runtime.Session();
    test::WaylandRecoveryProbe probe;
    for (;;)
    {
        auto frame = runtime.NextFrame();
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (!*frame)
        {
            break;
        }
        const auto& prepared = **frame;
        const auto surface = runtime.Surface().Attached();
        const bool uploaded =
            test::WaylandRecoveryProbe::UploadsAtlas(prepared.Draw, session.OverlayDeviceGeneration());
        if (const auto result = runtime.Present(prepared);
            result && probe.OnFrame(session, *result, surface, prepared.World, prepared.Drawable.has_value(), uploaded))
        {
            runtime.RequestRestart();
        }
    }
    if (const auto retired = runtime.Surface().Retire(); !retired)
    {
        return retired;
    }
    test::WaylandRecoveryProbe::ReplaceWindows(session, runtime.Surface());
    return {};
}
} // namespace pg::editor
