#pragma once

#include "DerivedDataKey.h"

#include <cstdint>
#include <functional>

namespace pg::ddc::detail
{
enum class Checkpoint : std::uint8_t
{
    kObjectInstalled,
    kBeforePublish,
    kKeyContended,
};

struct CacheObserver
{
    std::function<void(Checkpoint, const BuildKey&)> Callback;

    void Reached(const Checkpoint point, const BuildKey& key) const
    {
        if (Callback)
        {
            Callback(point, key);
        }
    }
};
} // namespace pg::ddc::detail
