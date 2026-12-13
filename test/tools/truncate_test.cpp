#include <tools/truncate.h>

#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <json/write.h>
#include <util/aliases.h>

// TODO(M5): every test here fails until the stubs in tools/truncate.cpp are
// implemented.  Expected values follow Pi v1.5.0's
// coding-agent/src/core/tools/truncate.ts.

using namespace pi::tools;
namespace j = pi::json;

namespace {
// `n` lines "L1".."Ln" joined with '\n' (no trailing newline).
str numbered_lines(int n) {
    str out;
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += '\n';
        out += "L" + s::to_string(i);
    }
    return out;
}
}  // namespace

// ===========================================================================
// format_size
// ===========================================================================

TEST(FormatSize, Table) {
    struct Case { int64_t bytes; strv expected; };
    const Case cases[] = {
        {0,              "0B"},
        {1,              "1B"},
        {1023,           "1023B"},
        {1024,           "1.0KB"},
        {1536,           "1.5KB"},
        {51200,          "50.0KB"},
        {1048575,        "1024.0KB"},
        {1048576,        "1.0MB"},
        {1572864,        "1.5MB"},
        {10 * 1048576,   "10.0MB"},
    };
    for (const Case& c : cases) EXPECT_EQ(format_size(c.bytes), c.expected) << c.bytes;
}

// ===========================================================================
// truncate_head
// ===========================================================================

TEST(TruncateHead, WithinLimitsIsUnchanged) {
    TruncationResult r = truncate_head("a\nb\nc");
    EXPECT_EQ(r.content, "a\nb\nc");
    EXPECT_FALSE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::none);
    EXPECT_EQ(r.total_lines, 3);
    EXPECT_EQ(r.total_bytes, 5);
    EXPECT_EQ(r.output_lines, 3);
    EXPECT_EQ(r.output_bytes, 5);
    EXPECT_FALSE(r.last_line_partial);
    EXPECT_FALSE(r.first_line_exceeds_limit);
    EXPECT_EQ(r.max_lines, DEFAULT_MAX_LINES);
    EXPECT_EQ(r.max_bytes, DEFAULT_MAX_BYTES);
}

TEST(TruncateHead, EmptyStringHasNoLines) {
    TruncationResult r = truncate_head("");
    EXPECT_EQ(r.content, "");
    EXPECT_FALSE(r.truncated);
    EXPECT_EQ(r.total_lines, 0);
    EXPECT_EQ(r.total_bytes, 0);
}

TEST(TruncateHead, TrailingNewlineDoesNotStartALine) {
    TruncationResult r = truncate_head("a\nb\n");
    EXPECT_EQ(r.total_lines, 2);
    EXPECT_EQ(r.total_bytes, 4);
    EXPECT_FALSE(r.truncated);
    EXPECT_EQ(r.content, "a\nb\n");
}

TEST(TruncateHead, LineLimit) {
    TruncationResult r = truncate_head(numbered_lines(10), {.max_lines = 3, .max_bytes = 1000});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::lines);
    EXPECT_EQ(r.content, "L1\nL2\nL3");
    EXPECT_EQ(r.total_lines, 10);
    EXPECT_EQ(r.output_lines, 3);
    EXPECT_EQ(r.output_bytes, 8);
    EXPECT_EQ(r.max_lines, 3);
    EXPECT_EQ(r.max_bytes, 1000);
}

TEST(TruncateHead, DefaultLineLimitIs2000) {
    TruncationResult r = truncate_head(numbered_lines(2001));
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::lines);
    EXPECT_EQ(r.output_lines, 2000);
    EXPECT_EQ(r.total_lines, 2001);
}

TEST(TruncateHead, ByteLimitNeverCutsALine) {
    // "aaaa" (4) + "\nbbbb" (5) = 9; "\ncccc" would make 14 > 10.
    TruncationResult r = truncate_head("aaaa\nbbbb\ncccc", {.max_lines = 100, .max_bytes = 10});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::bytes);
    EXPECT_EQ(r.content, "aaaa\nbbbb");
    EXPECT_EQ(r.output_lines, 2);
    EXPECT_EQ(r.output_bytes, 9);
    EXPECT_EQ(r.total_bytes, 14);
}

TEST(TruncateHead, BothLimitsHitExactlyIsLines) {
    // Three lines of 2 bytes: 2 + 3 = 5 bytes for two lines, both limits reached.
    TruncationResult r = truncate_head("ab\ncd\nef", {.max_lines = 2, .max_bytes = 5});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::lines);
    EXPECT_EQ(r.content, "ab\ncd");
}

TEST(TruncateHead, FirstLineExceedsLimit) {
    TruncationResult r = truncate_head("0123456789\nx", {.max_lines = 100, .max_bytes = 5});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::bytes);
    EXPECT_TRUE(r.first_line_exceeds_limit);
    EXPECT_EQ(r.content, "");
    EXPECT_EQ(r.output_lines, 0);
    EXPECT_EQ(r.output_bytes, 0);
    EXPECT_EQ(r.total_lines, 2);
}

TEST(TruncateHead, BytesAreUtf8Bytes) {
    // "é" is 2 bytes: "éé" = 4, "\néé" = 5 → 9 > 8.
    TruncationResult r = truncate_head("éé\néé", {.max_lines = 100, .max_bytes = 8});
    EXPECT_EQ(r.total_bytes, 9);
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.content, "éé");
    EXPECT_EQ(r.output_bytes, 4);
}

// ===========================================================================
// truncate_tail
// ===========================================================================

