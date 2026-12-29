#include "LoaderRegistry.h"
#include "BudgetLedger.h"
#include <AssetBudget.h>
#include <chrono>

#include <AssetError.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <ModuleCodePin.h>
#include <ModuleDeclaration.h>
#include <ModuleError.h>
#include <ModuleUse.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <TaskError.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

namespace pg::asset
{
namespace
{
constexpr module::DeclarationId kLoaderKind{
    .Bytes =
        {
            std::byte{0x5e},
            std::byte{0xf8},
            std::byte{0x13},
            std::byte{0x30},
            std::byte{0x12},
            std::byte{0x94},
            std::byte{0x45},
            std::byte{0x32},
            std::byte{0x91},
            std::byte{0xb6},
            std::byte{0x8f},
            std::byte{0x35},
            std::byte{0x8c},
            std::byte{0x52},
            std::byte{0xde},
            std::byte{0xb6},
        },
};
constexpr std::uint32_t kSchema = 1;

module::DeclarationId MetadataId(module::DeclarationId factory)
{
    // 同一工厂的元数据标识唯一；与已有声明冲突时由事务拒绝整组贡献。
    for (std::size_t index = 0; index < factory.Bytes.size(); ++index)
    {
        factory.Bytes.at(index) ^= kLoaderKind.Bytes.at(index);
    }
    return factory;
}

bool Valid(const LoaderDeclaration& declaration)
{
    return declaration.FactoryId.IsValid() && declaration.MinVersion != 0 &&
           declaration.MinVersion <= declaration.MaxVersion && !declaration.Kind.empty() &&
           !declaration.Encoding.empty() && std::in_range<std::uint32_t>(declaration.Kind.size()) &&
           std::in_range<std::uint32_t>(declaration.Encoding.size());
}

Result<LoaderDeclaration> Parse(const module::RegisteredDeclaration& record)
{
    ByteView bytes = record.Data;
    const auto read = [&](auto& field)
    {
        if (bytes.size() < sizeof(field))
        {
            return false;
        }
        std::memcpy(&field, bytes.data(), sizeof(field));
        bytes = bytes.subspan(sizeof(field));
        return true;
    };
    const auto text = [&](std::string& field)
    {
        std::uint32_t length{};
        if (!read(length) || length > bytes.size() || length == 0)
        {
            return false;
        }
        field.resize(length);
        std::memcpy(field.data(), bytes.data(), length);
        bytes = bytes.subspan(length);
        return true;
    };

    LoaderDeclaration declaration;
    std::uint32_t schema{};
    if (!read(schema) || schema != kSchema || !read(declaration.FactoryId.Bytes) || !read(declaration.MinVersion) ||
        !read(declaration.MaxVersion) || !text(declaration.Kind) || !text(declaration.Encoding) || !bytes.empty() ||
        !Valid(declaration) || MetadataId(declaration.FactoryId) != record.Id)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidDeclaration));
    }
    return declaration;
}
} // namespace

LoaderOps::~LoaderOps() = default;

Status detail::DeclareLoaderData(module::RegistrationContext& context, const LoaderDeclaration& declaration) noexcept
{
    if (!Valid(declaration))
    {
        // 由 Module 锁存首错，即使提供方忽略返回值也不能提交之前的声明。
        constexpr module::DeclarationId kInvalidId{};
        return context.Declare(kInvalidId, "Asset.Loader");
    }

    // 同进程版本化元数据，显式写字段，绝不复制 std::string、指针或填充字节。
    Bytes bytes;
    const auto write = [&](const auto& field) { bytes.append_range(std::as_bytes(std::span{&field, 1U})); };
    const auto text = [&](const std::string& value)
    {
        write(static_cast<std::uint32_t>(value.size()));
        bytes.append_range(std::as_bytes(std::span{value}));
    };
    write(kSchema);
    write(declaration.FactoryId.Bytes);
    write(declaration.MinVersion);
    write(declaration.MaxVersion);
    text(declaration.Kind);
    text(declaration.Encoding);
    return context.DeclareData(MetadataId(declaration.FactoryId), kLoaderKind, bytes, "Asset.Loader");
}

Status DeclareLoader(module::RegistrationContext& context, const LoaderDeclaration& declaration,
                     module::ScopeFactory factory) noexcept
{
    if (const auto data = detail::DeclareLoaderData(context, declaration); !data)
    {
        return data;
    }
    return context.DeclareFactory(declaration.FactoryId, service::Scope::kHost, std::move(factory));
}

LoaderLease::LoaderLease(const detail::LoaderBinding& binding, module::ModuleUse use, module::ModuleCodePin pin,
                         module::ScopeBorrow<LoaderOps> borrow)
    : Provider(binding.Owner)
    , Generation(binding.Handle)
    , Pin(std::make_shared<module::ModuleCodePin>(std::move(pin)))
    , Use(std::move(use))
    , Borrow(std::move(borrow))
{
}

