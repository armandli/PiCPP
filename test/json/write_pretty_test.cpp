// TODO(M5): every test here fails until the stub of to_json_pretty in
// json/write.cpp is implemented.  Expected values follow JavaScript's
// JSON.stringify(value, null, indent), which Pi v1.5.0's
// ai/src/utils/validation.ts uses for "Received arguments:".

#include <json/write.h>

#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <util/aliases.h>

using namespace pi::json;

namespace {
Value js(strv text) {
    auto v = parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON in test: " << text;
    return v ? *v : Value{};
}
}  // namespace

// ===========================================================================
// to_json_pretty
// ===========================================================================

TEST(ToJsonPretty, ScalarsMatchCompact) {
    for (strv text : {"null", "true", "false", "42", "-7", "2.5", R"("hi")"})
        EXPECT_EQ(to_json_pretty(js(text)), to_json(js(text))) << text;
}

TEST(ToJsonPretty, EmptyContainersStayOnOneLine) {
    EXPECT_EQ(to_json_pretty(js("[]")), "[]");
    EXPECT_EQ(to_json_pretty(js("{}")), "{}");
}

TEST(ToJsonPretty, FlatObject) {
    EXPECT_EQ(to_json_pretty(js(R"({"path":"a.txt","limit":5})")),
              "{\n"
              "  \"path\": \"a.txt\",\n"
              "  \"limit\": 5\n"
              "}");
}

TEST(ToJsonPretty, FlatArray) {
    EXPECT_EQ(to_json_pretty(js("[1,2]")), "[\n  1,\n  2\n]");
}

TEST(ToJsonPretty, Nested) {
    EXPECT_EQ(to_json_pretty(js(R"({"a":1,"b":[1,{"c":null}],"d":{},"e":[]})")),
              "{\n"
              "  \"a\": 1,\n"
              "  \"b\": [\n"
              "    1,\n"
              "    {\n"
              "      \"c\": null\n"
              "    }\n"
              "  ],\n"
              "  \"d\": {},\n"
              "  \"e\": []\n"
              "}");
}

TEST(ToJsonPretty, IndentFour) {
    EXPECT_EQ(to_json_pretty(js(R"({"a":[1]})"), 4),
              "{\n"
              "    \"a\": [\n"
              "        1\n"
              "    ]\n"
              "}");
}

TEST(ToJsonPretty, KeysKeepInsertionOrder) {
    EXPECT_EQ(to_json_pretty(js(R"({"z":1,"a":2})")), "{\n  \"z\": 1,\n  \"a\": 2\n}");
}

TEST(ToJsonPretty, EscapingMatchesCompact) {
    Value v = js(R"({"k\"ey":"line\nbreak\t\"q\" \\ \u0001 é"})");
    str compact = to_json(v);
    // {"<key>":"<value>"} → {\n  "<key>": "<value>"\n}
    str key_and_value = compact.substr(1, compact.size() - 2);
    s::size_t colon = key_and_value.find("\":\"");
    ASSERT_NE(colon, str::npos);
    str expected = "{\n  " + key_and_value.substr(0, colon + 1) + ": " + key_and_value.substr(colon + 2) + "\n}";
    EXPECT_EQ(to_json_pretty(v), expected);
}

TEST(ToJsonPretty, IntegralDoublesKeepTheirDecimalPoint) {
    // Same number rule as to_json (a documented difference from JSON.stringify).
    EXPECT_EQ(to_json_pretty(js("[1.0]")), "[\n  1.0\n]");
}
