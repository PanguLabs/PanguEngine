#include "Content/MappingCodec.h"
#include <InputEvent.h>
#include <InputMapping.h>

#include <cstddef>
#include <gtest/gtest.h>
#include <initializer_list>
#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace
{
using namespace pg::input;
using Json = nlohmann::json;
constexpr MappingId kId{{1}};
static_assert(sizeof(MappingId) == 16);
constexpr std::string_view kSource =
    R"({"version":2,"asset":"01000000000000000000000000000000","block":false,"bindings":[{"action":"OriginGame.Interact","type":"Digital","behavior":"State","device":"Keyboard","control":"Keyboard.E","consume":true}]})";

TEST(InputCodec, SourceContract)
{
    const auto decoded = content::DecodeSource(kId, kSource);
    ASSERT_TRUE(decoded);
    const auto& mapping = *decoded;
    ASSERT_EQ(mapping.Bindings.size(), 1U);
    EXPECT_EQ(mapping.Id, kId);
    EXPECT_FALSE(mapping.Block);
    EXPECT_EQ(mapping.Bindings.front().Action.Key, "OriginGame.Interact");
    EXPECT_EQ(std::get<PhysicalKey>(mapping.Bindings.front().Control), PhysicalKey::kE);
    EXPECT_TRUE(mapping.Bindings.front().Consume);
    EXPECT_TRUE(content::Validate(mapping));
}

TEST(InputCodec, RejectsInvalidBinding)
{
    const Json source = Json::parse(kSource);
    for (const auto& [field, value] : std::initializer_list<std::pair<std::string, Json>>{
             {"device", "Joystick"},
             {"control", "Mouse.Left"},
             {"control", "Keyboard.Unknown"},
             {"action", ""},
             {"type", "String"},
             {"behavior", "Delta"},
             {"consume", 1},
             {"extra", false},
             {"scale", 1},
             {"deadZone", 0},
             {"inputComponent", "X"},
             {"outputComponent", "Z"},
             {"press", 1},
             {"release", 0},
             {"convert", "AxisToDigital"},
         })
    {
        SCOPED_TRACE(field);
        auto changed = source;
        changed.at("bindings").at(0).update(Json{{field, value}});
        const auto result = content::DecodeSource(kId, changed.dump());
        ASSERT_FALSE(result);
        const auto& error = result.error();
        EXPECT_EQ(error.Id, kId);
        EXPECT_EQ(error.BindingIndex, 0U);
        EXPECT_EQ(error.FieldPath, "bindings[0]." + field);
        EXPECT_FALSE(error.Reason.empty());
    }
}

void ExpectError(std::string_view document, std::string_view field, std::optional<std::size_t> index,
                 std::string_view reason = {})
{
    const auto result = content::DecodeSource(kId, document);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().Id, kId);
    EXPECT_EQ(result.error().BindingIndex, index);
    EXPECT_EQ(result.error().FieldPath, field);
    EXPECT_FALSE(result.error().Reason.empty());
    EXPECT_TRUE(result.error().Reason.contains(reason)) << result.error().Reason;
}

TEST(InputCodec, RequiresKnownFieldsAndVersion)
{
    const auto source = Json::parse(kSource);
    for (const auto* key : {"version", "bindings", "block"})
    {
        auto changed = source;
        changed.erase(key);
        ExpectError(changed.dump(), key, {});
    }
    for (const auto* key : {"action", "type", "behavior", "control", "device", "consume"})
    {
        auto changed = source;
        changed.at("bindings").at(0).erase(key);
        ExpectError(changed.dump(), std::string("bindings[0].") + key, 0, "missing");
    }
    auto changed = source;
    changed.update(Json{{"version", 3}});
    ExpectError(changed.dump(), "version", {}, "version 2");
    changed = source;
    changed.update(Json{{"other", true}});
    ExpectError(changed.dump(), "other", {}, "unknown");
    EXPECT_FALSE(content::DecodeSource({}, kSource));
}

