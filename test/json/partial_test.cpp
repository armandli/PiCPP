// TODO(M5): every test here fails until the stubs in json/partial.cpp are
// implemented.  Expected values follow Pi v1.5.0's ai/src/utils/json-parse.ts
// (and the `partial-json` package it uses), except where json/partial.h
// documents a divergence.

#include <json/partial.h>

#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <json/write.h>
#include <util/aliases.h>

using namespace pi::json;

namespace {
Value js(strv text) {
    auto v = parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON in test: " << text;
    return v ? *v : Value{};
}

// Compact JSON of parse_streaming_json, for readable failure output.
str stream(strv text) {
    return to_json(parse_streaming_json(text));
}
}  // namespace

// ===========================================================================
// repair_json
// ===========================================================================

TEST(RepairJson, ValidJsonUnchanged) {
    strv text = R"({"a":"x\ny\t\"q\" \\ \/ \u00e9","b":[1,2]})";
    EXPECT_EQ(repair_json(text), text);
}

TEST(RepairJson, RawControlCharactersInStringsAreEscaped) {
    EXPECT_EQ(repair_json("{\"a\":\"x\ny\"}"), R"({"a":"x\ny"})");
    EXPECT_EQ(repair_json("\"\t\r\b\f\""), R"("\t\r\b\f")");
}

TEST(RepairJson, OtherControlCharactersUseLowercaseUnicodeEscape) {
    str in = "\"a";
    in += '\x01';
    in += '\x1f';
    in += "b\"";
    EXPECT_EQ(repair_json(in), R"("a\u0001\u001fb")");
}

TEST(RepairJson, ControlCharactersOutsideStringsUntouched) {
    strv text = "{\n\t\"a\": 1\n}";
    EXPECT_EQ(repair_json(text), text);
}

TEST(RepairJson, InvalidEscapeBackslashIsDoubled) {
    // Windows paths and regexes: "C:\dir" → "C:\\dir"
    EXPECT_EQ(repair_json(R"({"p":"C:\dir\x"})"), R"({"p":"C:\\dir\\x"})");
    EXPECT_EQ(repair_json(R"("\d+")"), R"("\\d+")");
}

TEST(RepairJson, ValidEscapesKept) {
    strv text = R"("\" \\ \/ \b \f \n \r \t \u0041")";
    EXPECT_EQ(repair_json(text), text);
}

TEST(RepairJson, IncompleteUnicodeEscapeIsDoubled) {
    EXPECT_EQ(repair_json(R"("\u12")"), R"("\\u12")");
    EXPECT_EQ(repair_json(R"("\uZZZZ")"), R"("\\uZZZZ")");
}

