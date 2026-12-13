#ifndef TEST_TOOLS_TEMP_DIR_H
#define TEST_TOOLS_TEMP_DIR_H

// A fresh directory per test under the system temp dir, removed on
// destruction, plus helpers to fill it.  Shared by the tools tests.

#include <fstream>
#include <random>
#include <string>
#include <variant>

#include <agent/tool.h>
#include <ai/types.h>
#include <util/aliases.h>

namespace pi::tools::test {

struct TempDir {
    sf::path path;

    TempDir() {
        s::random_device rd;
        path = sf::temp_directory_path() / ("picpp_tools_test_" + s::to_string(rd()) + s::to_string(rd()));
        sf::create_directories(path);
    }
    ~TempDir() {
        s::error_code ec;
        sf::remove_all(path, ec);
    }
    TempDir(const TempDir&)            = delete;
    TempDir& operator=(const TempDir&) = delete;

    // Writes `content` (bytes as given) to `name` (relative), creating parent dirs.
    str write(strv name, strv content) const {
        sf::path p = path / sf::path(str(name));
        sf::create_directories(p.parent_path());
        s::ofstream(p, s::ios::binary) << content;
        return p.string();
    }
    str mkdir(strv name) const {
        sf::path p = path / sf::path(str(name));
        sf::create_directories(p);
        return p.string();
    }
    str str_path() const { return path.string(); }
    str sub(strv name) const { return (path / sf::path(str(name))).string(); }
};

// The text blocks of a tool result, concatenated.
inline str result_text(const agent::ToolResult& r) {
    str out;
    for (const ai::UserContent& c : r.content)
        if (const ai::TextContent* t = s::get_if<ai::TextContent>(&c)) out += t->text;
    return out;
}

}  // namespace pi::tools::test

#endif  // TEST_TOOLS_TEMP_DIR_H
