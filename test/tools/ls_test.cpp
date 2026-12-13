#include <tools/ls.h>

#include <exception>
#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <json/write.h>
#include <tools/temp_dir.h>
#include <util/aliases.h>
#include <util/cancel.h>

// TODO(M5): every test here fails until the stubs in tools/ls.cpp are
// implemented.  Expected values follow Pi v1.5.0's
// coding-agent/src/core/tools/ls.ts.

using namespace pi::tools;
using namespace pi::tools::test;
using pi::util::CancelToken;
namespace agent = pi::agent;
namespace j = pi::json;

namespace {
// list_directory and unwrap: the result's text, or "ERROR: <message>".
str ls_text(const LsArgs& args, strv cwd, CancelToken cancel = {}) {
    s::expected<agent::ToolResult, str> r = list_directory(args, cwd, cancel);
    if (not r) return "ERROR: " + r.error();
    return result_text(*r);
}

LsArgs args(opt<str> path = s::nullopt, opt<int64_t> limit = s::nullopt) {
    return LsArgs{s::move(path), limit};
}
}  // namespace

// ===========================================================================
// Schema / description / arguments
// ===========================================================================

TEST(LsTool, SchemaIsPis) {
    EXPECT_EQ(j::to_json(ls_tool_schema()),
              R"j({"type":"object","properties":{)j"
              R"j("path":{"type":"string","description":"Directory to list (default: current directory)"},)j"
              R"j("limit":{"type":"number","description":"Maximum number of entries to return (default: 500)"}}})j");
}

TEST(LsTool, DescriptionIsPis) {
    EXPECT_EQ(ls_tool_description(),
              "List directory contents. Returns entries sorted alphabetically, with '/' suffix for directories. "
              "Includes dotfiles. Output is truncated to 500 entries or 50KB (whichever is hit first).");
}

TEST(LsTool, ParseArgs) {
    EXPECT_EQ(parse_ls_args(*j::parse("{}")), args());
    EXPECT_EQ(parse_ls_args(*j::parse(R"({"path":"src","limit":20})")), args("src", 20));
    EXPECT_EQ(parse_ls_args(*j::parse(R"({"limit":7.0})")), args(s::nullopt, 7));
}

TEST(LsTool, MakeLsToolFields) {
    TempDir d;
    agent::AgentTool tool = make_ls_tool(d.str_path());
    EXPECT_EQ(tool.name, "ls");
    EXPECT_EQ(tool.label, "ls");
    EXPECT_EQ(tool.description, ls_tool_description());
    EXPECT_EQ(tool.parameters, ls_tool_schema());
    EXPECT_TRUE(static_cast<bool>(tool.execute));
}

TEST(LsTool, ExecuteListsCwd) {
    TempDir d;
    d.write("a.txt", "");
    agent::AgentTool tool = make_ls_tool(d.str_path());
    ASSERT_TRUE(static_cast<bool>(tool.execute));
    agent::ToolResult r = tool.execute("call_1", j::object_value(), CancelToken{}, {});
    EXPECT_EQ(result_text(r), "a.txt");
}

TEST(LsTool, ExecuteThrowsOnError) {
    TempDir d;
    agent::AgentTool tool = make_ls_tool(d.str_path());
    ASSERT_TRUE(static_cast<bool>(tool.execute));
    try {
        tool.execute("call_1", *j::parse(R"({"path":"missing"})"), CancelToken{}, {});
        ADD_FAILURE() << "expected an exception";
    } catch (const s::exception& e) {
        EXPECT_NE(str(e.what()).find("Path not found"), str::npos) << e.what();
    }
}

// ===========================================================================
// list_directory
// ===========================================================================

TEST(ListDirectory, SortedCaseInsensitivelyWithDirSuffix) {
    TempDir d;
    d.write("b.txt", "");
    d.write("A.txt", "");
    d.write("c.txt", "");
    d.mkdir("Bdir");
    d.mkdir("adir");
    // Lowercased: "a.txt" < "adir" ('.' sorts before letters), "b.txt" < "bdir".
    EXPECT_EQ(ls_text(args(), d.str_path()), "A.txt\nadir/\nb.txt\nBdir/\nc.txt");
}

TEST(ListDirectory, DotfilesIncluded) {
    TempDir d;
    d.write(".hidden", "");
    d.mkdir(".git");
    d.write("z", "");
    EXPECT_EQ(ls_text(args(), d.str_path()), ".git/\n.hidden\nz");
}

TEST(ListDirectory, SymlinkToDirectoryGetsSlash) {
    TempDir d;
    d.mkdir("real");
    d.write("file", "");
    sf::create_directory_symlink(d.path / "real", d.path / "link");
    sf::create_symlink(d.path / "file", d.path / "flink");
    EXPECT_EQ(ls_text(args(), d.str_path()), "file\nflink\nlink/\nreal/");
}

TEST(ListDirectory, DanglingSymlinkIsSkipped) {
    TempDir d;
    d.write("a", "");
    sf::create_symlink(d.path / "gone", d.path / "broken");
    EXPECT_EQ(ls_text(args(), d.str_path()), "a");
}

