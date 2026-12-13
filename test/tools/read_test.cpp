#include <tools/read.h>

#include <exception>
#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <json/write.h>
#include <tools/temp_dir.h>
#include <util/aliases.h>
#include <util/cancel.h>

// TODO(M5): every test here fails until the stubs in tools/read.cpp are
// implemented.  Expected values follow Pi v1.5.0's
// coding-agent/src/core/tools/read.ts.

using namespace pi::tools;
using namespace pi::tools::test;
using pi::util::CancelToken;
namespace agent = pi::agent;
namespace j = pi::json;

namespace {
// "L1\nL2\n...\nLn" (no trailing newline).
str numbered_lines(int n) {
    str out;
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += '\n';
        out += "L" + s::to_string(i);
    }
    return out;
}

// read_file and unwrap: the result's text, or "ERROR: <message>".
str read_text(const ReadArgs& args, strv cwd, CancelToken cancel = {}) {
    s::expected<agent::ToolResult, str> r = read_file(args, cwd, cancel);
    if (not r) return "ERROR: " + r.error();
    return result_text(*r);
}

ReadArgs args(str path, opt<int64_t> offset = s::nullopt, opt<int64_t> limit = s::nullopt) {
    return ReadArgs{s::move(path), offset, limit};
}
}  // namespace

// ===========================================================================
// Schema / description / arguments
// ===========================================================================

TEST(ReadTool, SchemaIsPis) {
    EXPECT_EQ(j::to_json(read_tool_schema()),
              R"j({"type":"object","properties":{)j"
              R"j("path":{"type":"string","description":"Path to the file to read (relative or absolute)"},)j"
              R"j("offset":{"type":"number","description":"Line number to start reading from (1-indexed)"},)j"
              R"j("limit":{"type":"number","description":"Maximum number of lines to read"}},)j"
              R"j("required":["path"]})j");
}

TEST(ReadTool, DescriptionIsPis) {
    EXPECT_EQ(read_tool_description(),
              "Read the contents of a file. Supports text files and images (jpg, png, gif, webp, bmp). "
              "Images are sent as attachments. For text files, output is truncated to 2000 lines or 50KB "
              "(whichever is hit first). Use offset/limit for large files. When you need the full file, "
              "continue with offset until complete.");
}

TEST(ReadTool, ParseArgsPathOnly) {
    EXPECT_EQ(parse_read_args(*j::parse(R"({"path":"a.txt"})")), args("a.txt"));
}

TEST(ReadTool, ParseArgsIntAndDoubleNumbers) {
    EXPECT_EQ(parse_read_args(*j::parse(R"({"path":"a.txt","offset":3,"limit":10})")), args("a.txt", 3, 10));
    EXPECT_EQ(parse_read_args(*j::parse(R"({"path":"a.txt","offset":3.0,"limit":2.9})")), args("a.txt", 3, 2));
}

TEST(ReadTool, MakeReadToolFields) {
    TempDir d;
    agent::AgentTool tool = make_read_tool(d.str_path());
    EXPECT_EQ(tool.name, "read");
    EXPECT_EQ(tool.label, "read");
    EXPECT_EQ(tool.description, read_tool_description());
    EXPECT_EQ(tool.parameters, read_tool_schema());
    EXPECT_TRUE(static_cast<bool>(tool.execute));
}

TEST(ReadTool, ExecuteReadsTheFile) {
    TempDir d;
    d.write("a.txt", "hello\nworld");
    agent::AgentTool tool = make_read_tool(d.str_path());
    ASSERT_TRUE(static_cast<bool>(tool.execute));
    agent::ToolResult r = tool.execute("call_1", *j::parse(R"({"path":"a.txt"})"), CancelToken{}, {});
    EXPECT_EQ(result_text(r), "hello\nworld");
    EXPECT_FALSE(r.is_error);
}

TEST(ReadTool, ExecuteThrowsOnError) {
    TempDir d;
    agent::AgentTool tool = make_read_tool(d.str_path());
    ASSERT_TRUE(static_cast<bool>(tool.execute));
    try {
        tool.execute("call_1", *j::parse(R"({"path":"missing.txt"})"), CancelToken{}, {});
        ADD_FAILURE() << "expected an exception";
    } catch (const s::exception& e) {
        EXPECT_NE(str(e.what()).find("ENOENT"), str::npos) << e.what();
    }
}

