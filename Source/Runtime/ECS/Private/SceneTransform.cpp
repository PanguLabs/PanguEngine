#include "SceneGraphState.h"

#include <EcsError.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <flecs.h>
#include <limits>
#include <map>
#include <ranges>
#include <set>
#include <utility>
#include <vector>

namespace pg::scene
{
namespace
{
constexpr auto kDimension = AffineTransform::kDimension;
constexpr auto kAxes = kDimension - 1;
constexpr auto kTranslation = kAxes * kDimension;
// 对消去和回代的舍入误差留出余量。每列独立缩放，以识别量级悬殊但仍独立的轴。
constexpr auto kTolerance = 64 * std::numeric_limits<double>::epsilon();
constexpr auto kUnrepresentable = std::numeric_limits<double>::infinity();
using WorkingScalar = long double;
using WorkingRow = std::array<WorkingScalar, kAxes + kDimension>;
using WorkingMatrix = std::array<WorkingRow, kAxes>;

[[nodiscard]] constexpr std::size_t Index(std::size_t row, std::size_t column) noexcept
{
    return (column * kDimension) + row;
}

[[nodiscard]] WorkingScalar ProductElement(const AffineTransform& parent, const AffineTransform& local, std::size_t row,
                                           std::size_t column) noexcept
{
    WorkingScalar value{};
    for (std::size_t axis = 0; axis < kDimension; ++axis)
    {
        value +=
            static_cast<WorkingScalar>(parent.Elements.at(Index(row, axis))) * local.Elements.at(Index(axis, column));
    }
    return value;
}

[[nodiscard]] Result<AffineTransform> Multiply(const AffineTransform& parent, const AffineTransform& local) noexcept
{
    AffineTransform result;
    for (std::size_t column = 0; column < kDimension; ++column)
    {
        for (std::size_t row = 0; row < kAxes; ++row)
        {
            result.Elements.at(Index(row, column)) = static_cast<double>(ProductElement(parent, local, row, column));
        }
    }
    if (!result.IsValid())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    }
    return result;
}

[[nodiscard]] std::size_t Eliminate(WorkingMatrix& matrix, std::array<std::size_t, kAxes>& axes,
                                    WorkingScalar pivotTolerance) noexcept
{
    for (std::size_t pivot = 0; pivot < kAxes; ++pivot)
    {
        auto bestRow = pivot;
        auto bestColumn = pivot;
        for (std::size_t row = pivot; row < kAxes; ++row)
        {
            for (std::size_t column = pivot; column < kAxes; ++column)
            {
                if (std::abs(matrix.at(row).at(column)) > std::abs(matrix.at(bestRow).at(bestColumn)))
                {
                    bestRow = row;
                    bestColumn = column;
                }
            }
        }
        if (std::abs(matrix.at(bestRow).at(bestColumn)) <= pivotTolerance)
        {
            return pivot;
        }
        std::swap(matrix.at(pivot), matrix.at(bestRow));
        std::swap(axes.at(pivot), axes.at(bestColumn));
        for (auto& row : matrix)
        {
            std::swap(row.at(pivot), row.at(bestColumn));
        }
        const auto divisor = matrix.at(pivot).at(pivot);
        for (auto& entry : matrix.at(pivot))
        {
            entry /= divisor;
        }
        for (std::size_t row = 0; row < kAxes; ++row)
        {
            if (row == pivot)
            {
                continue;
            }
            auto& entries = matrix.at(row);
            const auto factor = entries.at(pivot);
            for (std::size_t column = pivot; column < entries.size(); ++column)
            {
                entries.at(column) -= factor * matrix.at(pivot).at(column);
            }
        }
    }
    return kAxes;
}

[[nodiscard]] AffineTransform Substitute(WorkingMatrix matrix, const std::array<WorkingScalar, kAxes>& scales,
                                         WorkingScalar pivotTolerance) noexcept
{
    std::array<std::size_t, kAxes> axes{0, 1, 2};
    const auto rank = Eliminate(matrix, axes, pivotTolerance);
    AffineTransform local;
    for (std::size_t column = 0; column < kDimension; ++column)
    {
        for (std::size_t pivot = 0; pivot < kAxes; ++pivot)
        {
            const auto axis = axes.at(pivot);
            // 秩亏时自由变量取零，随后复核完整仿射矩阵。
            local.Elements.at(Index(axis, column)) =
                pivot < rank ? static_cast<double>(matrix.at(pivot).at(kAxes + column) / scales.at(axis)) : 0;
        }
    }
    return local;
}

[[nodiscard]] double RepresentationError(const AffineTransform& parent, const AffineTransform& local,
                                         const AffineTransform& world) noexcept
{
    if (!local.IsValid())
    {
        return kUnrepresentable;
    }
    // 按运行时的乘法和存储精度复核。大平移抵消产生的误差由实际世界分量衡量。
    const auto recomposed = Multiply(parent, local);
    if (!recomposed)
    {
        return kUnrepresentable;
    }
    double maxError{};
    for (std::size_t index = 0; index < world.Elements.size(); ++index)
    {
        const auto expected = world.Elements.at(index);
        const auto error = std::abs(recomposed->Elements.at(index) - expected) / std::max(1.0, std::abs(expected));
        if (!std::isfinite(error) || error > kTolerance)
        {
            return kUnrepresentable;
        }
        maxError = std::max(maxError, error);
    }
    for (std::size_t column = 0; column < kDimension; ++column)
    {
        for (std::size_t row = 0; row < kAxes; ++row)
        {
            const WorkingScalar offset = column == kAxes ? parent.Elements.at(kTranslation + row) : 0;
            const auto expected = static_cast<WorkingScalar>(world.Elements.at(Index(row, column))) - offset;
            WorkingScalar actual{};
            // 在父级坐标差上检查残差，大世界坐标不能掩盖零缩放轴上的位移。
            WorkingScalar scale = std::abs(expected);
            for (std::size_t axis = 0; axis < kAxes; ++axis)
            {
                const auto term = static_cast<WorkingScalar>(parent.Elements.at(Index(row, axis))) *
                                  local.Elements.at(Index(axis, column));
                actual += term;
                scale += std::abs(term);
            }
            if (!std::isfinite(actual) || !std::isfinite(expected) || std::abs(actual - expected) > kTolerance * scale)
            {
                return kUnrepresentable;
            }
        }
    }
    return maxError;
}
} // namespace

