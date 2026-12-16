#include "Door.h"

#include <EcsError.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <World.h>
#include <WorldInput.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <flecs.h> // IWYU pragma: keep
#include <istream>
#include <locale>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <variant>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::OriginGame
{
namespace
{
struct RequestedDoorPose
{
    scene::AffineTransform Local;
    double Position{};
};

struct Door
{
    double Travel{};
    double Speed{};
    std::optional<scene::AffineTransform> Closed;
    std::optional<RequestedDoorPose> Requested;
    double CommittedPosition{};
    bool Opening{};
    bool KeyHeld{};
};

class PreparedDoor final : public scene::PreparedComponent
{
public:
    PreparedDoor(double travel, double speed) noexcept
        : Value{.Travel = travel, .Speed = speed, .Closed = {}, .Requested = {}}
    {
    }

    void Install(flecs::entity entity, const scene::PublishedEntities& /*entities*/) noexcept override
    {
        entity.set(Value);
    }

private:
    Door Value;
};

[[nodiscard]] std::optional<double> PositiveField(const scene::ComponentRecipe& recipe, scene::FieldId id) noexcept
{
    const auto field = std::ranges::find(recipe.Fields, id, &scene::FieldRecipe::Id);
    const auto* json = field != recipe.Fields.end() ? std::get_if<std::string>(&field->Data) : nullptr;
    if (json == nullptr)
    {
        return std::nullopt;
    }
    // 固定小数点语义，同时支持早于 macOS 26 的 Apple 部署目标。
    std::istringstream number(*json);
    number.imbue(std::locale::classic());
    double value{};
    if (!(number >> value) || !std::isfinite(value) || value <= 0)
    {
        return std::nullopt;
    }
    return (number >> std::ws).eof() ? std::optional{value} : std::nullopt;
}

[[nodiscard]] Result<std::unique_ptr<scene::PreparedComponent>> PrepareDoor(const scene::ComponentRecipe& recipe,
                                                                            const scene::SceneReadView& /*view*/,
                                                                            scene::SceneReport& /*report*/) noexcept
{
    const auto travel = PositiveField(recipe, kDoorTravelField);
    const auto speed = PositiveField(recipe, kDoorSpeedField);
    if (!travel || !speed)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    }
    return std::make_unique<PreparedDoor>(*travel, *speed);
}

void UpdateDoor(ecs::World& world, flecs::entity entity, Door& door, const scene::SceneSpatial& spatial) noexcept
{
    const auto input = app::ReadSimulationInput(world);
    if (!input)
    {
        return;
    }
    if (!door.Closed)
    {
        door.Closed = spatial.Local;
    }
    // 写入可能失败或因队列中更早的错误而跳过。根据已发布的局部姿态确认上一步进度。
    if (door.Requested && spatial.Local == door.Requested->Local)
    {
        door.CommittedPosition = door.Requested->Position;
    }
    door.Requested.reset();
    for (const auto transition : input->Keys)
    {
        if (transition.Key == app::Key::kE)
        {
            if (transition.Pressed && !door.KeyHeld)
            {
                door.Opening = !door.Opening;
            }
            door.KeyHeld = transition.Pressed;
        }
    }
    const double distance = door.Speed * input->DeltaSeconds;
    const double position = door.Opening ? std::min(door.Travel, door.CommittedPosition + distance)
                                         : std::max(0.0, door.CommittedPosition - distance);
    if (position == door.CommittedPosition)
    {
        return;
    }
    auto pose = *door.Closed;
    // 从闭门矩阵后乘局部 X 平移，保留原来的旋转与缩放。
    constexpr auto kTranslation = scene::AffineTransform::kDimension * (scene::AffineTransform::kDimension - 1);
    for (std::size_t axis = 0; axis < scene::AffineTransform::kDimension - 1; ++axis)
    {
        pose.Elements.at(kTranslation + axis) += pose.Elements.at(axis) * position;
    }
    const auto target = world.Scenes().Reference(entity);
    if (target && app::QueueLocalTransform(world, *target, pose))
    {
        door.Requested = RequestedDoorPose{.Local = pose, .Position = position};
    }
}
} // namespace

Status PrepareDoorWorld(ecs::World& world) noexcept
{
    const scene::FieldDescription scalar{
        .Type = kDoorScalarType,
        .Kind = scene::FieldKind::kValue,
        .TargetComponent = {},
        .MustBePresent = true,
    };
    const auto& native = world.Native();
    const auto registered = world.Scenes().RegisterComponent(
        kDoorComponent, scene::SceneComponentAdapter{{{kDoorTravelField, scalar}, {kDoorSpeedField, scalar}},
                                                     native.component<Door>().id(),
                                                     PrepareDoor});
    if (!registered)
    {
        return registered;
    }
    native.component<scene::SceneSpatial>();
    native.system<Door, const scene::SceneSpatial>("OriginGame.UpdateDoor")
        .each([&world](flecs::entity entity, Door& door, const scene::SceneSpatial& spatial) noexcept
              { UpdateDoor(world, entity, door, spatial); });
    return {};
}
} // namespace pg::project::OriginGame
