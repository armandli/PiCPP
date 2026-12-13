#include <modes/repl_mode.h>

#include <sstream>
#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

#include <agent/tool.h>
#include <agent/tool_registry.h>
#include <ai/providers/faux.h>
#include <json/parse.h>
#include <util/aliases.h>
#include <util/cancel.h>
#include <util/subscription.h>

using namespace pi::modes;
namespace ai = pi::ai;
using pi::ai::providers::FauxProvider;
using pi::ai::providers::FauxResponse;
using pi::ai::providers::FauxText;
using pi::ai::providers::FauxThinking;
using pi::util::CancelToken;

namespace {
struct ReplRun {
    int code = -1;
    str out;
    str err;
};

ReplRun repl(
    FauxProvider& provider,
    strv input,
    const ReplOptions& options = {},
    strv system_prompt = "",
    CancelToken cancel = {}
){
    s::istringstream in{str(input)};
    s::ostringstream out, err;
    ReplRun r;
    ai::Model model = provider.models()[0];
    r.code = run_repl_mode(provider, model, system_prompt, {}, options, in, out, err, cancel);
    r.out = out.str();
    r.err = err.str();
    return r;
}

// Text of a user / assistant message in a recorded Context.
str user_text(const ai::Message& m) {
    const ai::UserMessage* u = s::get_if<ai::UserMessage>(&m);
    if (u == nullptr or u->content.empty()) return "<not a user text message>";
    const ai::TextContent* t = s::get_if<ai::TextContent>(&u->content[0]);
    return t ? t->text : "<not text>";
}

str assistant_text(const ai::Message& m) {
    const ai::AssistantMessage* a = s::get_if<ai::AssistantMessage>(&m);
    return a ? ai::text_of(*a) : "<not an assistant message>";
}

FauxResponse failing(str error) {
    FauxResponse r;
    r.error = s::move(error);
    return r;
}

ReplOptions quiet() {
    return ReplOptions{.show_thinking = false, .show_usage = false, .prompt = "> "};
}
}  // namespace

// ===========================================================================
// parse_repl_line
// ===========================================================================

TEST(ParseReplLine, Table) {
    struct Case { strv line; ReplLine expected; };
    const Case cases[] = {
        {"",              {ReplLineKind::Empty, ""}},
        {"   \t",         {ReplLineKind::Empty, ""}},
        {"\r",            {ReplLineKind::Empty, ""}},
        {"/quit",         {ReplLineKind::Quit, ""}},
        {"/exit",         {ReplLineKind::Quit, ""}},
        {"  /quit  ",     {ReplLineKind::Quit, ""}},
        {"/clear",        {ReplLineKind::Clear, ""}},
        {"/models",       {ReplLineKind::Models, ""}},
        {"/models all",   {ReplLineKind::Models, ""}},
        {"/foo",          {ReplLineKind::Unknown, "/foo"}},
        {"/foo bar baz",  {ReplLineKind::Unknown, "/foo"}},
        {"hello",         {ReplLineKind::Prompt, "hello"}},
        {"  hi there \r", {ReplLineKind::Prompt, "hi there"}},
        {"what is a/b?",  {ReplLineKind::Prompt, "what is a/b?"}},
    };
    for (const Case& c : cases)
        EXPECT_EQ(parse_repl_line(c.line), c.expected) << "line: \"" << c.line << '"';
}

// ===========================================================================
// format_model_list
// ===========================================================================

TEST(FormatModelList, MarksTheCurrentModel) {
    vec<ai::Model> models(3);
    models[0].id = "a";
    models[1].id = "b";
    models[2].id = "c";
    EXPECT_EQ(format_model_list(models, "b"), "  a\n* b\n  c\n");
}

TEST(FormatModelList, CurrentNotListed) {
    vec<ai::Model> models(1);
    models[0].id = "a";
    EXPECT_EQ(format_model_list(models, "zzz"), "  a\n");
}

TEST(FormatModelList, Empty) {
    EXPECT_EQ(format_model_list({}, "a"), "no models available\n");
}

// ===========================================================================
// run_repl_mode: input handling
// ===========================================================================

