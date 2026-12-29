#pragma once
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <Result.h>
#include <cstddef>
#include <expected>
#include <functional>
#include <mutex>
#include <string>
#include <typeinfo>
#include <utility>

namespace pg::asset
{
// 持久化只写 GetProductId()，反序列化按 ProductId 构造。缓存不参与身份，也不随副本传播。
template <class T>
class AssetRef final
{
public:
    AssetRef() = default;
    explicit AssetRef(ProductId id) noexcept
        : Id(id)
    {
    }
    AssetRef(const AssetRef& other) noexcept
        : Id(other.Id)
    {
    }
    AssetRef& operator=(const AssetRef& other) noexcept
    {
        Id = other.Id;
        ResetWeakPtr();
        return *this;
    }
    ~AssetRef() = default;
    AssetRef(AssetRef&& other) noexcept
        : AssetRef(std::as_const(other))
    {
    }
    AssetRef& operator=(AssetRef&& other) noexcept { return *this = std::as_const(other); }
    [[nodiscard]] bool operator==(const AssetRef& other) const noexcept { return Id == other.Id; }
    [[nodiscard]] bool IsNull() const noexcept { return Id == ProductId{}; }
    [[nodiscard]] ProductId GetProductId() const noexcept { return Id; }
    [[nodiscard]] bool IsValid(const AssetManager& manager) const
    {
        const std::scoped_lock lock(Mutex);
        return manager.Resolve(Id, AssetType<T>::kKind, typeid(T), Cache, nullptr).value_or(false);
    }
    [[nodiscard]] bool IsPending(const AssetManager& manager) const { return !IsNull() && !IsValid(manager); }
    [[nodiscard]] Result<AssetHandle<T>> Get(const AssetManager& manager) const
    {
        detail::External held;
        const std::scoped_lock lock(Mutex);
        if (auto result = manager.Resolve(Id, AssetType<T>::kKind, typeid(T), Cache, &held); !result)
        {
            return std::unexpected(result.error());
        }
        return AssetHandle<T>(std::move(held));
    }
    [[nodiscard]] Result<AssetLoadHandle> LoadAsync(AssetManager& manager, LoadOptions options) const
    {
        return manager.LoadAsync({.Id = Id, .Kind = std::string(AssetType<T>::kKind)}, std::move(options));
    }
    // 仅宿主线程，等待本次产品及其 Hard 依赖。禁止从推进和完成回调重入。
    [[nodiscard]] Result<AssetHandle<T>> LoadSynchronous(AssetManager& manager) const
    {
        auto held = manager.LoadSynchronous({.Id = Id, .Kind = std::string(AssetType<T>::kKind)}, typeid(T));
        if (!held)
        {
            return std::unexpected(held.error());
        }
        return AssetHandle<T>(std::move(*held));
    }
    void ResetWeakPtr() noexcept
    {
        const std::scoped_lock lock(Mutex);
        Cache = {};
    }
    void Reset() noexcept
    {
        Id = {};
        ResetWeakPtr();
    }

private:
    ProductId Id;
    mutable std::mutex Mutex;
    mutable detail::RecordKey Cache;
};
} // namespace pg::asset

template <class T>
struct std::hash<pg::asset::AssetRef<T>>
{
    [[nodiscard]] std::size_t operator()(const pg::asset::AssetRef<T>& ref) const noexcept
    {
        const auto id = ref.GetProductId();
        std::size_t hash = id.SubId;
        for (const auto byte : id.Asset.Bytes)
        {
            hash = (hash * 16777619U) ^ std::to_integer<std::size_t>(byte);
        }
        return hash;
    }
};