// ===========================================================================
// read_file
// ===========================================================================

TEST(ReadFile, WholeFile) {
    TempDir d;
    d.write("a.txt", "a\nb\nc\n");
    s::expected<agent::ToolResult, str> r = read_file(args("a.txt"), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(result_text(*r), "a\nb\nc\n");
    EXPECT_FALSE(r->is_error);
    EXPECT_TRUE(r->details.is_null());
}

TEST(ReadFile, EmptyFile) {
    TempDir d;
    d.write("e.txt", "");
    EXPECT_EQ(read_text(args("e.txt"), d.str_path()), "");
}

TEST(ReadFile, AbsolutePath) {
    TempDir d;
    str p = d.write("a.txt", "abs");
    EXPECT_EQ(read_text(args(p), "/nonexistent-cwd"), "abs");
}

TEST(ReadFile, RelativePathResolvesAgainstCwd) {
    TempDir d;
    d.write("src/main.cpp", "int main() {}");
    EXPECT_EQ(read_text(args("src/main.cpp"), d.str_path()), "int main() {}");
}

TEST(ReadFile, AtPrefixIsStripped) {
    TempDir d;
    d.write("a.txt", "at");
    EXPECT_EQ(read_text(args("@a.txt"), d.str_path()), "at");
}

TEST(ReadFile, Offset) {
    TempDir d;
    d.write("a.txt", "1\n2\n3\n4\n5");
    EXPECT_EQ(read_text(args("a.txt", 3), d.str_path()), "3\n4\n5");
    EXPECT_EQ(read_text(args("a.txt", 5), d.str_path()), "5");
}

TEST(ReadFile, OffsetZeroOrNegativeStartsAtTheTop) {
    TempDir d;
    d.write("a.txt", "1\n2");
    EXPECT_EQ(read_text(args("a.txt", 0), d.str_path()), "1\n2");
    EXPECT_EQ(read_text(args("a.txt", -4), d.str_path()), "1\n2");
}

TEST(ReadFile, LimitWithMoreLinesNotice) {
    TempDir d;
    d.write("a.txt", "1\n2\n3\n4\n5");
    EXPECT_EQ(read_text(args("a.txt", s::nullopt, 2), d.str_path()),
              "1\n2\n\n[3 more lines in file. Use offset=3 to continue.]");
    EXPECT_EQ(read_text(args("a.txt", 2, 2), d.str_path()),
              "2\n3\n\n[2 more lines in file. Use offset=4 to continue.]");
}

TEST(ReadFile, LimitReachingTheEndHasNoNotice) {
    TempDir d;
    d.write("a.txt", "1\n2\n3\n4\n5");
    EXPECT_EQ(read_text(args("a.txt", 4, 10), d.str_path()), "4\n5");
    EXPECT_EQ(read_text(args("a.txt", 4, 2), d.str_path()), "4\n5");
}

TEST(ReadFile, LineLimitNotice) {
    TempDir d;
    d.write("big.txt", numbered_lines(2500));
    s::expected<agent::ToolResult, str> r = read_file(args("big.txt"), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(result_text(*r),
              numbered_lines(2000) + "\n\n[Showing lines 1-2000 of 2500. Use offset=2001 to continue.]");
    ASSERT_TRUE(r->details.is_object());
    const j::Value* t = r->details.find("truncation");
    ASSERT_NE(t, nullptr);
    ASSERT_NE(t->find("truncatedBy"), nullptr);
    EXPECT_EQ(*t->find("truncatedBy"), j::Value("lines"));
    ASSERT_NE(t->find("outputLines"), nullptr);
    EXPECT_EQ(*t->find("outputLines"), j::Value(2000));
}

TEST(ReadFile, LineLimitNoticeWithOffset) {
    TempDir d;
    d.write("big.txt", numbered_lines(2500));
    str text = read_text(args("big.txt", 101), d.str_path());
    EXPECT_TRUE(text.starts_with("L101\n")) << text.substr(0, 20);
    EXPECT_TRUE(text.ends_with("L2100\n\n[Showing lines 101-2100 of 2500. Use offset=2101 to continue.]"))
        << text.substr(text.size() > 80 ? text.size() - 80 : 0);
}

TEST(ReadFile, ByteLimitNotice) {
    // 100 lines of 1000 bytes: 1000 + 50 * 1001 = 51050 <= 51200, a 52nd line won't fit.
    TempDir d;
    str line(1000, 'x');
    str content;
    for (int i = 0; i < 100; ++i) {
        if (i > 0) content += '\n';
        content += line;
    }
    d.write("wide.txt", content);
    str expected;
    for (int i = 0; i < 51; ++i) {
        if (i > 0) expected += '\n';
        expected += line;
    }
    expected += "\n\n[Showing lines 1-51 of 100 (50.0KB limit). Use offset=52 to continue.]";
    s::expected<agent::ToolResult, str> r = read_file(args("wide.txt"), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(result_text(*r), expected);
    ASSERT_TRUE(r->details.is_object());
    const j::Value* t = r->details.find("truncation");
    ASSERT_NE(t, nullptr);
    ASSERT_NE(t->find("truncatedBy"), nullptr);
    EXPECT_EQ(*t->find("truncatedBy"), j::Value("bytes"));
}

TEST(ReadFile, FirstLineTooLong) {
    TempDir d;
    d.write("big.txt", str(60000, 'x') + "\nshort");
    s::expected<agent::ToolResult, str> r = read_file(args("big.txt"), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(result_text(*r),
              "[Line 1 is 58.6KB, exceeds 50.0KB limit. Use bash: sed -n '1p' big.txt | head -c 51200]");
    ASSERT_TRUE(r->details.is_object());
    const j::Value* t = r->details.find("truncation");
    ASSERT_NE(t, nullptr);
    ASSERT_NE(t->find("firstLineExceedsLimit"), nullptr);
    EXPECT_EQ(*t->find("firstLineExceedsLimit"), j::Value(true));
}

TEST(ReadFile, FirstLineTooLongUsesTheGivenPathAndLineNumber) {
    TempDir d;
    d.write("big.txt", "short\n" + str(2048 * 30, 'y'));
    EXPECT_EQ(read_text(args("@big.txt", 2), d.str_path()),
              "[Line 2 is 60.0KB, exceeds 50.0KB limit. Use bash: sed -n '2p' @big.txt | head -c 51200]");
}

TEST(ReadFile, OffsetBeyondEndOfFile) {
    TempDir d;
    d.write("a.txt", "a\nb");
    EXPECT_EQ(read_text(args("a.txt", 3), d.str_path()), "ERROR: Offset 3 is beyond end of file (2 lines total)");
    EXPECT_EQ(read_text(args("a.txt", 50), d.str_path()), "ERROR: Offset 50 is beyond end of file (2 lines total)");
}

TEST(ReadFile, TrailingNewlineCountsAsALine) {
    TempDir d;
    d.write("a.txt", "a\nb\n");
    // 3 lines: "a", "b", "".  Offset 3 is the empty last line.
    EXPECT_EQ(read_text(args("a.txt", 3), d.str_path()), "");
    EXPECT_EQ(read_text(args("a.txt", 4), d.str_path()), "ERROR: Offset 4 is beyond end of file (3 lines total)");
}

TEST(ReadFile, MissingFileIsEnoentWithTheResolvedPath) {
    TempDir d;
    EXPECT_EQ(read_text(args("nope.txt"), d.str_path()),
              "ERROR: ENOENT: no such file or directory, access '" + d.sub("nope.txt") + "'");
}

TEST(ReadFile, InvalidUtf8IsReplaced) {
    TempDir d;
    d.write("bin.txt", "a\xff" "b");
    EXPECT_EQ(read_text(args("bin.txt"), d.str_path()), "a\xEF\xBF\xBD" "b");
}

TEST(ReadFile, CancelledIsOperationAborted) {
    TempDir d;
    d.write("a.txt", "x");
    CancelToken cancel;
    cancel.cancel();
    EXPECT_EQ(read_text(args("a.txt"), d.str_path(), cancel), "ERROR: Operation aborted");
}
