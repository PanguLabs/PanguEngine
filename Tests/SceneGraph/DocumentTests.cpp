#include "SceneContentFixture.h"

#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <gtest/gtest.h>
#include <string>
#include <type_traits>
#include <vector>

namespace pg::scene::test
{
namespace
{
static_assert(!std::is_convertible_v<NodeId, AssetId>);
static_assert(!NodeId{}.IsValid());

TEST(Document, RoundTripsOrphanAndIdentity)
{
    const ObjectKey leftKey{.Placements = {kLeft, kNested}, .Node = kEngine};
    const ObjectKey rightKey{.Placements = {kRight, kNested}, .Node = kEngine};
    const ReferenceValue missing{
        .Kind = ReferenceKind::kRequired,
        .Target = ReferenceTarget{.TopPlacement = kLeft, .Object = {.Placements = {kNested}, .Node = kEngine}},
        .ExternalBinding = {},
    };
    const DocumentComponent bridge{
        .Id = kComponent,
        .Fields = {{.Id = kConnection, .Value = {.Type = kReferenceType, .Data = missing}}},
    };
    const OverrideRecord orphan{
        .TopPlacement = kLeft,
        .Key = {.Object = {.Placements = {kNested}, .Node = kEngine}, .Component = kComponent, .Field = kColor},
        .OriginalValue = {.Type = kColorType, .Data = std::string{"[1, 0, 0, 1]"}},
    };
    const SceneDocument original{
        .Asset = kSceneAsset,
        .Kind = DocumentKind::kScene,
        .Nodes =
            {
                {.Id = kBridge, .Name = "Engine", .Parent = {}, .Components = {bridge}},
                {.Id = kReplacement, .Name = "Engine", .Parent = kBridge, .Components = {}},
            },
        .Placements =
            {
                {.Id = kLeft, .Asset = kPrefabAsset, .Kind = PlacementKind::kPrefab, .Parent = {}},
                {.Id = kRight, .Asset = kPrefabAsset, .Kind = PlacementKind::kPrefab, .Parent = {}},
            },
        .Overrides = {orphan},
    };

    const auto encoded = EncodeDocument(original);
    ASSERT_TRUE(encoded.has_value());
    const auto decoded = DecodeDocument(*encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, original);
    EXPECT_EQ(decoded->Overrides, original.Overrides);
    EXPECT_NE(leftKey, rightKey);
    EXPECT_NE(decoded->Nodes.at(0).Id, decoded->Nodes.at(1).Id);

    auto edited = *decoded;
    edited.Nodes.at(1).Name = "New engine";
    edited.Nodes.at(1).Parent.reset();
    const auto saved = EncodeDocument(edited);
    ASSERT_TRUE(saved.has_value());
    const auto reopened = DecodeDocument(*saved);
    ASSERT_TRUE(reopened.has_value());
    EXPECT_EQ(reopened->Nodes.at(1).Id, original.Nodes.at(1).Id);
    EXPECT_EQ(reopened->Overrides, original.Overrides);
}

TEST(Document, LocatesDuplicateIdentity)
{
    const auto decoded = DecodeDocument(R"({
        "version":1,"kind":"scene","asset":"123456789abcdef00000000000000001",
        "nodes":[
            {"id":"00000000000000000000000000000007","name":"A","parent":null,"components":[]},
            {"id":"00000000000000000000000000000007","name":"B","parent":null,"components":[]}
        ],
        "placements":[],"overrides":[]
    })");
    ASSERT_FALSE(decoded.has_value());
    EXPECT_EQ(decoded.error().Reason, ContentIssueReason::kDuplicateIdentity);
    EXPECT_EQ(decoded.error().Document, kSceneAsset);
    EXPECT_EQ(decoded.error().Node, kBridge);
    EXPECT_EQ(decoded.error().Path, "/nodes/1/id");
}

TEST(Document, LocatesInvalidRootKind)
{
    const auto decoded = DecodeDocument(R"({
        "version":1,"kind":"world","asset":"123456789abcdef00000000000000001",
        "nodes":[],"placements":[],"overrides":[]
    })");
    ASSERT_FALSE(decoded.has_value());
    EXPECT_EQ(decoded.error().Reason, ContentIssueReason::kInvalidKind);
    EXPECT_EQ(decoded.error().Document, kSceneAsset);
    EXPECT_EQ(decoded.error().Path, "/kind");
}