TEST(ListDirectory, EmptyDirectory) {
    TempDir d;
    s::expected<agent::ToolResult, str> r = list_directory(args(), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(result_text(*r), "(empty directory)");
    EXPECT_TRUE(r->details.is_null());
}

TEST(ListDirectory, RelativePathResolvesAgainstCwd) {
    TempDir d;
    d.write("src/main.cpp", "");
    d.mkdir("src/util");
    EXPECT_EQ(ls_text(args("src"), d.str_path()), "main.cpp\nutil/");
    EXPECT_EQ(ls_text(args("@src"), d.str_path()), "main.cpp\nutil/");
}

TEST(ListDirectory, AbsolutePath) {
    TempDir d;
    d.write("x", "");
    EXPECT_EQ(ls_text(args(d.str_path()), "/nonexistent-cwd"), "x");
}

TEST(ListDirectory, NoDetailsWithoutNotices) {
    TempDir d;
    d.write("x", "");
    s::expected<agent::ToolResult, str> r = list_directory(args(), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_TRUE(r->details.is_null());
    EXPECT_FALSE(r->is_error);
}

TEST(ListDirectory, EntryLimitNotice) {
    TempDir d;
    for (strv n : {"a", "b", "c", "d", "e"}) d.write(n, "");
    s::expected<agent::ToolResult, str> r = list_directory(args(s::nullopt, 3), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_EQ(result_text(*r), "a\nb\nc\n\n[3 entries limit reached. Use limit=6 for more]");
    ASSERT_TRUE(r->details.is_object());
    ASSERT_NE(r->details.find("entryLimitReached"), nullptr);
    EXPECT_EQ(*r->details.find("entryLimitReached"), j::Value(3));
    EXPECT_EQ(r->details.find("truncation"), nullptr);
}

TEST(ListDirectory, ExactlyLimitEntriesHasNoNotice) {
    TempDir d;
    for (strv n : {"a", "b", "c"}) d.write(n, "");
    EXPECT_EQ(ls_text(args(s::nullopt, 3), d.str_path()), "a\nb\nc");
}

TEST(ListDirectory, DefaultLimitIs500) {
    TempDir d;
    for (int i = 0; i < 501; ++i) {
        char name[16];
        s::snprintf(name, sizeof name, "f%04d", i);
        d.write(name, "");
    }
    str text = ls_text(args(), d.str_path());
    EXPECT_TRUE(text.ends_with("f0499\n\n[500 entries limit reached. Use limit=1000 for more]"))
        << text.substr(text.size() > 80 ? text.size() - 80 : 0);
}

namespace {
// 300 entries of 200-byte names: 300 * 201 - 1 bytes > 50 KB.
void make_long_names(const TempDir& d, int count) {
    for (int i = 0; i < count; ++i) {
        char prefix[16];
        s::snprintf(prefix, sizeof prefix, "%04d", i);
        d.write(str(prefix) + str(196, 'n'), "");
    }
}
}  // namespace

TEST(ListDirectory, ByteLimitNotice) {
    TempDir d;
    make_long_names(d, 300);
    s::expected<agent::ToolResult, str> r = list_directory(args(), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    str text = result_text(*r);
    // 254 names fit: 200 + 253 * 201 = 51053 <= 51200.
    str expected_last = "0253" + str(196, 'n') + "\n\n[50.0KB limit reached]";
    EXPECT_TRUE(text.ends_with(expected_last)) << text.substr(text.size() > 80 ? text.size() - 80 : 0);
    ASSERT_TRUE(r->details.is_object());
    const j::Value* t = r->details.find("truncation");
    ASSERT_NE(t, nullptr);
    ASSERT_NE(t->find("truncatedBy"), nullptr);
    EXPECT_EQ(*t->find("truncatedBy"), j::Value("bytes"));
    EXPECT_EQ(r->details.find("entryLimitReached"), nullptr);
}

TEST(ListDirectory, BothNoticesJoined) {
    TempDir d;
    make_long_names(d, 300);
    s::expected<agent::ToolResult, str> r = list_directory(args(s::nullopt, 290), d.str_path(), {});
    ASSERT_TRUE(r.has_value()) << r.error();
    EXPECT_TRUE(result_text(*r).ends_with(
        "\n\n[290 entries limit reached. Use limit=580 for more. 50.0KB limit reached]"));
    ASSERT_TRUE(r->details.is_object());
    EXPECT_NE(r->details.find("entryLimitReached"), nullptr);
    EXPECT_NE(r->details.find("truncation"), nullptr);
}

TEST(ListDirectory, PathNotFound) {
    TempDir d;
    EXPECT_EQ(ls_text(args("missing"), d.str_path()), "ERROR: Path not found: " + d.sub("missing"));
}

TEST(ListDirectory, NotADirectory) {
    TempDir d;
    d.write("file.txt", "");
    EXPECT_EQ(ls_text(args("file.txt"), d.str_path()), "ERROR: Not a directory: " + d.sub("file.txt"));
}

TEST(ListDirectory, CancelledIsOperationAborted) {
    TempDir d;
    CancelToken cancel;
    cancel.cancel();
    EXPECT_EQ(ls_text(args(), d.str_path(), cancel), "ERROR: Operation aborted");
}
