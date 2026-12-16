#pragma once

#include <Error.h>
#include <ModuleCodePin.h>
#include <PanguECSExport.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <SceneTransform.h>
#include <ScopeIdentity.h>
#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace flecs
{
struct entity; // NOLINT(readability-identifier-naming) flecs 公共类型的前置声明。
struct world;  // NOLINT(readability-identifier-naming) flecs 公共类型的前置声明。
} // namespace flecs

namespace pg::ecs
{
class World;
}

namespace pg::module
{
class ScopeAdmission;
}

namespace pg::scene
{
class SceneComponentAdapter;
namespace detail
{
struct RequestState;
struct ListenerSlot;
struct SceneGraphState;
struct SceneComponentRegistry;
} // namespace detail

struct RequestId
{
    module::ScopeHandle World;
    std::uint64_t Sequence{};

    auto operator<=>(const RequestId&) const noexcept = default;
};

struct SceneInstanceId
{
    module::ScopeHandle World;
    std::uint32_t Slot{};
    std::uint32_t Generation{};

    auto operator<=>(const SceneInstanceId&) const noexcept = default;
};

struct EntityRef
{
    module::ScopeHandle World;
    std::uint64_t Entity{};
    // 由所属 SceneGraph 签发，随实体转移保留，零表示未签发。
    std::uint64_t Serial{};

    auto operator<=>(const EntityRef&) const noexcept = default;
};

struct ExternalBinding
{
    std::string Name;
    SceneInstanceId Instance;
    ObjectKey Object;
};

struct InstanceBinding
{
    std::vector<PlacementId> Placement;
    SceneInstanceId Instance;
};

struct LoadScene
{
    InstanceRecipe Recipe;
    // 保留只传 Recipe 的聚合初始化，兼容 -Wmissing-designated-field-initializers。
    // NOLINTBEGIN(readability-redundant-member-init)
    std::vector<ExternalBinding> Bindings{};
    // 映射本次组合中已经发布的成员，路径只在这份输入中解释。
    std::vector<InstanceBinding> Instances{};
    // NOLINTEND(readability-redundant-member-init)
    bool Editable{};
};

// 编辑 World 用同一份合成数据更新已发布实例。
struct UpdateScene
{
    SceneInstanceId Instance;
    LoadScene Content;
};

// 完成组合内晚发布的可空静态目标。组件仍通过其原适配器准备及写入。
struct BindSceneReferences
{
    SceneInstanceId Instance;
    LoadScene Content;
    std::set<std::pair<ObjectKey, ComponentId>> Components;
};

struct Unload
{
    SceneInstanceId Instance;
};

struct Reparent
{
    EntityRef Node;
    EntityRef Parent;
};

struct Transfer
{
    EntityRef Root;
    EntityRef NewParent;
};

struct Attach
{
    EntityRef Node;
    EntityRef Origin;
    // 保留省略 Local 的聚合初始化。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::optional<AffineTransform> Local{};
};

struct Detach
{
    EntityRef Node;
    // 保留省略 Local 的聚合初始化。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::optional<AffineTransform> Local{};
};

struct Destroy
{
    EntityRef Node;
};

struct ResidencyId
{
    module::ScopeHandle World;
    std::uint64_t Sequence{};