TEST(Document, LocatesDamagedTypedPayload)
{
    const DocumentComponent component{
        .Id = kComponent,
        .Fields = {{.Id = kColor, .Value = {.Type = kColorType, .Data = std::string{"[1,"}}}},
    };
    const SceneDocument original{
        .Asset = kSceneAsset,
        .Kind = DocumentKind::kScene,
        .Nodes = {{.Id = kBridge, .Name = "Bridge", .Parent = {}, .Components = {component}}},
        .Placements = {},
        .Overrides = {},
    };
    const auto encoded = EncodeDocument(original);
    ASSERT_FALSE(encoded.has_value());
    EXPECT_EQ(encoded.error().Reason, ContentIssueReason::kInvalidValue);
    EXPECT_EQ(encoded.error().Document, kSceneAsset);
    EXPECT_EQ(encoded.error().SourceAsset, kSceneAsset);
    EXPECT_EQ(encoded.error().Node, kBridge);
    EXPECT_EQ(encoded.error().Component, kComponent);
    EXPECT_EQ(encoded.error().Field, kColor);
    EXPECT_EQ(encoded.error().Path, "/nodes/0/components/0/fields/0/value/json");

    const auto decoded = DecodeDocument(R"({
        "version":1,"kind":"scene","asset":"123456789abcdef00000000000000001",
        "nodes":[{
            "id":"00000000000000000000000000000007","name":"Bridge","parent":null,"components":[{
                "id":"00000000000000000000000000000009","fields":[{
                    "id":"0000000000000000000000000000000a",
                    "value":{"type":"0000000000000000000000000000000c","json":"[1,","reference":null}
                }]
            }]
        }],
        "placements":[],"overrides":[]
    })");
    ASSERT_FALSE(decoded.has_value());
    EXPECT_EQ(decoded.error(), encoded.error());
}

TEST(Document, LocatesDuplicateJsonKeys)
{
    const auto root = DecodeDocument(R"({
        "version":1,"kind":"scene",
        "asset":"123456789abcdef00000000000000001",
        "asset":"00000000000000000000000000000002",
        "nodes":[],"placements":[],"overrides":[]
    })");
    ASSERT_FALSE(root.has_value());
    EXPECT_EQ(root.error().Reason, ContentIssueReason::kDuplicateKey);
    EXPECT_EQ(root.error().Path, "/asset");

    const auto nested = DecodeDocument(R"({
        "version":1,"kind":"scene","asset":"123456789abcdef00000000000000001",
        "nodes":[{"id":"00000000000000000000000000000007","name":"Bridge","parent":null,"components":[]},{
            "name":"Engine","parent":null,"components":[],
            "id":"00000000000000000000000000000006",
            "\u0069d":"00000000000000000000000000000008"
        }],
        "placements":[],"overrides":[]
    })");
    ASSERT_FALSE(nested.has_value());
    EXPECT_EQ(nested.error().Reason, ContentIssueReason::kDuplicateKey);
    EXPECT_EQ(nested.error().Path, "/nodes/1/id");
}

TEST(Document, RetainsReferencePlacementPathWhenTargetNodeIsInvalid)
{
    const auto decoded = DecodeDocument(R"({
        "version":1,"kind":"scene","asset":"123456789abcdef00000000000000001",
        "nodes":[{
            "id":"00000000000000000000000000000007","name":"Bridge","parent":null,"components":[{
                "id":"00000000000000000000000000000009","fields":[{
                    "id":"0000000000000000000000000000000b",
                    "value":{"type":"0000000000000000000000000000000d","json":null,"reference":{
                        "kind":"required","binding":"","target":{
                            "top":"00000000000000000000000000000003","object":{
                                "placements":["00000000000000000000000000000005"],
                                "node":"00000000000000000000000000000000"
                            }
                        }
                    }}
                }]
            }]
        }],
        "placements":[],"overrides":[]
    })");
    ASSERT_FALSE(decoded.has_value());
    EXPECT_EQ(decoded.error().Reason, ContentIssueReason::kInvalidIdentity);
    EXPECT_EQ(decoded.error().Path, "/nodes/0/components/0/fields/0/value/reference/target/object/node");
    EXPECT_EQ(decoded.error().Node, kBridge);
    EXPECT_EQ(decoded.error().Field, kConnection);
    const auto& target = decoded.error().Target;
    if (!target.has_value())
    {
        FAIL() << "Missing diagnostic reference target";
    }
    EXPECT_EQ(target->TopPlacement, kLeft);
    EXPECT_EQ(target->Object.Placements, std::vector{kNested});
}

TEST(Document, RetainsOverridePlacementPathWhenTargetNodeIsInvalid)
{
    const auto decoded = DecodeDocument(R"({
        "version":1,"kind":"scene","asset":"123456789abcdef00000000000000001",
        "nodes":[],"placements":[{
            "id":"00000000000000000000000000000003",
            "asset":"00000000000000000000000000000002","kind":"prefab","parent":null
        }],
        "overrides":[{
            "top":"00000000000000000000000000000003","object":{
                "placements":["00000000000000000000000000000005"],
                "node":"00000000000000000000000000000000"
            },
            "component":"00000000000000000000000000000009",
            "field":"0000000000000000000000000000000a",
            "original":{"type":"0000000000000000000000000000000c","json":"[1, 0, 0, 1]","reference":null}
        }]
    })");
    ASSERT_FALSE(decoded.has_value());
    EXPECT_EQ(decoded.error().Reason, ContentIssueReason::kInvalidIdentity);
    EXPECT_EQ(decoded.error().SourceAsset, kPrefabAsset);
    EXPECT_EQ(decoded.error().Path, "/overrides/0/object/node");
    EXPECT_EQ(decoded.error().Placements, (std::vector{kLeft, kNested}));
}
} // namespace
} // namespace pg::scene::test