TEST(Repl, EofEndsWithZero) {
    FauxProvider p;
    ReplRun r = repl(p, "", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(r.out, "> \n") << "prompt, then a newline at EOF";
    EXPECT_TRUE(p.calls().empty());
}

TEST(Repl, QuitStopsReading) {
    FauxProvider p;
    p.enqueue(FauxResponse::text("never"));
    ReplRun r = repl(p, "/quit\nhello\n", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(r.out, "> ");
    EXPECT_TRUE(p.calls().empty());
}

TEST(Repl, EmptyLinesAreIgnored) {
    FauxProvider p;
    ReplRun r = repl(p, "\n   \n", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(r.out, "> > > \n");
    EXPECT_TRUE(p.calls().empty());
}

TEST(Repl, UnknownCommandIsReported) {
    FauxProvider p;
    ReplRun r = repl(p, "/frobnicate now\n", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.err.find("unknown command: /frobnicate"), str::npos) << r.err;
    EXPECT_TRUE(p.calls().empty()) << "commands never reach the model";
}

TEST(Repl, CustomPrompt) {
    FauxProvider p;
    ReplOptions options = quiet();
    options.prompt = "pi> ";
    EXPECT_EQ(repl(p, "", options).out, "pi> \n");
}

// ===========================================================================
// run_repl_mode: conversation
// ===========================================================================

TEST(Repl, OneTurn) {
    FauxProvider p;
    p.enqueue(FauxResponse::text("Hello!"));
    ReplRun r = repl(p, "hi\n", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(r.out, "> Hello!\n> \n");
    ASSERT_EQ(p.calls().size(), 1u);
    ASSERT_EQ(p.calls()[0].messages.size(), 1u);
    EXPECT_EQ(user_text(p.calls()[0].messages[0]), "hi");
}

TEST(Repl, FollowUpSeesTheHistory) {
    FauxProvider p;
    p.enqueue(FauxResponse::text("Paris."));
    p.enqueue(FauxResponse::text("About 2.1 million."));
    repl(p, "Capital of France?\nHow many people live there?\n", quiet());
    ASSERT_EQ(p.calls().size(), 2u);
    const vec<ai::Message>& m = p.calls()[1].messages;
    ASSERT_EQ(m.size(), 3u);
    EXPECT_EQ(user_text(m[0]), "Capital of France?");
    EXPECT_EQ(assistant_text(m[1]), "Paris.");
    EXPECT_EQ(user_text(m[2]), "How many people live there?");
}

TEST(Repl, SystemPromptIsSentEveryTurn) {
    FauxProvider p;
    p.enqueue(FauxResponse::text("a"));
    p.enqueue(FauxResponse::text("b"));
    repl(p, "one\ntwo\n", quiet(), "be brief");
    ASSERT_EQ(p.calls().size(), 2u);
    EXPECT_EQ(p.calls()[0].system_prompt, "be brief");
    EXPECT_EQ(p.calls()[1].system_prompt, "be brief");
    EXPECT_TRUE(p.calls()[1].tools.empty());
}

TEST(Repl, ClearForgetsTheHistory) {
    FauxProvider p;
    p.enqueue(FauxResponse::text("a"));
    p.enqueue(FauxResponse::text("b"));
    ReplRun r = repl(p, "one\n/clear\ntwo\n", quiet(), "sys");
    ASSERT_EQ(p.calls().size(), 2u);
    ASSERT_EQ(p.calls()[1].messages.size(), 1u);
    EXPECT_EQ(user_text(p.calls()[1].messages[0]), "two");
    EXPECT_EQ(p.calls()[1].system_prompt, "sys") << "/clear keeps the system prompt";
    EXPECT_NE(r.err.find("context cleared"), str::npos) << r.err;
}

TEST(Repl, ModelsListsTheProvidersModels) {
    FauxProvider p;  // one model, id "faux", which is also the current one
    ReplRun r = repl(p, "/models\n", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.out.find("* faux\n"), str::npos) << r.out;
    EXPECT_TRUE(p.calls().empty());
}

// ===========================================================================
// run_repl_mode: failures
// ===========================================================================

TEST(Repl, ErrorIsReportedAndTheReplContinues) {
    FauxProvider p;
    p.enqueue(failing("boom"));
    p.enqueue(FauxResponse::text("ok"));
    ReplRun r = repl(p, "first\nsecond\n", quiet());
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.err.find("error: boom"), str::npos) << r.err;
    EXPECT_NE(r.out.find("ok\n"), str::npos) << r.out;
}

TEST(Repl, FailedTurnIsDroppedFromTheHistory) {
    FauxProvider p;
    p.enqueue(failing("boom"));
    p.enqueue(FauxResponse::text("ok"));
    repl(p, "first\nsecond\n", quiet());
    ASSERT_EQ(p.calls().size(), 2u);
    ASSERT_EQ(p.calls()[1].messages.size(), 1u) << "no unanswered 'first' left behind";
    EXPECT_EQ(user_text(p.calls()[1].messages[0]), "second");
}

TEST(Repl, AbortEndsTheSessionWith130) {
    FauxProvider p;
    p.enqueue(FauxResponse::text("never"));
    p.enqueue(FauxResponse::text("never either"));
    CancelToken cancel;
    cancel.cancel();
    ReplRun r = repl(p, "hi\nagain\n", quiet(), "", cancel);
    EXPECT_EQ(r.code, 130);
    EXPECT_EQ(p.calls().size(), 1u) << "no turn after the abort";
    EXPECT_NE(r.err.find("aborted"), str::npos) << r.err;
}

// ===========================================================================
// run_repl_mode: output streams
// ===========================================================================

TEST(Repl, UsageLineAfterEachAnswer) {
    FauxProvider p;
    FauxResponse a = FauxResponse::text("a");
    a.usage = ai::Usage{.input = 1, .output = 2, .cache_read = 0, .cache_write = 0, .total_tokens = 3, .cost = {}};
    p.enqueue(a);
    p.enqueue(a);
    ReplOptions options = quiet();
    options.show_usage = true;
    ReplRun r = repl(p, "x\ny\n", options);
    const str line = "tokens: 1 in, 2 out, 0 cached, 3 total";
    s::size_t first = r.err.find(line);
    ASSERT_NE(first, str::npos) << r.err;
    EXPECT_NE(r.err.find(line, first + 1), str::npos) << "one usage line per turn: " << r.err;
}

TEST(Repl, ThinkingStaysOffStdout) {
    FauxProvider p;
    p.enqueue(FauxResponse{.steps = {FauxThinking{"secret plan"}, FauxText{"4"}}, .stop_reason = {}, .usage = {}, .error = {}});
    ReplOptions options = quiet();
    options.show_thinking = true;
    ReplRun r = repl(p, "2+2?\n", options);
    EXPECT_EQ(r.out.find("secret plan"), str::npos) << r.out;
    EXPECT_NE(r.err.find("secret plan"), str::npos) << r.err;
}

TEST(Repl, AnswerTextCarriesIntoTheFollowUp) {
    // The assistant message keeps its thinking block (a provider decides what to
    // replay), but its text is what the follow-up sees.
    FauxProvider p;
    p.enqueue(FauxResponse{.steps = {FauxThinking{"plan"}, FauxText{"4"}}, .stop_reason = {}, .usage = {}, .error = {}});
    p.enqueue(FauxResponse::text("8"));
    repl(p, "2+2?\ndouble it\n", quiet());
    ASSERT_EQ(p.calls().size(), 2u);
    ASSERT_EQ(p.calls()[1].messages.size(), 3u);
    EXPECT_EQ(assistant_text(p.calls()[1].messages[1]), "4");
}

// ===========================================================================
// TODO(M5): tools in the REPL.  These fail until format_tool_start /
// format_tool_end and the ReplOptions::tools path of run_repl_mode in
// modes/repl_mode.cpp are implemented (and the agent loop they drive).
// ===========================================================================

namespace {
namespace agent = pi::agent;
namespace j = pi::json;
using pi::ai::providers::FauxToolCall;

agent::ToolResult text_result(str text, bool is_error = false) {
    return agent::ToolResult{{ai::TextContent{s::move(text)}}, {}, is_error};
}

// A "read" tool that answers every call with `answer`, and counts calls.
agent::AgentTool fake_read(str answer, int* calls = nullptr) {
    agent::AgentTool t;
    t.name = "read";
    t.label = "read";
    t.description = "Read a file";
    t.parameters = *j::parse(R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})");
    t.execute = [answer, calls](strv, const j::Value&, CancelToken, const agent::ToolUpdateFn&) {
        if (calls) ++*calls;
        return text_result(answer);
    };
    return t;
}

FauxResponse tool_call(str id, str name, strv args_json) {
    FauxResponse r;
    r.steps = {FauxToolCall{s::move(id), s::move(name), *j::parse(args_json)}};
    return r;
}

ReplOptions quiet_with(const agent::ToolRegistry& tools) {
    ReplOptions o = quiet();
    o.tools = &tools;
    return o;
}
}  // namespace

TEST(FormatToolStart, NameAndCompactArgs) {
    EXPECT_EQ(format_tool_start("read", *j::parse(R"({"path":"src/main.cpp","offset":2})")),
              "→ read {\"path\":\"src/main.cpp\",\"offset\":2}\n");
    EXPECT_EQ(format_tool_start("ls", j::object_value()), "→ ls {}\n");
}

TEST(FormatToolEnd, SingleLine) {
    EXPECT_EQ(format_tool_end("read", text_result("hello")), "← read: hello\n");
}

TEST(FormatToolEnd, MoreLinesAreCounted) {
    EXPECT_EQ(format_tool_end("read", text_result("line1\nline2\nline3")), "← read: line1 (+2 more lines)\n");
}

TEST(FormatToolEnd, TextBlocksJoinWithNewline) {
    agent::ToolResult r{{ai::TextContent{"a"}, ai::TextContent{"b"}}, {}, false};
    EXPECT_EQ(format_tool_end("x", r), "← x: a (+1 more lines)\n");
}

TEST(FormatToolEnd, ErrorVariant) {
    EXPECT_EQ(format_tool_end("read", text_result("boom", true)), "← read error: boom\n");
}

TEST(FormatToolEnd, NoTextIsNoOutput) {
    EXPECT_EQ(format_tool_end("ls", agent::ToolResult{}), "← ls: (no output)\n");
    agent::ToolResult image_only{{ai::ImageContent{"AAAA", "image/png"}}, {}, false};
    EXPECT_EQ(format_tool_end("read", image_only), "← read: (no output)\n");
}

TEST(FormatToolEnd, ImagesAreSkipped) {
    agent::ToolResult r{{ai::ImageContent{"AAAA", "image/png"}, ai::TextContent{"ok"}}, {}, false};
    EXPECT_EQ(format_tool_end("read", r), "← read: ok\n");
}

TEST(FormatToolEnd, LongLineIsCutAt80CodePoints) {
    str line;
    for (int i = 0; i < 100; ++i) line += "é";
    str cut;
    for (int i = 0; i < 80; ++i) cut += "é";
    EXPECT_EQ(format_tool_end("read", text_result(line)), "← read: " + cut + "…\n");
    str exact;
    for (int i = 0; i < 80; ++i) exact += "x";
    EXPECT_EQ(format_tool_end("read", text_result(exact)), "← read: " + exact + "\n");
}

TEST(FormatToolEnd, CutLineStillCountsMoreLines) {
    EXPECT_EQ(format_tool_end("read", text_result(str(90, 'x') + "\nnext")),
              "← read: " + str(80, 'x') + "… (+1 more lines)\n");
}

TEST(ReplWithTools, ToolCallThenAnswer) {
    FauxProvider p;
    agent::ToolRegistry tools;
    int calls = 0;
    pi::util::Subscription sub = tools.add(fake_read("hi there", &calls));
    p.enqueue(tool_call("call_1", "read", R"({"path":"a.txt"})"));
    p.enqueue(FauxResponse::text("It says hi."));
    ReplRun r = repl(p, "what's in a.txt?\n", quiet_with(tools));
    EXPECT_EQ(r.code, 0);
    EXPECT_EQ(calls, 1);
    EXPECT_NE(r.err.find("→ read {\"path\":\"a.txt\"}\n"), str::npos) << r.err;
    EXPECT_NE(r.err.find("← read: hi there\n"), str::npos) << r.err;
    EXPECT_NE(r.out.find("It says hi."), str::npos) << r.out;
    EXPECT_EQ(r.out.find("→"), str::npos) << "tool lines belong on err: " << r.out;
}

TEST(ReplWithTools, SecondRequestCarriesTheToolCallAndResult) {
    FauxProvider p;
    agent::ToolRegistry tools;
    pi::util::Subscription sub = tools.add(fake_read("file text"));
    p.enqueue(tool_call("call_1", "read", R"({"path":"a.txt"})"));
    p.enqueue(FauxResponse::text("done"));
    repl(p, "read a.txt\n", quiet_with(tools));
    ASSERT_EQ(p.calls().size(), 2u);
    const vec<ai::Message>& m = p.calls()[1].messages;
    const ai::AssistantMessage* call_msg = nullptr;
    const ai::ToolResultMessage* result = nullptr;
    for (const ai::Message& msg : m) {
        if (auto* a = s::get_if<ai::AssistantMessage>(&msg)) call_msg = a;
        if (auto* t = s::get_if<ai::ToolResultMessage>(&msg)) result = t;
    }
    ASSERT_NE(call_msg, nullptr);
    ASSERT_EQ(call_msg->content.size(), 1u);
    const ai::ToolCall* tc = s::get_if<ai::ToolCall>(&call_msg->content[0]);
    ASSERT_NE(tc, nullptr);
    EXPECT_EQ(tc->id, "call_1");
    EXPECT_EQ(tc->name, "read");
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->tool_call_id, "call_1");
    EXPECT_EQ(result->tool_name, "read");
    EXPECT_FALSE(result->is_error);
    ASSERT_EQ(result->content.size(), 1u);
    EXPECT_EQ(s::get<ai::TextContent>(result->content[0]).text, "file text");
    ASSERT_FALSE(m.empty());
    EXPECT_TRUE(s::holds_alternative<ai::ToolResultMessage>(m.back())) << "the tool result is the last message";
}

TEST(ReplWithTools, ToolErrorIsShownAndTheLoopContinues) {
    FauxProvider p;
    agent::ToolRegistry tools;
    agent::AgentTool t = fake_read("unused");
    t.execute = [](strv, const j::Value&, CancelToken, const agent::ToolUpdateFn&) -> agent::ToolResult {
        throw s::runtime_error("boom");
    };
    pi::util::Subscription sub = tools.add(t);
    p.enqueue(tool_call("call_1", "read", R"({"path":"a.txt"})"));
    p.enqueue(FauxResponse::text("sorry"));
    ReplRun r = repl(p, "read a.txt\n", quiet_with(tools));
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.err.find("← read error: boom\n"), str::npos) << r.err;
    EXPECT_NE(r.out.find("sorry"), str::npos) << r.out;
}

