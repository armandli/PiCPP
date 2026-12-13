#include <agent/tool.h>

#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <util/aliases.h>

// TODO(M5): every test here fails until the stubs in agent/tool.cpp are
// implemented.  Expected values follow Pi v1.5.0's agent/src/agent-loop.ts
// (createErrorToolResult) and toToolDeclaration in pi-ai.

using namespace pi::agent;
namespace ai = pi::ai;
namespace j = pi::json;

namespace {
j::Value parse_or_die(strv text) {
    auto v = j::parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON: " << text;
    return v ? *v : j::Value{};
}
}  // namespace

TEST(ToLlmTool, CopiesNameDescriptionAndParameters) {
    AgentTool t;
    t.name = "read";
    t.label = "Read file";
    t.description = "Read a file";
    t.parameters = parse_or_die(R"({"type":"object","properties":{"path":{"type":"string"}}})");
    t.execute = [](strv, const j::Value&, pi::util::CancelToken, const ToolUpdateFn&) { return ToolResult{}; };
    EXPECT_EQ(to_llm_tool(t), (ai::Tool{"read", "Read a file", t.parameters}));
}

TEST(ToLlmTool, LabelIsNotPartOfTheDeclaration) {
    AgentTool a;
    a.name = "ls";
    a.label = "one";
    AgentTool b = a;
    b.label = "two";
    EXPECT_EQ(to_llm_tool(a), to_llm_tool(b));
    EXPECT_EQ(to_llm_tool(a).name, "ls");
}

TEST(ErrorToolResult, TextContentEmptyObjectDetailsAndIsError) {
    ToolResult r = error_tool_result("Tool nope not found");
    EXPECT_EQ(r.content, (vec<ai::UserContent>{ai::TextContent{"Tool nope not found"}}));
    EXPECT_TRUE(r.details.is_object()) << "Pi's createErrorToolResult uses details: {}";
    EXPECT_TRUE(r.details.empty());
    EXPECT_TRUE(r.is_error);
}

TEST(TextToolResult, TextAndDetails) {
    j::Value details = parse_or_die(R"({"lines":3})");
    ToolResult r = text_tool_result("hello", details);
    EXPECT_EQ(r, (ToolResult{{ai::TextContent{"hello"}}, details, false}));
}

TEST(TextToolResult, DefaultDetailsAreNull) {
    ToolResult r = text_tool_result("x");
    EXPECT_EQ(r.content, (vec<ai::UserContent>{ai::TextContent{"x"}}));
    EXPECT_TRUE(r.details.is_null());
    EXPECT_FALSE(r.is_error);
}
