#include "Content/InputRecipe.h"
#include "Content/MappingCodec.h"
#include <InputMapping.h>
#include <array>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace
{
using namespace pg::input;
using namespace pg::input::content;
constexpr MappingId kId{{1}};
constexpr std::string_view kSource = R"({
 "version":2,"asset":"01000000000000000000000000000000","block":true,"bindings":[
 {"action":"Custom.Move","type":"Axis2D","behavior":"State","device":"Keyboard","control":"Keyboard.W",
 "consume":true,"convert":"DigitalToAxis","outputComponent":"Y","scale":-1},
 {"action":"Custom.Fire","type":"Digital","behavior":"State","device":"Gamepad","control":"Gamepad.LeftStick",
 "consume":false,"inputComponent":"X","convert":"AxisToDigital","deadZone":0.1,"press":0.6,"release":0.4}]})";

TEST(InputRecipe, RoundTrip)
{
    const auto source = DecodeSource(kId, kSource);
    ASSERT_TRUE(source);
    const auto bytes = EncodeRecipe(*source);
    ASSERT_TRUE(bytes);
    const auto recipe = DecodeRecipe(kId, *bytes);
    ASSERT_TRUE(recipe);
    EXPECT_EQ(recipe->Id, source->Id);
    EXPECT_EQ(recipe->Block, source->Block);
    ASSERT_EQ(recipe->Bindings.size(), source->Bindings.size());
    for (std::size_t index = 0; index < source->Bindings.size(); ++index)
    {
        const auto& actual = recipe->Bindings.at(index);
        const auto& expected = source->Bindings.at(index);
        EXPECT_EQ(actual.Action.Key, expected.Action.Key);
        EXPECT_EQ(actual.Action.Type, expected.Action.Type);
        EXPECT_EQ(actual.Action.Mode, expected.Action.Mode);
        EXPECT_EQ(actual.Control, expected.Control);
        EXPECT_EQ(actual.Device, expected.Device);
        EXPECT_EQ(actual.Consume, expected.Consume);
        EXPECT_EQ(actual.Convert, expected.Convert);
        EXPECT_EQ(actual.InputComponent, expected.InputComponent);
        EXPECT_EQ(actual.OutputComponent, expected.OutputComponent);
        EXPECT_EQ(actual.Scale, expected.Scale);
        EXPECT_EQ(actual.DeadZone, expected.DeadZone);
        EXPECT_EQ(actual.Press, expected.Press);
        EXPECT_EQ(actual.Release, expected.Release);
    }
    EXPECT_FALSE(DecodeRecipe(MappingId{{2}}, *bytes));
}

TEST(InputRecipe, RejectsMalformedRecipe)
{
    const auto source = DecodeSource(kId, kSource);
    ASSERT_TRUE(source);
    auto bytes = EncodeRecipe(*source);
    ASSERT_TRUE(bytes);
    const auto object = nlohmann::json::from_cbor(AsChars(*bytes));
    ASSERT_TRUE(object.is_object());
    for (const auto& patch : {
             nlohmann::json{{"recipeVersion", 2}},
             nlohmann::json{{"block", 1}},
             nlohmann::json{{"magic", "OTHER"}},
             nlohmann::json{{"unknown", false}},
         })
    {
        auto changed = object;
        changed.update(patch);
        const auto wire = nlohmann::json::to_cbor(changed);
        EXPECT_FALSE(DecodeRecipe(kId, std::as_bytes(std::span(wire))));
    }
    auto changed = object;
    changed.at("bindings").at(1).at("type") = false;
    const auto wire = nlohmann::json::to_cbor(changed);
    const auto invalid = DecodeRecipe(kId, std::as_bytes(std::span(wire)));
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().FieldPath, "bindings[1].type");
    EXPECT_FALSE(DecodeRecipe(kId, std::span(*bytes).first(bytes->size() - 1)));
    bytes->push_back(std::byte{0});
    EXPECT_FALSE(DecodeRecipe(kId, *bytes));
}

TEST(InputRecipe, RejectsDenseContainersBeforeDom)
{
    // 空 map 在 CBOR 中只占一个字节，不能允许它先在 DOM 中展开。
    const std::vector<nlohmann::json> emptyMaps(4096, nlohmann::json::object());
    const auto expectPreflightRejection = [](const nlohmann::json& document, std::string_view field)
    {
        const auto wire = nlohmann::json::to_cbor(document);
        EXPECT_FALSE(RecipeView::Inspect(std::as_bytes(std::span{wire})));
        const auto result = DecodeRecipe(kId, std::as_bytes(std::span{wire}));
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().FieldPath, field);
    };
    expectPreflightRejection(emptyMaps, "$");
    const auto source = DecodeSource(kId, kSource);
    ASSERT_TRUE(source);
    const auto bytes = EncodeRecipe(*source);
    ASSERT_TRUE(bytes);
    auto document = nlohmann::json::from_cbor(AsChars(*bytes));
    document.at("bindings") = emptyMaps;
    expectPreflightRejection(document, "bindings[0]");
    document.at("bindings") = nlohmann::json::array({nlohmann::json::array()});
    expectPreflightRejection(document, "bindings[0]");
}

TEST(InputRecipe, RejectsDuplicateFieldsAndInvalidBindings)
{
    const auto source = DecodeSource(kId, kSource);
    ASSERT_TRUE(source);
    auto bytes = EncodeRecipe(*source);
    ASSERT_TRUE(bytes);
    auto changed = nlohmann::json::from_cbor(AsChars(*bytes));
    changed.at("bindings").at(1).at("release") = 0.9;
    const auto wire = nlohmann::json::to_cbor(changed);
    const auto invalid = DecodeRecipe(kId, std::as_bytes(std::span(wire)));
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().FieldPath, "bindings[1].release");
    // CBOR map 从五项变为六项，重复键在 DOM 中会折叠为合法的原对象。
    ASSERT_EQ(bytes->front(), std::byte{0xa5});
    bytes->front() = std::byte{0xa6};
    for (const auto& item : {nlohmann::json("magic"), nlohmann::json("PGINPUT")})
    {
        const auto extra = nlohmann::json::to_cbor(item);
        const auto view = std::as_bytes(std::span(extra));
        bytes->insert(bytes->end(), view.begin(), view.end());
    }
    EXPECT_FALSE(DecodeRecipe(kId, *bytes));
    // 定长数组声明超过剩余字节数时，在请求分配之前拒绝。
    constexpr auto kMaxByte = std::byte{0xff};
    constexpr std::array kShortArray{std::byte{0x9a}, kMaxByte, kMaxByte, kMaxByte, kMaxByte};
    EXPECT_FALSE(DecodeRecipe(kId, kShortArray));
}
} // namespace