namespace detail
{
Result<AffineTransform> SolveLocal(const AffineTransform& parent, const AffineTransform& world,
                                   const AffineTransform& preferred) noexcept
{
    auto bestError = RepresentationError(parent, preferred, world);
    if (bestError == 0)
    {
        return preferred;
    }
    auto best = preferred;
    WorkingMatrix matrix{};
    std::array<WorkingScalar, kAxes> scales{};
    for (std::size_t column = 0; column < kAxes; ++column)
    {
        for (std::size_t row = 0; row < kAxes; ++row)
        {
            scales.at(column) = std::max(scales.at(column),
                                         std::abs(static_cast<WorkingScalar>(parent.Elements.at(Index(row, column)))));
        }
        if (scales.at(column) != 0)
        {
            for (std::size_t row = 0; row < kAxes; ++row)
            {
                matrix.at(row).at(column) = parent.Elements.at(Index(row, column)) / scales.at(column);
            }
        }
    }
    for (std::size_t row = 0; row < kAxes; ++row)
    {
        for (std::size_t column = 0; column < kDimension; ++column)
        {
            matrix.at(row).at(kAxes + column) = world.Elements.at(Index(row, column));
        }
        matrix.at(row).back() -= parent.Elements.at(kTranslation + row);
    }
    // 先用数值秩求解。保留较小的非零主元可能得到更接近的世界姿态。
    for (const auto pivotTolerance : std::array{kTolerance, 0.0})
    {
        const auto candidate = Substitute(matrix, scales, pivotTolerance);
        const auto error = RepresentationError(parent, candidate, world);
        if (error < bestError)
        {
            best = candidate;
            bestError = error;
            if (bestError == 0)
            {
                break;
            }
        }
    }
    if (std::isfinite(bestError))
    {
        return best;
    }
    return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kScenePoseUnrepresentable));
}

TransformView::TransformView(const SceneGraphState& state) noexcept
    : State(&state)
{
}

ecs_entity_t TransformView::Parent(ecs_entity_t entity) const noexcept
{
    if (const auto planned = ParentChanges.find(entity); planned != ParentChanges.end())
    {
        return planned->second;
    }
    return ecs_get_target(State->Native, entity, EcsChildOf, 0);
}

const SceneSpatial* TransformView::Spatial(ecs_entity_t entity) const noexcept
{
    if (const auto edit = Edits.find(entity); edit != Edits.end())
    {
        return &edit->second.Value;
    }
    return HiddenSpatial.contains(entity) ? nullptr : flecs::entity(State->Native, entity).try_get<SceneSpatial>();
}

Result<ecs_entity_t> TransformView::Dependency(ecs_entity_t entity) const noexcept
{
    const auto* spatial = Spatial(entity);
    if (spatial != nullptr)
    {
        const auto edit = Edits.find(entity);
        const bool worldSpace = edit == Edits.end() ? State->Recovering.contains(entity) : edit->second.UseWorldSpace;
        if (worldSpace)
        {
            return 0;
        }
        if (spatial->Origin)
        {
            if (!State->IsAlive(*spatial->Origin))
            {
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
            }
            return spatial->Origin->Entity;
        }
    }
    for (auto ancestor = Parent(entity); ancestor != 0; ancestor = Parent(ancestor))
    {
        if (Spatial(ancestor) != nullptr)
        {
            return ancestor;
        }
    }
    return 0;
}

