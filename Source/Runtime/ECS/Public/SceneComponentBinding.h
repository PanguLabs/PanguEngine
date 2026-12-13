#pragma once

#include <ModuleCodePin.h>
#include <PanguECSExport.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <concepts>
#include <cstddef>
#include <flecs.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

namespace pg::scene
{
class PG_ECS_API SceneReadView final
{
public:
    ~SceneReadView() noexcept = default;
    SceneReadView(const SceneReadView&) = delete;
    SceneReadView& operator=(const SceneReadView&) = delete;
    SceneReadView(SceneReadView&&) = delete;
    SceneReadView& operator=(SceneReadView&&) = delete;

    // 组件 ID 必须来自当前 World。值只在本次准备或复核回调内借用。
    [[nodiscard]] const void* Read(EntityRef entity, ecs_id_t component) const noexcept;
    [[nodiscard]] const void* ReadSingleton(ecs_id_t component) const noexcept;

private:
    friend struct detail::SceneGraphState;
    explicit SceneReadView(const detail::SceneGraphState& state) noexcept;
    const detail::SceneGraphState& State;
};

class PG_ECS_API PublishedEntities final
{
public:
    ~PublishedEntities() noexcept = default;
    PublishedEntities(const PublishedEntities&) = delete;
    PublishedEntities& operator=(const PublishedEntities&) = delete;
    PublishedEntities(PublishedEntities&&) = delete;
    PublishedEntities& operator=(PublishedEntities&&) = delete;

    [[nodiscard]] std::optional<EntityRef> Find(const ObjectKey& key) const noexcept;
    [[nodiscard]] std::optional<EntityRef> Reference(FieldId field) const noexcept;

private:
    friend struct detail::SceneGraphState;
    PublishedEntities(const std::map<ObjectKey, EntityRef>& objects,
                      const std::map<FieldId, EntityRef>& references) noexcept;
    const std::map<ObjectKey, EntityRef>& Objects;
    const std::map<FieldId, EntityRef>& References;
};

class PreparedComponent
{
public:
    virtual ~PreparedComponent() noexcept = default;
    PreparedComponent(const PreparedComponent&) = delete;
    PreparedComponent& operator=(const PreparedComponent&) = delete;
    PreparedComponent(PreparedComponent&&) = delete;
    PreparedComponent& operator=(PreparedComponent&&) = delete;

    // 跨安全点准备的资源可在安装前使用最新已发布状态复核。
    [[nodiscard]] virtual Status Validate(const SceneReadView& /*view*/, SceneReport& /*report*/) const noexcept
    {
        return {};
    }
    // 仅安装当前组件。target 和 entities 只在本次调用中有效，业务回调由提交通知触发。
    virtual void Install(flecs::entity target, const PublishedEntities& entities) noexcept = 0;

protected:
    PreparedComponent() = default;
};

class SceneComponentAdapter final
{
public:
    class Preparer final
    {
        using PreparationResult = Result<std::unique_ptr<PreparedComponent>>;

    public:
        Preparer() noexcept = default;
        // 保留空准备器的传参方式。
        // NOLINTNEXTLINE(cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
        Preparer(std::nullptr_t) noexcept {}
        ~Preparer() noexcept = default;
        Preparer(const Preparer&) = delete;
        Preparer& operator=(const Preparer&) = delete;
        Preparer(Preparer&&) noexcept = default;
        Preparer& operator=(Preparer&&) noexcept = default;

        template <typename Function>
            requires(!std::same_as<Function, Preparer> &&
                     std::is_nothrow_invocable_r_v<PreparationResult, const Function&, const ComponentRecipe&,
                                                   const SceneReadView&, SceneReport&>)
        // 保留适配器直接接收回调的接口。
        // NOLINTNEXTLINE(cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
        Preparer(Function prepare)
        {
            if constexpr (std::is_pointer_v<Function> || std::is_member_pointer_v<Function>)
            {
                if (prepare == nullptr)
                {
                    return;
                }
            }
            Implementation = std::make_unique<Model<Function>>(std::move(prepare));
        }

        [[nodiscard]] explicit operator bool() const noexcept { return Implementation != nullptr; }
        // 成功注册的适配器始终有准备回调。
        [[nodiscard]] PreparationResult operator()(const ComponentRecipe& recipe, const SceneReadView& view,
                                                   SceneReport& report) const noexcept
        {
            return Implementation->Invoke(recipe, view, report);
        }

    private:
        struct Callable
        {
            Callable() = default;
            virtual ~Callable() noexcept = default;
            Callable(const Callable&) = delete;
            Callable& operator=(const Callable&) = delete;
            Callable(Callable&&) = delete;
            Callable& operator=(Callable&&) = delete;
            [[nodiscard]] virtual PreparationResult Invoke(const ComponentRecipe& recipe, const SceneReadView& view,
                                                           SceneReport& report) const noexcept = 0;
        };

        template <typename Function>
        struct Model final : Callable
        {
            explicit Model(Function&& prepare)
                : Prepare(std::move(prepare))
            {
            }

            [[nodiscard]] PreparationResult Invoke(const ComponentRecipe& recipe, const SceneReadView& view,
                                                   SceneReport& report) const noexcept override
            {
                return std::invoke(Prepare, recipe, view, report);
            }

            Function Prepare;
        };

        std::unique_ptr<Callable> Implementation;
    };

    // 原生组件应先注册。可卸载 Module 提供 pin，常驻代码可省略。
    SceneComponentAdapter(std::map<FieldId, FieldDescription> fields, ecs_id_t nativeId, Preparer prepare,
                          module::ModuleCodePin code = {}) noexcept
        : Code(std::move(code))
        , Prepare(std::move(prepare))
        , Fields(std::move(fields))
        , NativeId(nativeId)
    {
    }
    ~SceneComponentAdapter() noexcept = default;
    SceneComponentAdapter(const SceneComponentAdapter&) = delete;
    SceneComponentAdapter& operator=(const SceneComponentAdapter&) = delete;
    SceneComponentAdapter(SceneComponentAdapter&&) noexcept = default;
    SceneComponentAdapter& operator=(SceneComponentAdapter&&) = delete;

private:
    friend class SceneGraph;
    friend struct detail::SceneGraphState;
    // 先销毁准备器的捕获值，再释放 provider 代码。
    module::ModuleCodePin Code;
    Preparer Prepare;
    std::map<FieldId, FieldDescription> Fields;
    ecs_id_t NativeId;
};

// 每个消费 Module 用 Native().component<T>() 绑定本地的 flecs C++ 类型缓存。
struct SceneSpatial
{
    AffineTransform Local;
    // 通过 SceneGraph 的 Attach 和 Detach 请求修改。
    std::optional<EntityRef> Origin;
};

struct SceneRenderable
{
    ResourceKey Mesh;
    ResourceKey Material;
};

struct SceneReferences
{
    std::optional<EntityRef> Nullable;
    std::optional<EntityRef> Required;
};
} // namespace pg::scene
