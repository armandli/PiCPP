// TODO(M5): every test here fails until the stubs in util/paths.cpp are
// implemented.  Expected values follow Pi v1.5.0's
// coding-agent/src/core/tools/path-utils.ts and coding-agent/src/utils/paths.ts.

#include <util/paths.h>

#include <fstream>
#include <random>
#include <string>

#include <gtest/gtest.h>

#include <util/aliases.h>

using namespace pi::util;

namespace {
constexpr strv HOME = "/home/tester";

// A fresh directory under the system temp dir, removed on destruction.
struct TempDir {
    sf::path path;
    TempDir() {
        s::random_device rd;
        path = sf::temp_directory_path() / ("picpp_paths_test_" + s::to_string(rd()) + s::to_string(rd()));
        sf::create_directories(path);
    }
    ~TempDir() {
        s::error_code ec;
        sf::remove_all(path, ec);
    }
    str touch(strv name) const {
        sf::path p = path / sf::path(s::u8string(name.begin(), name.end()));
        s::ofstream(p) << "x";
        return p.string();
    }
    str str_path() const { return path.string(); }
};
}  // namespace

// ===========================================================================
// expand_path
// ===========================================================================

TEST(ExpandPath, PlainPathUnchanged) {
    EXPECT_EQ(expand_path("src/main.cpp", HOME), "src/main.cpp");
    EXPECT_EQ(expand_path("/abs/x", HOME), "/abs/x");
}

TEST(ExpandPath, TildeAloneIsHome) {
    EXPECT_EQ(expand_path("~", HOME), "/home/tester");
}

TEST(ExpandPath, TildeSlashJoinsHome) {
    EXPECT_EQ(expand_path("~/notes/a.md", HOME), "/home/tester/notes/a.md");
}

TEST(ExpandPath, TildeUserIsLeftAlone) {
    EXPECT_EQ(expand_path("~bob/x", HOME), "~bob/x");
}

TEST(ExpandPath, TildeInsideIsLeftAlone) {
    EXPECT_EQ(expand_path("a/~/b", HOME), "a/~/b");
}

TEST(ExpandPath, StripsOneLeadingAt) {
    EXPECT_EQ(expand_path("@src/main.cpp", HOME), "src/main.cpp");
    EXPECT_EQ(expand_path("@@x", HOME), "@x");
    EXPECT_EQ(expand_path("a@b", HOME), "a@b");
}

TEST(ExpandPath, AtThenTilde) {
    EXPECT_EQ(expand_path("@~/x", HOME), "/home/tester/x");
}

TEST(ExpandPath, UnicodeSpacesBecomeAsciiSpaces) {
    // U+00A0, U+2002, U+200A, U+202F, U+205F, U+3000
    EXPECT_EQ(expand_path("a b c d e f　g", HOME), "a b c d e f g");
}

TEST(ExpandPath, OtherUnicodeUntouched) {
    // U+200B (zero width space) is not in Pi's list.
    EXPECT_EQ(expand_path("a​b", HOME), "a​b");
    EXPECT_EQ(expand_path("café", HOME), "café");
}

TEST(ExpandPath, UnicodeSpaceBeforeAtIsNormalizedFirst) {
    // Spaces are normalized before the '@' check; a leading space is kept.
    EXPECT_EQ(expand_path(" @x", HOME), " @x");
}

TEST(ExpandPath, FileUrlBecomesPath) {
    EXPECT_EQ(expand_path("file:///tmp/a.txt", HOME), "/tmp/a.txt");
}

TEST(ExpandPath, FileUrlIsPercentDecoded) {
    EXPECT_EQ(expand_path("file:///tmp/my%20file.txt", HOME), "/tmp/my file.txt");
}

// ===========================================================================
// resolve_to_cwd
// ===========================================================================

TEST(ResolveToCwd, RelativeJoinsCwd) {
    EXPECT_EQ(resolve_to_cwd("src/main.cpp", "/work/proj", HOME), "/work/proj/src/main.cpp");
}

