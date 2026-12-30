#pragma once

#include <ContentSha256.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::asset::test
{
using Json = nlohmann::json;
inline const deployment::Identity kIdentity{.ProjectId = "ae51a39deeded2121e247801652b8c9f", .Target = "test"};
inline const deployment::ProductKey kMainKey{.Asset = "ab000000000000000000000000000001"};
inline const deployment::ProductKey kExternalKey{.Asset = "bc000000000000000000000000000002", .SubId = 1};

[[nodiscard]] inline deployment::Bytes AsBytes(std::string_view text)
{
    const auto bytes = std::as_bytes(std::span{text});
    return {bytes.begin(), bytes.end()};
}

[[nodiscard]] inline std::string Digest(std::string_view text)
{
    std::string result;
    for (const auto byte : ContentSha256(AsBytes(text)))
    {
        result += std::format("{:02x}", std::to_integer<unsigned>(byte));
    }
    return result;
}

[[nodiscard]] inline Json Member(std::string_view name, std::string_view value)
{
    return {{"name", name}, {"size", value.size()}, {"sha256", Digest(value)}, {"storage", "file"}};
}

[[nodiscard]] inline Json Product(std::uint32_t subId, std::string_view member)
{
    return {
        {"asset", kMainKey.Asset}, {"subId", subId},   {"kind", "InputMapping"},        {"encoding", "Recipe"},
        {"encodingVersion", 2},    {"member", member}, {"dependencies", Json::array()},
    };
}

// 用真实入口、Catalog 与包绑定，只替换外部字节来源。
struct PackageFiles
{
    std::map<std::string, deployment::Bytes, std::less<>> Files;
    std::map<std::string, unsigned, std::less<>> Reads;
};

struct Bundle
{
    std::shared_ptr<PackageFiles> Pack = std::make_shared<PackageFiles>();
    deployment::Entry Entry;

    void AddCatalog(std::string_view owner, std::string_view path, Json products, Json members)
    {
        const auto text =
            Json{
                {"version", 1},   {"projectId", kIdentity.ProjectId}, {"target", kIdentity.Target},
                {"owner", owner}, {"products", std::move(products)},  {"members", std::move(members)},
            }
                .dump();
        Entry.Catalogs.push_back({
            .Owner = std::string{owner},
            .Provider = std::string{owner},
            .Path = std::string{path},
            .Size = text.size(),
            .Sha256 = Digest(text),
        });
        Entry.Install.Owners.emplace(owner,
                                     deployment::OwnerBinding{.Provider = std::string{owner}, .Dependencies = {}});
        Pack->Files[Entry.Root + "/" + std::string{path}] = AsBytes(text);
    }

    explicit Bundle(bool multiDomain = false)
    {
        Entry.Identity = kIdentity;
        Entry.Root = deployment::kBundleRoot;
        if (multiDomain)
        {
            AddCatalog("Engine", "Domains/0/catalog.json", Json::array(), Json::array());
        }
        auto main = Product(0, "Products/main");
        main.emplace("key", "/Game/Action.input");
        auto edge = Json{
            {"asset", kMainKey.Asset}, {"subId", 1},          {"kind", "InputMapping"},
            {"load", "Hard"},          {"location", "Local"}, {"scope", "Runtime"},
        };
        auto& dependencies = main.at("dependencies");
        dependencies.push_back(edge);
        edge.at("load") = "Soft";
        dependencies.push_back(edge);
        dependencies.push_back(edge);
        edge.at("location") = "External";
        edge.at("asset") = kExternalKey.Asset;
        edge.emplace("provider", "extra");
        dependencies.push_back(edge);
        Entry.Install.ExternalProducts.emplace(
            kExternalKey,
            deployment::ExternalProduct{.Owner = "ProjectPlugin/extra", .Provider = "extra", .Kind = "InputMapping"});
        AddCatalog("Project", multiDomain ? "Domains/1/catalog.json" : "catalog.json",
                   Json::array({main, Product(1, "Products/one"), Product(3, "Products/three")}),
                   Json::array({
                       Member("Input/index.json", "index"),
                       Member("Products/main", "main"),
                       Member("Products/one", "one"),
                       Member("Products/three", "three"),
                   }));
        const std::string prefix = multiDomain ? "CompiledAssets/Domains/1/" : "CompiledAssets/";
        Pack->Files[prefix + "Products/main"] = AsBytes("main");
        Pack->Files[prefix + "Products/one"] = AsBytes("one");
        Pack->Files[prefix + "Products/three"] = AsBytes("three");
        Pack->Files[prefix + "Input/index.json"] = AsBytes("index");
    }

    [[nodiscard]] deployment::Checked<deployment::DeploymentView> Open() const
    {
        auto entry = deployment::EncodeEntry(Entry);
        if (!entry)
        {
            return std::unexpected(entry.error());
        }
        Pack->Files["current.json"] = std::move(*entry);
        return deployment::OpenDeployment(
            deployment::Source{
                [pack = Pack](std::string_view name, std::uint64_t limit) -> deployment::Checked<deployment::Bytes>
                {
                    ++pack->Reads[std::string{name}];
                    const auto it = pack->Files.find(name);
                    if (it == pack->Files.end() || it->second.size() > limit)
                    {
                        return std::unexpected(deployment::DeploymentError{
                            // 与部署读取器一致。缺失是可缓存的读取故障，超限不进入失败缓存。
                            .Code = it == pack->Files.end() ? deployment::DeploymentErrorCode::kPath
                                                            : deployment::DeploymentErrorCode::kLimit,
                            .Field = "source",
                            .Member = std::string{name},
                        });
                    }
                    return it->second;
                }},
            kIdentity, deployment::Layout::kBundle);
    }
};
} // namespace pg::asset::test