LoaderLease& LoaderLease::operator=(LoaderLease&& other) noexcept
{
    if (this != &other)
    {
        Borrow = std::move(other.Borrow);
        Use = std::move(other.Use);
        Pin = std::move(other.Pin);
        Provider = other.Provider;
        Generation = other.Generation;
    }
    return *this;
}

Result<Footprint> LoaderLease::Estimate(const ProductInfo& product) const noexcept
{
    if (!Borrow)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidHandle));
    }
    return Borrow->Estimate(product);
}

Result<DecodedPayload> LoaderLease::Decode(const ProductInfo& product, BlockLease block, std::stop_token stop,
                                           const detail::Charge* ticket) const noexcept
{
    if (!Borrow)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidHandle));
    }
    const auto start = std::chrono::steady_clock::now();
    const auto budget = ticket != nullptr ? ticket->Data : nullptr;
    auto decoded = Borrow->Decode(DecodeInput(product, std::move(block), std::move(stop), Pin, budget));
    if (budget)
    {
        budget->AddTime(&AssetStats::DecodeTime, std::chrono::steady_clock::now() - start);
    }
    if (decoded && (decoded->Object.get_deleter().Pin != Pin || decoded->Object.get_deleter().Budget != budget))
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidHandle));
    }
    return decoded;
}

Result<PreparedPayload> LoaderLease::Finalize(DecodedPayload payload, DependencyView children,
                                              const detail::Charge* ticket) const noexcept
{
    if (!Borrow || payload.Object.get_deleter().Pin != Pin)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidHandle));
    }
    const auto budget = payload.Object.get_deleter().Budget;
    if (ticket != nullptr && ticket->Data != budget)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    const auto start = std::chrono::steady_clock::now();
    auto prepared = Borrow->Finalize(std::move(payload), children);
    if (budget)
    {
        budget->AddTime(&AssetStats::FinalizeTime, std::chrono::steady_clock::now() - start);
    }
    if (prepared && (prepared->Object.get_deleter().Pin != Pin || prepared->Object.get_deleter().Budget != budget))
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidHandle));
    }
    if (prepared)
    {
        prepared->Object.get_deleter().Provider = Provider;
    }
    return prepared;
}

LoaderRegistry::LoaderRegistry(Acquire acquire)
    : HostThread(std::this_thread::get_id())
    , AcquireLease(std::move(acquire))
{
}

Result<LoaderRegistry> LoaderRegistry::Create(std::span<const module::RegisteredDeclaration> declarations,
                                              const Bind& bind, Acquire acquire)
{
    LoaderRegistry registry(std::move(acquire));
    for (const auto& record : declarations)
    {
        if (record.Kind != kLoaderKind)
        {
            continue;
        }
        auto declaration = Parse(record);
        if (!declaration)
        {
            return std::unexpected(declaration.error());
        }
        if (std::ranges::any_of(registry.Entries,
                                [&](const Entry& entry)
                                {
                                    const auto& old = entry.Declaration;
                                    return old.FactoryId == declaration->FactoryId ||
                                           (old.Kind == declaration->Kind && old.Encoding == declaration->Encoding &&
                                            old.MinVersion <= declaration->MaxVersion &&
                                            declaration->MinVersion <= old.MaxVersion);
                                }))
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kDeclarationConflict));
        }
        auto binding = bind(record.Owner, declaration->FactoryId);
        if (!binding)
        {
            return std::unexpected(binding.error());
        }
        if (binding->Handle.Domain != record.HostDomain || binding->Owner != record.Owner)
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidHandle));
        }
        registry.Entries.push_back({.Declaration = std::move(*declaration), .Binding = std::move(*binding)});
    }
    return registry;
}

Result<LoaderLease> LoaderRegistry::Resolve(const ProductInfo& product) const
{
    if (std::this_thread::get_id() != HostThread)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    if (const auto* entry = Find(product); entry != nullptr && !entry->Stopped)
    {
        return AcquireLease(entry->Binding);
    }
    return std::unexpected(MakeAssetError(AssetError::kMissingLoader));
}

Status LoaderRegistry::Stop(module::ModuleId provider)
{
    if (std::this_thread::get_id() != HostThread)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    bool found{};
    for (auto& entry : Entries)
    {
        if (entry.Binding.Owner == provider)
        {
            found = true;
            entry.Stopped = true;
            entry.Binding.Access = {};
        }
    }
    if (!found)
    {
        return std::unexpected(MakeAssetError(AssetError::kMissingLoader));
    }
    return {};
}

module::ModuleId LoaderRegistry::ProviderOf(const ProductInfo& product) const
{
    const auto* entry = Find(product);
    return entry != nullptr ? entry->Binding.Owner : module::ModuleId{};
}

const LoaderRegistry::Entry* LoaderRegistry::Find(const ProductInfo& product) const
{
    for (const auto& entry : Entries)
    {
        const auto& declaration = entry.Declaration;
        if (declaration.Kind == product.Kind && declaration.Encoding == product.Encoding &&
            declaration.MinVersion <= product.EncodingVersion && product.EncodingVersion <= declaration.MaxVersion)
        {
            return &entry;
        }
    }
    return nullptr;
}
} // namespace pg::asset
