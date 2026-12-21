#include "Result.h"
#include "Window.h"
#include "WindowState.h"
#include "WindowTypes.h"
#include <climits>
#include <cmath>
#include <imm.h>
#include <utility>
#include <windef.h>
#include <winnt.h>

namespace pg::window
{
Status Window::SetTextInput(bool enabled, Point caret, float lineHeight)
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return ready;
    }
    auto* handle = State->Handle;
    if (!enabled)
    {
        if (std::exchange(State->TextEnabled, false))
        {
            if (auto* context = ImmGetContext(handle))
            {
                ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                ImmReleaseContext(handle, context);
            }
            ImmAssociateContext(handle, nullptr);
            if (State->NativeSink != nullptr)
            {
                State->InCallback = true;
                State->NativeSink->OnTextInputReset(State->Actual);
                State->InCallback = false;
            }
        }
        return State->TakeResult();
    }
    const auto scale = static_cast<double>(State->Actual.Scale);
    const double x = std::round(caret.X * scale);
    const double y = std::round(caret.Y * scale);
    const double bottom = std::round((static_cast<double>(caret.Y) + lineHeight) * scale);
    const auto fits = [](double pixel) { return pixel >= LONG_MIN && pixel <= LONG_MAX; };
    if (!(lineHeight >= 0) || !fits(x) || !fits(x + 1) || !fits(y) || !fits(bottom))
    {
        return detail::Fail(detail::Failure::kInvalidArgument);
    }
    if (!State->TextEnabled && (ImmAssociateContextEx(handle, nullptr, IACE_DEFAULT) == 0))
    {
        return detail::Fail(detail::Failure::kTextInputUnavailable);
    }
    auto* context = ImmGetContext(handle);
    if (context == nullptr)
    {
        ImmAssociateContext(handle, nullptr);
        State->TextEnabled = false;
        return detail::Fail(detail::Failure::kTextInputUnavailable);
    }
    const POINT position{.x = static_cast<LONG>(x), .y = static_cast<LONG>(y)};
    CANDIDATEFORM candidate{
        .dwIndex = 0,
        .dwStyle = CFS_EXCLUDE,
        .ptCurrentPos = position,
        .rcArea = {.left = position.x, .top = position.y, .right = position.x + 1, .bottom = static_cast<LONG>(bottom)},
    };
    COMPOSITIONFORM composition{.dwStyle = CFS_POINT, .ptCurrentPos = position, .rcArea = {}};
    const bool placed =
        (ImmSetCompositionWindow(context, &composition) != 0) && (ImmSetCandidateWindow(context, &candidate) != 0);
    ImmReleaseContext(handle, context);
    if (!placed)
    {
        if (!State->TextEnabled)
        {
            ImmAssociateContext(handle, nullptr);
        }
        return detail::Fail(detail::Failure::kTextInputUnavailable);
    }
    State->TextEnabled = true;
    return State->TakeResult();
}
} // namespace pg::window