TEST(ReplWithTools, SystemPromptLeadsTheTranscript) {
    FauxProvider p;
    agent::ToolRegistry tools;
    p.enqueue(FauxResponse::text("a1"));
    repl(p, "q1\n", quiet_with(tools), "be brief");
    ASSERT_EQ(p.calls().size(), 1u);
    const vec<ai::Message>& m = p.calls()[0].messages;
    ASSERT_EQ(m.size(), 2u);
    const ai::SystemMessage* sys = s::get_if<ai::SystemMessage>(&m[0]);
    ASSERT_NE(sys, nullptr);
    EXPECT_EQ(sys->content, "be brief");
    EXPECT_EQ(user_text(m[1]), "q1");
}

TEST(ReplWithTools, ClearKeepsOnlyTheLeadingSystemMessage) {
    FauxProvider p;
    agent::ToolRegistry tools;
    p.enqueue(FauxResponse::text("a1"));
    p.enqueue(FauxResponse::text("a2"));
    ReplRun r = repl(p, "q1\n/clear\nq2\n", quiet_with(tools), "be brief");
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.err.find("context cleared\n"), str::npos) << r.err;
    ASSERT_EQ(p.calls().size(), 2u);
    const vec<ai::Message>& m = p.calls()[1].messages;
    ASSERT_EQ(m.size(), 2u);
    const ai::SystemMessage* sys = s::get_if<ai::SystemMessage>(&m[0]);
    ASSERT_NE(sys, nullptr);
    EXPECT_EQ(sys->content, "be brief");
    EXPECT_EQ(user_text(m[1]), "q2");
}

