#pragma once

#include "Catalog.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace pg::deployment
{
struct OwnerBinding
{
    std::string Provider;
    // 键为直接依赖的规范 Owner，值表示是否必需。
    std::map<std::string, bool, std::less<>> Dependencies;
    bool Enabled{true};
    bool Reusable{};
    bool Dlc{};
};

struct ExternalProduct
{
    std::string Owner;
    std::string Provider;
    std::string Kind;
    bool Required{};
    bool Dlc{};

    bool operator==(const ExternalProduct&) const = default;
};

// 来自可信项目策略。外部声明只描述预期身份，不计入已安装产品。
struct InstallMap
{
    std::map<std::string, OwnerBinding, std::less<>> Owners;
    std::map<ProductKey, ExternalProduct> ExternalProducts;
};

struct Package
{
    auto operator<=>(const Package&) const = default;
};

enum class BlockKind : std::uint8_t
{
    kMain,
    kInputIndex,
};

struct BlockKey
{
    std::variant<ProductKey, Package> Owner;
    BlockKind Kind{};
    std::uint32_t Ordinal{};

    auto operator<=>(const BlockKey&) const = default;
};

struct IndexedProduct
{
    std::size_t CatalogOrdinal{};
    CatalogProduct Product;
};

struct IndexedBlock
{
    std::size_t CatalogOrdinal{};
    CatalogMember Member;
};

struct CatalogIndex
{
    // 序号与输入目录顺序一致。所有索引项拥有自己的记录。
    std::vector<std::string> Owners;
    std::map<ProductKey, IndexedProduct> Products;
    std::map<std::string, ProductKey, std::less<>> VirtualKeys;
    std::map<BlockKey, IndexedBlock> Blocks;
    std::optional<DeploymentError> MissingRequiredProvider;
};

// 逐份记录目录集合的使用量，只有整份目录通过限额后才更新计数。
class CatalogSetBudget
{
public:
    [[nodiscard]] Checked<void> Include(const Catalog& catalog);

private:
    std::size_t Products{};
    std::size_t Members{};
    std::size_t Dependencies{};
};

[[nodiscard]] Checked<CatalogIndex> IndexCatalogs(std::span<const Catalog> catalogs, const InstallMap& install);
[[nodiscard]] Checked<void> CheckStartupProviders(const CatalogIndex& index);
} // namespace pg::deployment
