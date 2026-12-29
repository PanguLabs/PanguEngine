#pragma once

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <ModuleCodePin.h>
#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <PanguAssetExport.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeFactory.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace pg::asset
{
namespace detail
{
struct BlockStorage;
struct BlockRead;
struct LoadBudget;
class RecordTable;
class UpdateGroup;
} // namespace detail

class PG_ASSET_API BlockLease final
{
public:
    // 视图借用至最后一个 Lease 释放。允许任意线程持有、归还。
    [[nodiscard]] ByteView View() const noexcept;

private:
    friend struct detail::BlockRead;
    explicit BlockLease(std::shared_ptr<const detail::BlockStorage> storage) noexcept
        : Data(std::move(storage))
    {
    }
    std::shared_ptr<const detail::BlockStorage> Data;
};

struct LoaderDeclaration
{
    std::string Kind;
    std::string Encoding;
    std::uint32_t MinVersion{};
    std::uint32_t MaxVersion{};
    module::DeclarationId FactoryId;
};

// 工厂须通过 Host Scope 的 Own 接纳 std::unique_ptr<LoaderOps>，确保精确的协议类型身份。
[[nodiscard]] PG_ASSET_API Status DeclareLoader(module::RegistrationContext& context,
                                                const LoaderDeclaration& declaration,
                                                module::ScopeFactory factory) noexcept;

struct Footprint
{
    std::uint64_t ResidentBytes{};
    std::uint64_t ScratchBytes{};
};

class LoaderLease;
class DecodeInput;

namespace detail
{
[[nodiscard]] PG_ASSET_API Status GrowLoaderBudget(const std::shared_ptr<LoadBudget>& budget,
                                                   Footprint required) noexcept;

// Pin 随删除器移动。unique_ptr 覆盖赋值先用原删除器销毁旧对象，再替换删除器和保护。
// 载荷可活过 Scope 实例，销毁不得借用 Loader。跨库查询的领域类型须有共享的 RTTI 身份。
template <bool Prepared>
class Payload final
{
public:
    template <class T>
    [[nodiscard]] const T* Get() const noexcept
    {
        return Object && *Object.get_deleter().Type == typeid(T) ? static_cast<const T*>(Object.get()) : nullptr;
    }

    template <class T>
        requires(!Prepared)
    [[nodiscard]] T* Get() noexcept
    {
        return Object && *Object.get_deleter().Type == typeid(T) ? static_cast<T*>(Object.get()) : nullptr;
    }

    [[nodiscard]] std::uint64_t Size() const noexcept { return Object ? Object.get_deleter().Size : 0; }
    [[nodiscard]] module::ModuleId Provider() const noexcept { return Object.get_deleter().Provider; }
    // 仅在载荷的代码保护有效期间借用。
    [[nodiscard]] const std::type_info* Type() const noexcept { return Object ? Object.get_deleter().Type : nullptr; }

    // Finalize 发现需求增加时，在分配前传入所需的常驻和暂存总上界。失败必须停止分配。
    [[nodiscard]] Status Grow(Footprint required) const noexcept
        requires(!Prepared)
    {
        if (!Object)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
        return GrowLoaderBudget(Object.get_deleter().Budget, required);
    }

    template <class T>
        requires(!Prepared)
    [[nodiscard]] Result<Payload<true>> Prepare(std::unique_ptr<T> object, std::uint64_t size) const
    {
        return Payload<true>::Own(Object.get_deleter().Pin, Object.get_deleter().Budget, std::move(object), size);
    }

private:
    friend class RecordTable;
    friend class UpdateGroup;
    friend class pg::asset::DecodeInput;
    friend class pg::asset::LoaderLease;
    template <bool>
    friend class Payload;

    struct Deleter
    {
        std::shared_ptr<LoadBudget> Budget;
        std::shared_ptr<const module::ModuleCodePin> Pin;
        module::ModuleId Provider{};
        const std::type_info* Type{};
        std::uint64_t Size{};
        void (*Destroy)(void*) noexcept {};
        void operator()(void* object) const noexcept { Destroy(object); }
    };

    template <class T>
        requires(std::is_object_v<T> && !std::is_array_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T> &&
                 std::is_nothrow_destructible_v<T>)
    [[nodiscard]] static Result<Payload> Own(const std::shared_ptr<const module::ModuleCodePin>& pin,
                                             const std::shared_ptr<LoadBudget>& budget, std::unique_ptr<T> object,
                                             std::uint64_t size)
    {
        if (!pin || !object)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        const auto destroy = [](void* value) noexcept { std::default_delete<T>{}(static_cast<T*>(value)); };
        return Payload(object.release(),
                       {.Budget = budget, .Pin = pin, .Type = &typeid(T), .Size = size, .Destroy = destroy});
    }

    Payload(void* object, Deleter deleter) noexcept
        : Object(object, std::move(deleter))
    {
    }
    std::unique_ptr<void, Deleter> Object;
};
} // namespace detail

using DecodedPayload = detail::Payload<false>;
using PreparedPayload = detail::Payload<true>;

class DecodeInput final
{
public:
    ~DecodeInput() = default;
    DecodeInput(const DecodeInput&) = delete;
    DecodeInput& operator=(const DecodeInput&) = delete;
    DecodeInput(DecodeInput&&) = delete;
    DecodeInput& operator=(DecodeInput&&) = delete;
    // 描述仅在 Decode 调用期间有效。块的副本可独立持有。
    [[nodiscard]] const ProductInfo& Product() const noexcept { return *Info; }
    [[nodiscard]] const BlockLease& Block() const noexcept { return Lease; }
    [[nodiscard]] const std::stop_token& Stop() const noexcept { return Token; }
    // 解码实际引用时按字段顺序核对。Loader 不能把目录外的目标加入等待图。
    [[nodiscard]] Status RequireDependency(std::size_t ordinal, ProductId id, std::string_view kind,
                                           LoadPolicy load) const noexcept
    {
        if (ordinal < Info->Dependencies.size())
        {
            const auto& edge = Info->Dependencies.at(ordinal);
            if (edge.Id == id && edge.Kind == kind && edge.Load == load)
            {
                return {};
            }
        }
        return std::unexpected(MakeAssetError(AssetError::kUndeclaredDependency));
    }

    // Decode 扩容前申请新的总上界。只增不减，原始块单独计费。独立无管理器的 Loader 调用不设限。
    [[nodiscard]] Status Grow(Footprint required) const noexcept { return detail::GrowLoaderBudget(Budget, required); }

    template <class T>
    [[nodiscard]] Result<DecodedPayload> Decoded(std::unique_ptr<T> object, std::uint64_t size) const
    {
        return DecodedPayload::Own(Pin, Budget, std::move(object), size);
    }

private:
    friend class LoaderLease;
    DecodeInput(const ProductInfo& info, BlockLease block, std::stop_token stop,
                std::shared_ptr<const module::ModuleCodePin> pin, std::shared_ptr<detail::LoadBudget> budget)
        : Budget(std::move(budget))
        , Lease(std::move(block))
        , Token(std::move(stop))
        , Info(&info)
        , Pin(std::move(pin))
    {
    }
    std::shared_ptr<detail::LoadBudget> Budget;
    BlockLease Lease;
    std::stop_token Token;
    const ProductInfo* Info;
    std::shared_ptr<const module::ModuleCodePin> Pin;
};

// 仅借用就绪的 Hard 子载荷。管理器在 Finalize 返回前将所需的具体子载荷持有转入父版本。
struct DependencyPayload
{
    ProductId Id;
    std::reference_wrapper<const PreparedPayload> Payload;
};
using DependencyView = std::span<const DependencyPayload>;

// 每个 Host 独立构造。Decode 可在 Worker 并发执行，不能查询宿主或直接等待子产品。
class PG_ASSET_API LoaderOps
{
public:
    LoaderOps() = default;
    virtual ~LoaderOps();
    // 返回 false 的 Loader 只保留稳定身份，禁止在 Finalize 后使用直接子视图。
    [[nodiscard]] virtual bool BindsPayloads() const noexcept { return true; }
    LoaderOps(const LoaderOps&) = delete;
    LoaderOps& operator=(const LoaderOps&) = delete;
    LoaderOps(LoaderOps&&) = delete;
    LoaderOps& operator=(LoaderOps&&) = delete;

    [[nodiscard]] virtual Result<Footprint> Estimate(const ProductInfo& product) const noexcept = 0;
    [[nodiscard]] virtual Result<DecodedPayload> Decode(const DecodeInput& input) const noexcept = 0;
    [[nodiscard]] virtual Result<PreparedPayload> Finalize(DecodedPayload payload,
                                                           DependencyView children) const noexcept = 0;
};
} // namespace pg::asset
