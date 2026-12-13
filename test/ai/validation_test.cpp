#include <ai/validation.h>

#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <util/aliases.h>

// TODO(M5): every test here fails until the stubs in ai/validation.cpp (and
// json/schema.cpp, json/write.cpp's to_json_pretty) are implemented.  Expected
// values follow Pi v1.5.0's ai/src/utils/validation.ts and the messages of
// schema/src/explain.ts.

using namespace pi::ai;
namespace j = pi::json;

namespace {
j::Value parse_or_die(strv text) {
    auto v = j::parse(text);
    EXPECT_TRUE(v.has_value()) << "bad test JSON: " << text;
    return v ? *v : j::Value{};
}

// Pi's read tool schema, with an integer offset to exercise coercion.
Tool read_tool() {
    return Tool{"read", "Read a file", parse_or_die(R"({
        "type":"object",
        "properties":{
            "path":{"type":"string"},
            "offset":{"type":"integer"},
            "limit":{"type":"number"}},
        "required":["path"]})")};
}

ToolCall call(strv arguments, str error = "") {
    return ToolCall{"call_1", "read", parse_or_die(arguments), s::move(error)};
}
}  // namespace

// ===========================================================================
// format_validation_path
// ===========================================================================

TEST(FormatValidationPath, EmptyPointerIsRoot) {
    EXPECT_EQ(format_validation_path(""), "root");
}

TEST(FormatValidationPath, SegmentsBecomeDotted) {
    EXPECT_EQ(format_validation_path("/path"), "path");
    EXPECT_EQ(format_validation_path("/edits/0/oldText"), "edits.0.oldText");
}

TEST(FormatValidationPath, UnescapesPointerTokens) {
    EXPECT_EQ(format_validation_path("/a~1b"), "a/b");
    EXPECT_EQ(format_validation_path("/a~0b"), "a~b");
    EXPECT_EQ(format_validation_path("/x~01"), "x~1") << "~0 is decoded after ~1, as in Pi";
}

// ===========================================================================
// validate_tool_arguments
// ===========================================================================

TEST(ValidateToolArguments, ValidArgumentsComeBack) {
    auto r = validate_tool_arguments(read_tool(), call(R"({"path":"a.txt","limit":10})"));
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(*r, parse_or_die(R"({"path":"a.txt","limit":10})"));
}

TEST(ValidateToolArguments, ArgumentsAreCoerced) {
    ToolCall c = call(R"({"path":"a.txt","offset":"5"})");
    ToolCall original = c;
    auto r = validate_tool_arguments(read_tool(), c);
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(*r, parse_or_die(R"({"path":"a.txt","offset":5})"));
    EXPECT_EQ(c, original) << "the call in the transcript is never modified";
}

TEST(ValidateToolArguments, OptionalNullIsDropped) {
    auto r = validate_tool_arguments(read_tool(), call(R"({"path":"a.txt","offset":null})"));
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(*r, parse_or_die(R"({"path":"a.txt"})"));
}

TEST(ValidateToolArguments, ArgumentsErrorWins) {
    auto r = validate_tool_arguments(read_tool(), call("{}", "Unexpected end of input\n\nReceived arguments:\n{\"pa"));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(), "Invalid arguments for tool \"read\": Unexpected end of input\n\nReceived arguments:\n{\"pa");
}

TEST(ValidateToolArguments, MissingRequiredProperty) {
    auto r = validate_tool_arguments(read_tool(), call("{}"));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(),
              "Validation failed for tool \"read\":\n"
              "  - path: missing\n"
              "\n"
              "Received arguments:\n"
              "{}");
}

TEST(ValidateToolArguments, WrongTypeShowsPrettyArguments) {
    auto r = validate_tool_arguments(read_tool(), call(R"({"path":["a"]})"));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(),
              "Validation failed for tool \"read\":\n"
              "  - path: expected string, got array\n"
              "\n"
              "Received arguments:\n"
              "{\n"
              "  \"path\": [\n"
              "    \"a\"\n"
              "  ]\n"
              "}");
}

TEST(ValidateToolArguments, MultipleErrorsOneLineEach) {
    auto r = validate_tool_arguments(read_tool(), call(R"({"offset":"abc"})"));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(),
              "Validation failed for tool \"read\":\n"
              "  - path: missing\n"
              "  - offset: expected integer, got string\n"
              "\n"
              "Received arguments:\n"
              "{\n"
              "  \"offset\": \"abc\"\n"
              "}");
}

TEST(ValidateToolArguments, ReceivedArgumentsAreTheOriginalOnes) {
    // "5" is coerced for checking, but the message shows what the model sent.
    auto r = validate_tool_arguments(read_tool(), call(R"({"offset":"5"})"));
    ASSERT_FALSE(r.has_value());
    EXPECT_TRUE(r.error().ends_with("Received arguments:\n{\n  \"offset\": \"5\"\n}")) << r.error();
}

TEST(ValidateToolArguments, RootErrorsSayRoot) {
    Tool t{"odd", "", parse_or_die(R"({"type":"string"})")};
    auto r = validate_tool_arguments(t, ToolCall{"c", "odd", j::object_value()});
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(),
              "Validation failed for tool \"odd\":\n"
              "  - root: expected string, got object\n"
              "\n"
              "Received arguments:\n"
              "{}");
}

TEST(ValidateToolArguments, NestedPathsAreDotted) {
    Tool edit{"edit", "", parse_or_die(R"({
        "type":"object",
        "properties":{
            "path":{"type":"string"},
            "edits":{"type":"array","items":{
                "type":"object",
                "properties":{"oldText":{"type":"string"},"newText":{"type":"string"}},
                "required":["oldText","newText"]}}},
        "required":["path","edits"]})")};
    auto r = validate_tool_arguments(edit, ToolCall{"c", "edit", parse_or_die(R"({"path":"a","edits":[{"newText":"x"}]})")});
    ASSERT_FALSE(r.has_value());
    EXPECT_TRUE(r.error().starts_with("Validation failed for tool \"edit\":\n  - edits.0.oldText: missing\n\n")) << r.error();
}

TEST(ValidateToolArguments, EmptySchemaAcceptsAnything) {
    Tool t{"any", "", j::object_value()};
    auto r = validate_tool_arguments(t, ToolCall{"c", "any", parse_or_die(R"({"x":1})")});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(*r, parse_or_die(R"({"x":1})"));
}