TEST(ResolveToCwd, AbsoluteIgnoresCwd) {
    EXPECT_EQ(resolve_to_cwd("/etc/hosts", "/work/proj", HOME), "/etc/hosts");
}

TEST(ResolveToCwd, DotAndDotDotCollapse) {
    EXPECT_EQ(resolve_to_cwd("./a/../b/./c", "/work/proj", HOME), "/work/proj/b/c");
    EXPECT_EQ(resolve_to_cwd("../x", "/work/proj", HOME), "/work/x");
    EXPECT_EQ(resolve_to_cwd("/a/b/../c", "/work", HOME), "/a/c");
}

TEST(ResolveToCwd, NoTrailingSlash) {
    EXPECT_EQ(resolve_to_cwd("src/", "/work/proj", HOME), "/work/proj/src");
    EXPECT_EQ(resolve_to_cwd(".", "/work/proj/", HOME), "/work/proj");
}

TEST(ResolveToCwd, DotDotPastRootStaysAtRoot) {
    EXPECT_EQ(resolve_to_cwd("../../../x", "/a", HOME), "/x");
}

TEST(ResolveToCwd, TildeAndAtExpandFirst) {
    EXPECT_EQ(resolve_to_cwd("~/x", "/work", HOME), "/home/tester/x");
    EXPECT_EQ(resolve_to_cwd("@src/a", "/work", HOME), "/work/src/a");
}

TEST(ResolveToCwd, DoubleSlashesCollapse) {
    EXPECT_EQ(resolve_to_cwd("a//b", "/work", HOME), "/work/a/b");
}

// ===========================================================================
// resolve_read_path
// ===========================================================================

TEST(ResolveReadPath, ExistingFileIsResolvedPath) {
    TempDir dir;
    str file = dir.touch("plain.txt");
    EXPECT_EQ(resolve_read_path("plain.txt", dir.str_path(), HOME), file);
}

TEST(ResolveReadPath, MissingFileIsPlainResolvedPath) {
    TempDir dir;
    EXPECT_EQ(resolve_read_path("nope.txt", dir.str_path(), HOME), dir.str_path() + "/nope.txt");
}

TEST(ResolveReadPath, MacScreenshotNarrowNoBreakSpaceBeforePM) {
    TempDir dir;
    str file = dir.touch("Screenshot 2026-01-01 at 10.00.00 PM.png");
    EXPECT_EQ(resolve_read_path("Screenshot 2026-01-01 at 10.00.00 PM.png", dir.str_path(), HOME), file);
}

TEST(ResolveReadPath, MacScreenshotAmIsCaseInsensitive) {
    TempDir dir;
    str file = dir.touch("Shot 9.00.00 am.png");
    EXPECT_EQ(resolve_read_path("Shot 9.00.00 am.png", dir.str_path(), HOME), file);
}

TEST(ResolveReadPath, CurlyQuoteVariant) {
    TempDir dir;
    str file = dir.touch("Capture d’ecran.png");
    EXPECT_EQ(resolve_read_path("Capture d'ecran.png", dir.str_path(), HOME), file);
}

TEST(ResolveReadPath, ExactMatchWinsOverVariants) {
    TempDir dir;
    str straight = dir.touch("it's.txt");
    dir.touch("it’s.txt");
    EXPECT_EQ(resolve_read_path("it's.txt", dir.str_path(), HOME), straight);
}

TEST(ResolveReadPath, AbsolutePathWithVariant) {
    TempDir dir;
    str file = dir.touch("a’b.txt");
    EXPECT_EQ(resolve_read_path(dir.str_path() + "/a'b.txt", "/unused", HOME), file);
}

// ===========================================================================
// home_dir
// ===========================================================================

TEST(HomeDir, IsNonEmptyAbsolute) {
    str home = home_dir();
    ASSERT_FALSE(home.empty());
    EXPECT_EQ(home.front(), '/');
}
