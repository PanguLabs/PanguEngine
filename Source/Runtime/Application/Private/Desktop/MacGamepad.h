#pragma once
#include "GamepadSource.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace pg::app::detail
{
enum class MacGamepadChangeKind : std::uint8_t
{
    kConnect,
    kInput,
    kDisconnect,
};

struct MacGamepadChange
{
    // 每次连接分配新标识。断连后，旧监听仍可能有待处理的回调。
    std::uint64_t Device{};
    MacGamepadChangeKind Kind{};
    // 连接报告中的 Connected 表示存在受支持的标准配置。
    PadSample Sample;
};

class MacGamepadBackend
{
public:
    MacGamepadBackend() = default;
    MacGamepadBackend(const MacGamepadBackend&) = delete;
    MacGamepadBackend& operator=(const MacGamepadBackend&) = delete;
    MacGamepadBackend(MacGamepadBackend&&) = delete;
    MacGamepadBackend& operator=(MacGamepadBackend&&) = delete;
    virtual ~MacGamepadBackend() = default;
    [[nodiscard]] virtual std::vector<MacGamepadChange> Drain() = 0;
};

class MacGamepadSource final : public GamepadSource
{
public:
    // 原生后端的采样、回调和销毁均在主线程。
    MacGamepadSource();
    explicit MacGamepadSource(std::unique_ptr<MacGamepadBackend> backend);
    MacGamepadSource(const MacGamepadSource&) = delete;
    MacGamepadSource& operator=(const MacGamepadSource&) = delete;
    MacGamepadSource(MacGamepadSource&&) = delete;
    MacGamepadSource& operator=(MacGamepadSource&&) = delete;
    ~MacGamepadSource() override;
    [[nodiscard]] Result<PadSample> Read(std::uint32_t slot) override;
    [[nodiscard]] Result<std::vector<PadReport>> ReadBatch() override;

private:
    struct Impl;
    std::unique_ptr<Impl> State;
};
} // namespace pg::app::detail