TEST(ReplWithTools, FollowUpSeesThePreviousTurn) {
    FauxProvider p;
    agent::ToolRegistry tools;
    p.enqueue(FauxResponse::text("Paris"));
    p.enqueue(FauxResponse::text("2 million"));
    repl(p, "capital of France?\nits population?\n", quiet_with(tools));
    ASSERT_EQ(p.calls().size(), 2u);
    const vec<ai::Message>& m = p.calls()[1].messages;
    ASSERT_EQ(m.size(), 3u);
    EXPECT_EQ(user_text(m[0]), "capital of France?");
    EXPECT_EQ(assistant_text(m[1]), "Paris");
    EXPECT_EQ(user_text(m[2]), "its population?");
}

TEST(ReplWithTools, FailedTurnIsDroppedFromTheHistory) {
    FauxProvider p;
    agent::ToolRegistry tools;
    p.enqueue(failing("server down"));
    p.enqueue(FauxResponse::text("ok"));
    ReplRun r = repl(p, "q1\nq2\n", quiet_with(tools));
    EXPECT_EQ(r.code, 0);
    EXPECT_NE(r.err.find("error: server down"), str::npos) << r.err;
    ASSERT_EQ(p.calls().size(), 2u);
    const vec<ai::Message>& m = p.calls()[1].messages;
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(user_text(m[0]), "q2");
}