    auto operator<=>(const ResidencyId&) const noexcept = default;
};

struct Retain
{
    SceneInstanceId Instance;
    std::string Owner;
};

struct Release
{
    ResidencyId Id;
};

using SceneCommand = std::variant<LoadScene, Unload, Reparent, Transfer, Attach, Detach, Destroy, Retain, Release,
                                  UpdateScene, BindSceneReferences>;

enum class OutcomeKind : std::uint8_t
{
    kSucceeded,
    kFailed,
    kCanceled,
};

struct ResidencyHolder
{
    ResidencyId Id;
    std::string Owner;
};

enum class TransformFallbackReason : std::uint8_t
{
    kCycle,
    kUnrepresentable,
};

struct TransformFallback
{
    EntityRef Node;
    EntityRef Target;
    SceneInstanceId Instance;
    TransformFallbackReason Reason{};
};

struct SceneReport
{
    module::ScopeHandle World;
    RequestId Request;
    std::optional<SceneInstanceId> Instance;
    AssetId Asset;
    std::vector<PlacementId> Placements;
    std::optional<Error> Failure;
    std::vector<ContentIssue> Issues;
    std::optional<SceneInstanceId> BindingTarget;
    // 保留现有报告的聚合初始化。
    // NOLINTBEGIN(readability-redundant-member-init)
    std::optional<EntityRef> Node{};
    std::optional<EntityRef> Target{};
    std::vector<ResidencyHolder> Holders{};
    std::vector<TransformFallback> FollowerFallbacks{};
    std::optional<Error> CleanupFailure{};
    // NOLINTEND(readability-redundant-member-init)
};

struct CommandOutcome
{
    OutcomeKind Kind{};
    RequestId Request;
    std::optional<SceneInstanceId> Instance;
    SceneReport Report;
    // 保留现有结果的聚合初始化。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::optional<ResidencyId> Residency{};
};

enum class SceneChangeKind : std::uint8_t
{
    kAdded,
    kRetired,
    kModified,
    kDestroyed,
    // 安全点自动恢复，通知的 Request.Sequence 为零。
    kRestoredInheritance,
};

struct SceneChange
{
    SceneChangeKind Kind{};
    RequestId Request;
    SceneInstanceId Instance;
    std::vector<EntityRef> Entities;
    // 保留现有通知的聚合初始化。
    // NOLINTBEGIN(readability-redundant-member-init)
    std::optional<SceneInstanceId> PreviousInstance{};
    // 销毁与卸载通知同时列出保姿态解挂的存活实体。
    std::vector<EntityRef> DetachedFollowers{};
    // NOLINTEND(readability-redundant-member-init)
};

class PG_ECS_API RequestReceipt final
{
public:
    [[nodiscard]] RequestId Id() const noexcept;
    [[nodiscard]] std::optional<CommandOutcome> Poll() const noexcept;

private:
    friend class SceneGraph;
    explicit RequestReceipt(std::shared_ptr<const detail::RequestState> state) noexcept;
    std::shared_ptr<const detail::RequestState> State;
};

// 在 World 主线程释放订阅。订阅令牌可在 World 退休后销毁。
class PG_ECS_API Subscription final
{
public:
    ~Subscription() noexcept;
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;
    Subscription(Subscription&& other) noexcept;
    Subscription& operator=(Subscription&& other) noexcept;

private:
    friend class SceneGraph;
    explicit Subscription(const std::shared_ptr<detail::ListenerSlot>& slot) noexcept;
    void Reset() noexcept;
    std::weak_ptr<detail::ListenerSlot> Slot;
};

class SceneListener final
{
public:
    // 可卸载 Module 必须提供 pin，宿主常驻代码可省略。
    template <typename CallbackType>
        requires std::is_nothrow_invocable_r_v<void, CallbackType&, const SceneChange&>
    explicit SceneListener(CallbackType callback, module::ModuleCodePin code = {}) noexcept
        : Code(std::move(code))
    {
        if constexpr (std::is_pointer_v<CallbackType>)
        {
            if (callback == nullptr)
            {
                return;
            }
        }
        Callback = std::make_unique<Model<CallbackType>>(std::move(callback));
    }

    ~SceneListener() noexcept = default;
    SceneListener(const SceneListener&) = delete;
    SceneListener& operator=(const SceneListener&) = delete;
    SceneListener(SceneListener&&) noexcept = default;
    SceneListener& operator=(SceneListener&&) = delete;

private:
    friend class SceneGraph;
    struct Callable
    {
        virtual ~Callable() noexcept = default;
        Callable(const Callable&) = delete;
        Callable& operator=(const Callable&) = delete;
        Callable(Callable&&) = delete;
        Callable& operator=(Callable&&) = delete;
        virtual void Notify(const SceneChange& change) noexcept = 0;

    protected:
        Callable() = default;
    };

    template <typename CallbackType>
    struct Model final : Callable
    {
        explicit Model(CallbackType&& callback) noexcept
            : Callback(std::move(callback))
        {
        }

        void Notify(const SceneChange& change) noexcept override { Callback(change); }
        CallbackType Callback;
    };