Result<std::vector<ecs_entity_t>> TransformView::Path(ecs_entity_t entity) const noexcept
{
    std::vector<ecs_entity_t> path;
    std::set<ecs_entity_t> seen;
    while (entity != 0)
    {
        if (!seen.insert(entity).second)
        {
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kSceneTransformCycle));
        }
        path.push_back(entity);
        const auto parent = Dependency(entity);
        if (!parent)
        {
            return std::unexpected(parent.error());
        }
        entity = *parent;
    }
    return path;
}

Result<AffineTransform> TransformView::Evaluate(ecs_entity_t entity,
                                                const std::map<ecs_entity_t, AffineTransform>& fixed) const noexcept
{
    const auto path = Path(entity);
    if (!path)
    {
        return std::unexpected(path.error());
    }
    AffineTransform world;
    for (const auto node : *path | std::views::reverse)
    {
        if (const auto found = fixed.find(node); found != fixed.end())
        {
            world = found->second;
        }
        else if (const auto* spatial = Spatial(node))
        {
            if (!spatial->Local.IsValid())
            {
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
            }
            const auto composed = Multiply(world, spatial->Local);
            if (!composed)
            {
                return std::unexpected(composed.error());
            }
            world = *composed;
        }
    }
    return world;
}

Status TransformView::RestoreInheritance(ecs_entity_t entity) noexcept
{
    const auto* spatial = Spatial(entity);
    if (spatial == nullptr)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    }
    const auto world = spatial->Local;
    const auto [edit, inserted] = Edits.try_emplace(entity, SpatialEdit{.Value = *spatial, .UseWorldSpace = true});
    edit->second.UseWorldSpace = false;
    const auto parent = Dependency(entity);
    const auto parentWorld = parent ? Evaluate(*parent) : Result<AffineTransform>(std::unexpected(parent.error()));
    const auto local = parentWorld ? SolveLocal(*parentWorld, world, world)
                                   : Result<AffineTransform>(std::unexpected(parentWorld.error()));
    if (!local)
    {
        if (inserted)
        {
            Edits.erase(edit);
        }
        else
        {
            edit->second.UseWorldSpace = true;
        }
        return std::unexpected(local.error());
    }
    edit->second.Value.Local = *local;
    return {};
}
} // namespace detail

Result<AffineTransform> SceneGraph::WorldTransform(EntityRef ref) const noexcept
{
    if (!Data->IsAlive(ref))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    return detail::TransformView(*Data).Evaluate(ref.Entity);
}

namespace
{
[[nodiscard]] bool IsLiveNativeEntity(flecs::entity entity, const ecs_world_t* expectedWorld) noexcept
{
    const auto native = entity.world();
    return native.c_ptr() != nullptr && ecs_get_world(native.c_ptr()) == expectedWorld && entity.id() != 0 &&
           entity.is_alive();
}
} // namespace

Result<EntityRef> SceneGraph::Reference(flecs::entity entity) const noexcept
{
    if (IsLiveNativeEntity(entity, Data->Native))
    {
        const auto serial = Data->EntitySerials.find(entity.id());
        if (serial != Data->EntitySerials.end())
        {
            return EntityRef{.World = Data->World, .Entity = serial->first, .Serial = serial->second};
        }
    }
    return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
}

Result<AffineTransform> SceneGraph::WorldTransform(flecs::entity entity) const noexcept
{
    if (!IsLiveNativeEntity(entity, Data->Native))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    return detail::TransformView(*Data).Evaluate(entity.id());
}

Status SceneGraph::SetLocalTransform(EntityRef ref, const AffineTransform& local) noexcept
{
    if (const auto safe = CheckSafePoint(); !safe)
    {
        return safe;
    }
    if (!Data->IsAlive(ref))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    detail::TransformView view(*Data);
    const auto* spatial = view.Spatial(ref.Entity);
    if (spatial == nullptr || !local.IsValid())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    }
    view.Edits.emplace(ref.Entity, detail::SpatialEdit{
                                       .Value = {.Local = local, .Origin = spatial->Origin},
                                       .UseWorldSpace = Data->Recovering.contains(ref.Entity),
                                   });
    if (const auto evaluated = view.Evaluate(ref.Entity); !evaluated)
    {
        return std::unexpected(evaluated.error());
    }
    Flushing = true;
    flecs::entity(Data->Native, ref.Entity).set(view.Edits.at(ref.Entity).Value);
    Flushing = false;
    return {};
}
} // namespace pg::scene