TEST(TruncateTail, WithinLimitsIsUnchanged) {
    TruncationResult r = truncate_tail("a\nb");
    EXPECT_EQ(r.content, "a\nb");
    EXPECT_FALSE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::none);
    EXPECT_EQ(r.total_lines, 2);
    EXPECT_EQ(r.output_lines, 2);
}

TEST(TruncateTail, EmptyString) {
    TruncationResult r = truncate_tail("");
    EXPECT_FALSE(r.truncated);
    EXPECT_EQ(r.total_lines, 0);
}

TEST(TruncateTail, LineLimitKeepsTheEnd) {
    TruncationResult r = truncate_tail(numbered_lines(10), {.max_lines = 3, .max_bytes = 1000});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::lines);
    EXPECT_EQ(r.content, "L8\nL9\nL10");
    EXPECT_EQ(r.output_lines, 3);
    EXPECT_FALSE(r.last_line_partial);
}

TEST(TruncateTail, TrailingNewlineDoesNotCountAsALine) {
    TruncationResult r = truncate_tail(numbered_lines(5) + "\n", {.max_lines = 2, .max_bytes = 1000});
    EXPECT_EQ(r.total_lines, 5);
    EXPECT_EQ(r.content, "L4\nL5");
}

TEST(TruncateTail, ByteLimitKeepsWholeLinesFromTheEnd) {
    TruncationResult r = truncate_tail("aaaa\nbbbb\ncccc", {.max_lines = 100, .max_bytes = 10});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::bytes);
    EXPECT_EQ(r.content, "bbbb\ncccc");
    EXPECT_EQ(r.output_lines, 2);
    EXPECT_EQ(r.output_bytes, 9);
    EXPECT_FALSE(r.last_line_partial);
}

TEST(TruncateTail, BothLimitsHitExactlyIsLines) {
    TruncationResult r = truncate_tail("ab\ncd\nef", {.max_lines = 2, .max_bytes = 5});
    EXPECT_EQ(r.truncated_by, TruncatedBy::lines);
    EXPECT_EQ(r.content, "cd\nef");
}

TEST(TruncateTail, HugeLastLineIsKeptPartially) {
    TruncationResult r = truncate_tail("x\n0123456789", {.max_lines = 100, .max_bytes = 4});
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.truncated_by, TruncatedBy::bytes);
    EXPECT_TRUE(r.last_line_partial);
    EXPECT_EQ(r.content, "6789");
    EXPECT_EQ(r.output_lines, 1);
    EXPECT_EQ(r.output_bytes, 4);
}

TEST(TruncateTail, PartialLineStartsOnACharacterBoundary) {
    // "aéé" = 1 + 2 + 2 bytes; the last 3 bytes start mid-"é", so the cut
    // moves forward to the last "é" (2 bytes).
    TruncationResult r = truncate_tail("aéé", {.max_lines = 100, .max_bytes = 3});
    EXPECT_TRUE(r.last_line_partial);
    EXPECT_EQ(r.content, "é");
    EXPECT_EQ(r.output_bytes, 2);
}

// ===========================================================================
// truncate_line
// ===========================================================================

TEST(TruncateLine, ShortLineIsUnchanged) {
    EXPECT_EQ(truncate_line("abc", 3), (TruncatedLine{"abc", false}));
    EXPECT_EQ(truncate_line("", 3), (TruncatedLine{"", false}));
}

TEST(TruncateLine, LongLineGetsSuffix) {
    EXPECT_EQ(truncate_line("abcdef", 3), (TruncatedLine{"abc... [truncated]", true}));
}

TEST(TruncateLine, CountsCodePointsNotBytes) {
    // 4 code points, 8 bytes: within a 4-character limit.
    EXPECT_EQ(truncate_line("éééé", 4), (TruncatedLine{"éééé", false}));
    EXPECT_EQ(truncate_line("ééééé", 4), (TruncatedLine{"éééé... [truncated]", true}));
}

TEST(TruncateLine, DefaultIs500Characters) {
    str line(500, 'x');
    EXPECT_FALSE(truncate_line(line).was_truncated);
    line += 'y';
    TruncatedLine t = truncate_line(line);
    EXPECT_TRUE(t.was_truncated);
    EXPECT_EQ(t.text, str(500, 'x') + "... [truncated]");
}

// ===========================================================================
// encode
// ===========================================================================

TEST(TruncationEncode, NotTruncatedHasNullTruncatedBy) {
    TruncationResult r;
    r.content = "a";
    r.total_lines = 1;
    r.total_bytes = 1;
    r.output_lines = 1;
    r.output_bytes = 1;
    EXPECT_EQ(j::to_json(encode(r)),
              R"({"content":"a","truncated":false,"truncatedBy":null,"totalLines":1,"totalBytes":1,)"
              R"("outputLines":1,"outputBytes":1,"lastLinePartial":false,"firstLineExceedsLimit":false,)"
              R"("maxLines":2000,"maxBytes":51200})");
}

TEST(TruncationEncode, TruncatedByLinesAndBytes) {
    TruncationResult r;
    r.truncated = true;
    r.truncated_by = TruncatedBy::lines;
    const j::Value* by = encode(r).find("truncatedBy");
    ASSERT_NE(by, nullptr);
    EXPECT_EQ(*by, j::Value("lines"));

    r.truncated_by = TruncatedBy::bytes;
    r.first_line_exceeds_limit = true;
    j::Value v = encode(r);
    ASSERT_NE(v.find("truncatedBy"), nullptr);
    EXPECT_EQ(*v.find("truncatedBy"), j::Value("bytes"));
    ASSERT_NE(v.find("firstLineExceedsLimit"), nullptr);
    EXPECT_EQ(*v.find("firstLineExceedsLimit"), j::Value(true));
}