TEST(InputCodec, RejectsDuplicateFieldsBeforeDomOverwritesThem)
{
    ExpectError(R"({"version":2,"version":2,"asset":"01000000000000000000000000000000","block":false,"bindings":[]})",
                "version", {});
    ExpectError(R"({"block":false,"bindings":[{},{"convert":"DigitalToAxis","convert":"AxisToDigital"}],"version":2})",
                "bindings[1].convert", 1);
    ExpectError(R"({"bindings":[{"scale":1e999}]})", "bindings[0].scale", 0);
}

TEST(InputCodec, RejectsRawNulAfterCompleteMapping)
{
    std::string source{kSource};
    source.push_back('\0');
    source += "trailing content";
    ExpectError(source, "$", {});
}

TEST(InputCodec, ValidatesAxisConversionsAndThresholds)
{
    auto source = Json::parse(kSource);
    auto& binding = source.at("bindings").at(0);
    binding.update(Json{
        {"device", "Gamepad"},
        {"control", "Gamepad.RightTrigger"},
        {"convert", "AxisToDigital"},
        {"press", 0.6},
        {"release", 0.4},
        {"deadZone", 0.1},
    });
    ASSERT_TRUE(content::DecodeSource(kId, source.dump()));
    for (const auto& [field, value] : std::initializer_list<std::pair<std::string, double>>{
             {"deadZone", -0.1},
             {"deadZone", -1e-55},
             {"deadZone", 1},
             {"release", -0.01},
             {"release", 0.6},
             {"release", 0.7},
             {"press", 0},
             {"press", 1.1},
             {"press", 1.000000001},
         })
    {
        auto changed = source;
        changed.at("bindings").at(0).update(Json{{field, value}});
        ExpectError(changed.dump(), "bindings[0]." + field, 0);
    }
    for (const auto* key : {"press", "release"})
    {
        auto changed = source;
        changed.at("bindings").at(0).erase(key);
        ExpectError(changed.dump(), std::string("bindings[0].") + key, 0);
    }
    binding.update(Json{{"control", "Gamepad.RightStick"}});
    ExpectError(source.dump(), "bindings[0].convert", 0);
    binding.update(Json{{"inputComponent", "X"}});
    ASSERT_TRUE(content::DecodeSource(kId, source.dump()));
    binding.update(Json{{"device", "Mouse"}});
    binding.update(Json{{"control", "Mouse.Motion"}});
    binding.update(Json{{"behavior", "Delta"}});
    ExpectError(source.dump(), "bindings[0].behavior", 0);
    binding.erase("convert");
    binding.erase("press");
    binding.erase("release");
    binding.update(Json{{"type", "Axis1D"}});
    ExpectError(source.dump(), "bindings[0].deadZone", 0);
    binding.erase("deadZone");
    ASSERT_TRUE(content::DecodeSource(kId, source.dump()));
    binding.update(Json{{"behavior", "State"}});
    ExpectError(source.dump(), "bindings[0].behavior", 0);
}

TEST(InputCodec, RejectsOverlappingSourceComponents)
{
    auto source = Json::parse(kSource);
    auto& bindings = source.at("bindings");
    bindings.at(0).update(Json{{"device", "Gamepad"}, {"control", "Gamepad.RightStick"}, {"type", "Axis2D"}});
    const Json whole = bindings.at(0);
    bindings.push_back(whole);
    ExpectError(source.dump(), "bindings[1].control", 1);
    bindings.at(1).update(Json{{"inputComponent", "Y"}});
    bindings.at(1).update(Json{{"outputComponent", "Y"}});
    ExpectError(source.dump(), "bindings[1].control", 1);
    bindings.at(0).update(Json{{"inputComponent", "X"}});
    bindings.at(0).update(Json{{"outputComponent", "Y"}});
    ASSERT_TRUE(content::DecodeSource(kId, source.dump()));
    bindings.at(1).update(Json{{"action", "OriginGame.Look"}});
    ASSERT_TRUE(content::DecodeSource(kId, source.dump()));
    bindings.at(1).update(Json{{"inputComponent", "X"}});
    ExpectError(source.dump(), "bindings[1].control", 1);
}

