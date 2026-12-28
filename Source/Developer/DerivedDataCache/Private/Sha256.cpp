#include "Sha256.h"

#include "DerivedDataKey.h"

#include <ContentSha256.h>
#include <cstddef>
#include <span>

namespace pg::ddc
{
ContentHash ComputeSha256(std::span<const std::byte> bytes)
{
    return ContentHash{.Bytes = asset::ContentSha256(bytes)};
}
} // namespace pg::ddc