TEST(RepairJson, TrailingBackslashAtEndIsDoubled) {
    EXPECT_EQ(repair_json(R"({"a":"x\)"), R"({"a":"x\\)");
}

TEST(RepairJson, EscapedQuoteDoesNotEndString) {
    // The raw newline after the escaped quote is still inside the string.
    EXPECT_EQ(repair_json("\"a\\\"\nb\""), R"("a\"\nb")");
}

TEST(RepairJson, BackslashOutsideStringsUntouched) {
    EXPECT_EQ(repair_json(R"({"a":1}\x)"), R"({"a":1}\x)");
}

// ===========================================================================
// parse_json_with_repair
// ===========================================================================

TEST(ParseJsonWithRepair, ValidJsonParses) {
    auto v = parse_json_with_repair(R"({"a":[1,"b"]})");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(*v, js(R"({"a":[1,"b"]})"));
}

TEST(ParseJsonWithRepair, RepairsRawNewlines) {
    auto v = parse_json_with_repair("{\"content\":\"line1\nline2\"}");
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(*v, js(R"({"content":"line1\nline2"})"));
}

TEST(ParseJsonWithRepair, RepairsInvalidEscapes) {
    auto v = parse_json_with_repair(R"({"path":"C:\temp\new"})");
    // \t and \n are valid escapes and stay; nothing to repair → parses as is.
    ASSERT_TRUE(v.has_value());
    auto w = parse_json_with_repair(R"({"re":"\d+\s"})");
    ASSERT_TRUE(w.has_value());
    EXPECT_EQ(*w, js(R"({"re":"\\d+\\s"})"));
}

TEST(ParseJsonWithRepair, UnrepairableKeepsTheOriginalError) {
    strv text = R"({"a":)";
    auto v = parse_json_with_repair(text);
    ASSERT_FALSE(v.has_value());
    auto direct = parse(text);
    ASSERT_FALSE(direct.has_value());
    EXPECT_EQ(v.error().message, direct.error().message);
}

// ===========================================================================
// parse_tool_call_arguments
// ===========================================================================

TEST(ParseToolCallArguments, BlankIsEmptyObjectWithoutError) {
    for (strv text : {"", "  ", "\n\t "}) {
        ToolCallArguments a = parse_tool_call_arguments(text);
        EXPECT_EQ(a.arguments, object_value()) << '"' << text << '"';
        EXPECT_EQ(a.error, "") << '"' << text << '"';
    }
}

TEST(ParseToolCallArguments, ObjectParses) {
    ToolCallArguments a = parse_tool_call_arguments(R"({"path":"a.txt","limit":5})");
    EXPECT_EQ(a.arguments, js(R"({"path":"a.txt","limit":5})"));
    EXPECT_EQ(a.error, "");
}

TEST(ParseToolCallArguments, ObjectWithRawNewlineIsRepaired) {
    ToolCallArguments a = parse_tool_call_arguments("{\"content\":\"a\nb\"}");
    EXPECT_EQ(a.arguments, js(R"({"content":"a\nb"})"));
    EXPECT_EQ(a.error, "");
}

TEST(ParseToolCallArguments, MalformedJsonKeepsEmptyObjectAndReportsText) {
    strv text = R"({"path":)";
    ToolCallArguments a = parse_tool_call_arguments(text);
    EXPECT_EQ(a.arguments, object_value());
    auto direct = parse(text);
    ASSERT_FALSE(direct.has_value());
    EXPECT_EQ(a.error, direct.error().message + "\n\nReceived arguments:\n" + str(text));
}

TEST(ParseToolCallArguments, NonObjectsAreErrors) {
    // Pi: typeof parsed !== "object" || parsed === null || Array.isArray(parsed)
    for (strv text : {"null", "[1,2]", "3", R"("text")", "true"}) {
        ToolCallArguments a = parse_tool_call_arguments(text);
        EXPECT_EQ(a.arguments, object_value()) << text;
        EXPECT_EQ(a.error, "Tool arguments must be a JSON object\n\nReceived arguments:\n" + str(text)) << text;
    }
}

TEST(ParseToolCallArguments, ErrorTextQuotesTheOriginalNotTheRepair) {
    str text = "[\"a\nb\"]";  // repaired, parses, but is an array
    ToolCallArguments a = parse_tool_call_arguments(text);
    EXPECT_EQ(a.error, "Tool arguments must be a JSON object\n\nReceived arguments:\n" + text);
}

// ===========================================================================
// parse_streaming_json
// ===========================================================================

TEST(ParseStreamingJson, BlankIsEmptyObject) {
    EXPECT_EQ(stream(""), "{}");
    EXPECT_EQ(stream("   \n"), "{}");
}

TEST(ParseStreamingJson, CompleteJsonParses) {
    EXPECT_EQ(stream(R"({"a":1,"b":[true,null]})"), R"({"a":1,"b":[true,null]})");
}

TEST(ParseStreamingJson, CompleteNonObjectIsReturnedAsIs) {
    EXPECT_EQ(stream("[1,2]"), "[1,2]");
    EXPECT_EQ(stream(R"("s")"), R"("s")");
}

TEST(ParseStreamingJson, CompleteWithRawNewlineIsRepaired) {
    EXPECT_EQ(stream("{\"a\":\"x\ny\"}"), R"({"a":"x\ny"})");
}

TEST(ParseStreamingJson, OpenBraceOnly) {
    EXPECT_EQ(stream("{"), "{}");
}

TEST(ParseStreamingJson, UnterminatedStringKeepsWhatItHas) {
    EXPECT_EQ(stream(R"({"a":"hel)"), R"({"a":"hel"})");
    EXPECT_EQ(stream(R"({"path":"src/ma)"), R"({"path":"src/ma"})");
}

TEST(ParseStreamingJson, UnterminatedEmptyString) {
    EXPECT_EQ(stream(R"({"a":")"), R"({"a":""})");
}

TEST(ParseStreamingJson, TrailingLoneBackslashIsDropped) {
    EXPECT_EQ(stream(R"({"a":"x\)"), R"({"a":"x"})");
}

TEST(ParseStreamingJson, PartialUnicodeEscapeIsDropped) {
    EXPECT_EQ(stream(R"({"a":"x\u00)"), R"({"a":"x"})");
}

TEST(ParseStreamingJson, CompleteEscapesInsideUnterminatedStringAreDecoded) {
    EXPECT_EQ(stream(R"({"a":"x\ny)"), R"({"a":"x\ny"})");
}

TEST(ParseStreamingJson, OpenArraysAndObjectsAreClosed) {
    EXPECT_EQ(stream("[1,[2"), "[1,[2]]");
    EXPECT_EQ(stream(R"({"a":{"b":[1)"), R"({"a":{"b":[1]}})");
}

TEST(ParseStreamingJson, NumbersKeepTheirDigits) {
    EXPECT_EQ(stream(R"({"n":12)"), R"({"n":12})");
    EXPECT_EQ(stream(R"({"n":-3)"), R"({"n":-3})");
    EXPECT_EQ(stream(R"({"n":1.5)"), R"({"n":1.5})");
}

TEST(ParseStreamingJson, IncompleteNumbersAreCutBackOrDropped) {
    EXPECT_EQ(stream(R"({"a":1,"n":-)"), R"({"a":1})");
    EXPECT_EQ(stream(R"({"n":1.)"), R"({"n":1})");
    EXPECT_EQ(stream(R"({"n":1e)"), R"({"n":1})");
}

TEST(ParseStreamingJson, MemberWithoutCompleteValueIsDropped) {
    EXPECT_EQ(stream(R"({"a":1,"b)"), R"({"a":1})");
    EXPECT_EQ(stream(R"({"a":1,"b")"), R"({"a":1})");
    EXPECT_EQ(stream(R"({"a":1,"b":)"), R"({"a":1})");
    EXPECT_EQ(stream(R"({"a":1,"b": )"), R"({"a":1})");
}

TEST(ParseStreamingJson, IncompleteLiteralsAreDropped) {
    // Documented divergence from partial-json's Allow.ALL (see json/partial.h).
    EXPECT_EQ(stream(R"({"a":tr)"), "{}");
    EXPECT_EQ(stream(R"({"a":1,"b":nul)"), R"({"a":1})");
    EXPECT_EQ(stream("[1,fals"), "[1]");
}

TEST(ParseStreamingJson, CompleteLiteralsInPrefixAreKept) {
    EXPECT_EQ(stream(R"({"a":true,"b":null,"c":false,"d)"), R"({"a":true,"b":null,"c":false})");
}

TEST(ParseStreamingJson, TrailingCommaIsIgnored) {
    EXPECT_EQ(stream("[1,"), "[1]");
    EXPECT_EQ(stream(R"({"a":1,)"), R"({"a":1})");
}

TEST(ParseStreamingJson, RawNewlineInUnterminatedStringIsRepaired) {
    EXPECT_EQ(stream("{\"content\":\"line1\nli"), R"({"content":"line1\nli"})");
}

TEST(ParseStreamingJson, NothingUsableIsEmptyObject) {
    EXPECT_EQ(stream("}"), "{}");
    EXPECT_EQ(stream("x"), "{}");
}

TEST(ParseStreamingJson, StreamingEditArgumentsGrowMonotonically) {
    // A typical edit call arriving in fragments.
    str full = R"({"path":"a.cpp","edits":[{"oldText":"int x","newText":"long x"}]})";
    EXPECT_EQ(stream(full.substr(0, 9)), R"({"path":""})");
    EXPECT_EQ(stream(full.substr(0, 15)), R"({"path":"a.cpp"})");
    EXPECT_EQ(stream(full.substr(0, 26)), R"({"path":"a.cpp","edits":[{}]})");
    EXPECT_EQ(stream(full.substr(0, 40)), R"({"path":"a.cpp","edits":[{"oldText":"int"}]})");
    EXPECT_EQ(stream(full), R"({"path":"a.cpp","edits":[{"oldText":"int x","newText":"long x"}]})");
}