TEST(InputCodec, RequiresConsistentActionDeclarations)
{
    auto source = Json::parse(kSource);
    auto& bindings = source.at("bindings");
    auto second = bindings.at(0);
    second.update(Json{{"device", "Gamepad"}, {"control", "Gamepad.LeftStick"}, {"type", "Axis2D"}});
    bindings.push_back(second);
    ExpectError(source.dump(), "bindings[1].type", 1);
    bindings.at(0).update(Json{{"type", "Axis2D"}, {"convert", "DigitalToAxis"}, {"outputComponent", "X"}});
    ASSERT_TRUE(content::DecodeSource(kId, source.dump()));
    bindings.at(1).update(Json{{"device", "Mouse"}, {"control", "Mouse.Wheel"}, {"behavior", "Delta"}});
    ExpectError(source.dump(), "bindings[1].behavior", 1);
}

TEST(InputCodec, RecognizesStandardGamepadControls)
{
    auto source = Json::parse(kSource);
    auto& binding = source.at("bindings").at(0);
    binding.update(Json{{"device", "Gamepad"}});
    for (const auto& [suffix, type] : std::initializer_list<std::pair<std::string_view, std::string_view>>{
             {"FaceSouth", "Digital"},
             {"FaceEast", "Digital"},
             {"FaceWest", "Digital"},
             {"FaceNorth", "Digital"},
             {"LeftShoulder", "Digital"},
             {"RightShoulder", "Digital"},
             {"LeftStickButton", "Digital"},
             {"RightStickButton", "Digital"},
             {"DpadUp", "Digital"},
             {"DpadDown", "Digital"},
             {"DpadLeft", "Digital"},
             {"DpadRight", "Digital"},
             {"Back", "Digital"},
             {"Start", "Digital"},
             {"Guide", "Digital"},
             {"LeftStick", "Axis2D"},
             {"RightStick", "Axis2D"},
             {"LeftTrigger", "Axis1D"},
             {"RightTrigger", "Axis1D"},
         })
    {
        SCOPED_TRACE(suffix);
        binding.update(Json{{"control", "Gamepad." + std::string(suffix)}, {"type", type}});
        EXPECT_TRUE(content::DecodeSource(kId, source.dump()));
    }
}

TEST(InputCodec, TypedMappingsUseTheSameValidation)
{
    auto source = Json::parse(kSource);
    auto& binding = source.at("bindings").at(0);
    binding.update(Json{{"type", "Axis2D"}, {"convert", "DigitalToAxis"}, {"outputComponent", "Y"}, {"scale", -1}});
    const auto decoded = content::DecodeSource(kId, source.dump());
    ASSERT_TRUE(decoded);
    auto mapping = *decoded;
    EXPECT_EQ(mapping.Bindings.at(0).Scale, -1.F);
    for (auto value : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
    {
        mapping.Bindings.at(0).Scale = value;
        const auto invalid = content::Validate(mapping);
        ASSERT_FALSE(invalid);
        EXPECT_EQ(invalid.error().FieldPath, "bindings[0].scale");
    }
    mapping = *decoded;
    mapping.Bindings.at(0).Control = PhysicalKey::kUnknown;
    EXPECT_FALSE(content::Validate(mapping));
    binding.update(Json{{"scale", 1e100}});
    ExpectError(source.dump(), "bindings[0].scale", 0);
    binding.erase("scale");
    binding.erase("convert");
    ExpectError(source.dump(), "bindings[0].outputComponent", 0);
}

TEST(InputCodec, FormalMappingRequiresMatchingIdentity)
{
    std::ifstream fixture(PG_INPUT_FIXTURE_DIR "/InputProject/Assets/game.input");
    ASSERT_TRUE(fixture);
    const std::string source{std::istreambuf_iterator<char>(fixture), {}};
    const auto mapping = content::DecodeSource(kId, source);
    ASSERT_TRUE(mapping);
    EXPECT_EQ(mapping->Id, kId);
    EXPECT_EQ(mapping->Bindings.size(), 9U);
    EXPECT_FALSE(content::DecodeSource(MappingId{{2}}, source));
}
} // namespace
