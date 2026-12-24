#include <AndroidWindow.h>
#include <Error.h>
#include <Result.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <vector>

namespace pg::window::android
{
namespace
{
[[nodiscard]] constexpr auto InvalidMotion() noexcept
{
    constexpr auto kDomain = ErrorDomainId::Constant<0x70672e616e647769ULL>();
    constexpr std::uint32_t kInvalidMotion = 1;
    return std::unexpected(Error{kDomain, kInvalidMotion});
}
} // namespace

Status TouchStream::Accept(const Motion& motion, float scale, std::vector<Contact>& out)
{
    const auto [device, action, index, points, canceled] = motion;
    const bool start = action == Action::kDown || action == Action::kPointerDown;
    const bool end = action == Action::kUp || action == Action::kPointerUp;
    if (!start && !end && action != Action::kMove && action != Action::kCancel)
    {
        return InvalidMotion();
    }
    if (!std::isfinite(scale) || scale <= 0.F || ((start || end) && index >= points.size()))
    {
        return InvalidMotion();
    }
    for (auto point = points.begin(); point != points.end(); ++point)
    {
        if (!std::isfinite(point->X / scale) || !std::isfinite(point->Y / scale) ||
            std::ranges::find(point + 1, points.end(), point->Id, &Point::Id) != points.end())
        {
            return InvalidMotion();
        }
    }

    const auto fromDevice = [device](const Contact& contact) { return contact.Device == device; };
    if (action == Action::kCancel)
    {
        for (auto contact : Active)
        {
            if (fromDevice(contact))
            {
                contact.Kind = Phase::kCancel;
                out.push_back(contact);
            }
        }
        std::erase_if(Active, fromDevice);
        return {};
    }

    const bool hasGesture = std::ranges::any_of(Active, fromDevice);
    if (!hasGesture && action != Action::kDown)
    {
        return {};
    }
    const auto findContact = [&](std::int32_t id)
    {
        return std::ranges::find_if(Active,
                                    [&](const Contact& contact) { return fromDevice(contact) && contact.Id == id; });
    };
    const auto refreshContacts = [&]
    {
        for (const auto& point : points)
        {
            if (const auto active = findContact(point.Id); active != Active.end())
            {
                active->X = point.X / scale;
                active->Y = point.Y / scale;
                if (action == Action::kMove)
                {
                    active->Kind = Phase::kMove;
                    out.push_back(*active);
                }
            }
        }
    };
    if (action == Action::kMove)
    {
        refreshContacts();
        return {};
    }
    // 边沿索引已在本批次修改接触表前校验。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-avoid-unchecked-container-access)
    const auto& point = points[index];
    const auto active = findContact(point.Id);
    Contact contact{
        .Device = device,
        .Id = point.Id,
        .X = point.X / scale,
        .Y = point.Y / scale,
        .Kind = Phase::kStart,
    };
    if (start)
    {
        if (active != Active.end() || (action == Action::kDown && hasGesture))
        {
            return InvalidMotion();
        }
        Active.push_back(contact);
        out.push_back(contact);
    }
    else if (active != Active.end())
    {
        if (canceled)
        {
            contact = *active;
            contact.Kind = Phase::kCancel;
        }
        else
        {
            contact.Kind = Phase::kEnd;
        }
        out.push_back(contact);
        Active.erase(active);
    }
    // 边沿事件也携带其余存活触点的坐标，但只发出发生变化的触点。
    refreshContacts();
    return {};
}

void TouchStream::Reset() noexcept { Active.clear(); }
} // namespace pg::window::android
