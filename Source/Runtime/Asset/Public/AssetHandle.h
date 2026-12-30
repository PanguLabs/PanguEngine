#pragma once
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string_view>
#include <typeinfo>
#include <utility>

namespace pg::asset
{
// 领域在共享头中为产品类型特化，提供稳定的 static constexpr std::string_view kKind。
template <class T>
struct AssetType;
template <class T>
class AssetRef;
template <class T>
class AssetHandle;
template <class T>
class AssetWeakHandle;
template <class T>
class GroupHold;

namespace detail
{
struct RecordGate;
struct Record;
struct PayloadVersion;

struct RecordKey
{
    std::weak_ptr<RecordGate> Gate;
    ProductId Id;
    std::uint64_t Domain{};
    std::size_t Slot{};
    std::uint64_t Generation{};
};

// 非拥有指针代表一次计数持有。归还只调整计数，析构载荷由宿主推进。
struct ReleaseExternal
{
    PG_ASSET_API void operator()(Record* record) const noexcept;
};
struct ReleaseBorrow
{
    struct BorrowOrigin* Origin{};
    PG_ASSET_API void operator()(PayloadVersion* version) const noexcept;
};
using External = std::unique_ptr<Record, ReleaseExternal>;
using Borrowed = std::unique_ptr<PayloadVersion, ReleaseBorrow>;

[[nodiscard]] PG_ASSET_API RecordKey KeyOf(const Record* record) noexcept;
[[nodiscard]] PG_ASSET_API Result<std::uint64_t> RevisionOf(const Record* record);
[[nodiscard]] PG_ASSET_API Result<External> Promote(const RecordKey& key, std::string_view kind,
                                                    const std::type_info& type);
[[nodiscard]] PG_ASSET_API Result<Borrowed> PinCurrent(const Record* record, std::string_view kind,
                                                       const std::type_info& type);
[[nodiscard]] PG_ASSET_API const PreparedPayload& ValueOf(const PayloadVersion& version) noexcept;
} // namespace detail

// 借用可跨线程移动。只读视图的有效期止于该次借用释放。
template <class T>
class AssetBorrow final
{
public:
    AssetBorrow() = default;
    [[nodiscard]] const T* Get() const noexcept { return Held ? detail::ValueOf(*Held).Get<T>() : nullptr; }
    [[nodiscard]] const T& operator*() const noexcept { return *Get(); }
    [[nodiscard]] const T* operator->() const noexcept { return Get(); }
    [[nodiscard]] explicit operator bool() const noexcept { return Held != nullptr; }

private:
    friend class AssetHandle<T>;
    explicit AssetBorrow(detail::Borrowed held) noexcept
        : Held(std::move(held))
    {
    }
    detail::Borrowed Held;
};

template <class T>
class AssetHandle final
{
public:
    AssetHandle() = default;
    [[nodiscard]] explicit operator bool() const noexcept { return Held != nullptr; }
    [[nodiscard]] Result<AssetHandle> Share() const { return Weak().Lock(); }
    [[nodiscard]] Result<std::uint64_t> Revision() const { return detail::RevisionOf(Held.get()); }
    [[nodiscard]] AssetWeakHandle<T> Weak() const noexcept { return AssetWeakHandle<T>(detail::KeyOf(Held.get())); }
    [[nodiscard]] Result<AssetBorrow<T>> Borrow() const
    {
        auto held = detail::PinCurrent(Held.get(), AssetType<T>::kKind, typeid(T));
        if (!held)
        {
            return std::unexpected(held.error());
        }
        return AssetBorrow<T>(std::move(*held));
    }

private:
    friend class AssetRef<T>;
    friend class AssetLoadHandle;
    friend class AssetWeakHandle<T>;
    friend class GroupHold<T>;
    explicit AssetHandle(detail::External held) noexcept
        : Held(std::move(held))
    {
    }
    detail::External Held;
};

template <class T>
class AssetWeakHandle final
{
public:
    AssetWeakHandle() = default;
    [[nodiscard]] Result<AssetHandle<T>> Lock() const
    {
        auto held = detail::Promote(Key, AssetType<T>::kKind, typeid(T));
        if (!held)
        {
            return std::unexpected(held.error());
        }
        return AssetHandle<T>(std::move(*held));
    }

private:
    friend class AssetHandle<T>;
    explicit AssetWeakHandle(detail::RecordKey key) noexcept
        : Key(std::move(key))
    {
    }
    detail::RecordKey Key;
};
} // namespace pg::asset
