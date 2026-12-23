#pragma once

#include "NativeView.h"
#include <PanguWindowExport.h>
#include <array>
#include <cstdint>
#include <optional>

namespace pg::window::detail
{
class PG_WINDOW_API TextInputBatch
{
public:
    void Begin();
    void Reset();
    void CommitState() noexcept { ++Serial; }
    void Preedit(const char* text, std::int32_t anchor, std::int32_t caret);
    void CommitText(const char* text);
    [[nodiscard]] std::optional<TextBatch> Done(std::uint32_t serial);
    [[nodiscard]] bool Active() const noexcept { return FirstSerial.has_value(); }

private:
    TextBatch Pending;
    std::uint32_t Serial{};
    std::optional<std::uint32_t> FirstSerial;
    bool Valid{true};
};

struct TextInputState
{
    TextInputBatch Batch;
    std::optional<std::array<std::int32_t, 3>> Caret;
    bool Entered{};
};
} // namespace pg::window::detail