    // 捕获值及其销毁代码先于 pin 释放。
    module::ModuleCodePin Code;
    std::unique_ptr<Callable> Callback;
};

// 随 World 由主线程访问。票据结果独立于 World 借用。
class PG_ECS_API SceneGraph final
{
public:
    SceneGraph(const SceneGraph&) = delete;
    SceneGraph& operator=(const SceneGraph&) = delete;
    SceneGraph(SceneGraph&&) = delete;
    SceneGraph& operator=(SceneGraph&&) = delete;

    [[nodiscard]] Result<RequestReceipt> Submit(SceneCommand command) noexcept;
    // 在同步编辑或启动入口提交一条命令，处理同一安全点已经接纳的请求。
    [[nodiscard]] Result<CommandOutcome> CommitAtSafePoint(SceneCommand command) noexcept;
    // 在原生 flecs 遍历和回调都结束后调用。每次只执行进入安全点时已入队的请求。
    [[nodiscard]] Status Flush() noexcept;
    // 新订阅从下一条通知起生效。取消订阅立即停止接收后续回调。
    [[nodiscard]] Result<Subscription> Subscribe(SceneListener listener) noexcept;
    [[nodiscard]] Status RegisterComponent(ComponentId id, SceneComponentAdapter adapter) noexcept;
    [[nodiscard]] Result<EntityRef> Find(SceneInstanceId instance, const ObjectKey& key) const noexcept;
    [[nodiscard]] Result<flecs::entity> Resolve(EntityRef ref) const noexcept;
    // 将当前 World 中由场景图登记的原生实体转换为带代次的引用。
    [[nodiscard]] Result<EntityRef> Reference(flecs::entity entity) const noexcept;
    // 在有效 World 借用期读取最终变换。非空间节点继承最近空间祖先的变换。
    [[nodiscard]] Result<AffineTransform> WorldTransform(EntityRef ref) const noexcept;
    // 原生句柄受其 World 借用保护。跨 World 或已销毁的原生实体返回 kInvalidEntityRef。
    [[nodiscard]] Result<AffineTransform> WorldTransform(flecs::entity entity) const noexcept;
    // 调用方须在主线程且已退出原生遍历、回调和延迟写入区间，立即写入现有 Local。
    // Progress、场景通知、提交及原生 readonly 期间返回 kUnsafeScenePoint。
    // 临时使用 World 参照时，Local 表示世界姿态，后续恢复继承会保留这次移动。
    [[nodiscard]] Status SetLocalTransform(EntityRef ref, const AffineTransform& local) noexcept;

private:
    friend class ecs::World;
    SceneGraph(module::ScopeHandle world, flecs::world& native, detail::SceneComponentRegistry& components) noexcept;
    ~SceneGraph() noexcept;

    void SetAdmission(module::ScopeAdmission admission) noexcept;
    [[nodiscard]] Status CheckAdmission() const noexcept;
    [[nodiscard]] Status CheckSafePoint() const noexcept;
    void FlushPending() noexcept;
    void Retire() noexcept;
    void Dispatch(const SceneChange& change) noexcept;
    std::unique_ptr<detail::SceneGraphState> Data;
    bool Progressing{};
    bool Flushing{};
    bool Preparing{};
};

struct SceneExternalBindings
{
    std::vector<PlacementId> Placement;
    std::vector<ExternalBinding> Bindings;
};

// 按 Recipe 顺序在安全点逐个提交。published 记录本次组合中所有成功实例，失败时由调用方清理。
[[nodiscard]] PG_ECS_API Status LoadSceneRecipe(SceneGraph& graph, const SceneRecipe& recipe,
                                                std::vector<InstanceBinding>& published, SceneReport& report,
                                                std::span<const SceneExternalBindings> externals = {}) noexcept;
// published 按本次组合的发布顺序传入。预览可只传入实际成功合成的候选。
[[nodiscard]] PG_ECS_API Status BindSceneRecipeReferences(
    SceneGraph& graph, std::span<const InstanceRecipe> recipe, std::span<const InstanceBinding> published,
    SceneReport& report, std::span<const SceneExternalBindings> externals = {}) noexcept;
} // namespace pg::scene
