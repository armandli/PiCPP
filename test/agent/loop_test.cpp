#include <agent/loop.h>

#include <array>
#include <stdexcept>
#include <string>
#include <variant>

#include <gtest/gtest.h>

#include <agent/context.h>
#include <agent/events.h>
#include <agent/hooks.h>
#include <agent/tool.h>
#include <agent/tool_registry.h>
#include <ai/providers/faux.h>
#include <json/parse.h>
#include <util/aliases.h>
#include <util/cancel.h>
#include <util/subscription.h>

// TODO(M5): every test here fails until the stubs in agent/loop.cpp (and
// agent/{context,events,tool,tool_registry,hooks}.cpp) are implemented.
// Expected values follow Pi v1.5.0's agent/src/agent-loop.ts.

using namespace pi::agent;
using pi::ai::providers::FauxProvider;
using pi::ai::providers::FauxResponse;
using pi::ai::providers::FauxText;
using pi::ai::providers::FauxToolCall;
using pi::util::CancelToken;
using pi::util::Subscription;
namespace ai = pi::ai;
namespace j = pi::json;

namespace {
j::Value parse_or_die(strv text) {
    auto v = j::parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON: " << text;
    return v ? *v : j::Value{};
}

// Independent of agent_event_type() so a bug there doesn't mask the others.
strv kind(const AgentEvent& e) {
    static constexpr s::array<strv, s::variant_size_v<AgentEvent>> kNames = {
        "agent_start", "agent_end", "turn_start", "turn_end",
        "message_start", "message_update", "message_end",
        "tool_execution_start", "tool_execution_update", "tool_execution_end",
    };
    return kNames[e.index()];
}

// "message_start(user)" etc. for message events, so sequences show roles.
str label(const AgentEvent& e) {
    auto role = [](const AgentMessage& m) -> str {
        if (const CustomMessage* c = s::get_if<CustomMessage>(&m)) return "custom:" + c->role;
        const ai::Message& msg = s::get<ai::Message>(m);
        switch (msg.index()) {
        case 0: return "user";
        case 1: return "assistant";
        case 2: return "toolResult";
        default: return "system";
        }
    };
    if (const auto* s1 = s::get_if<MessageStartEvent>(&e)) return "message_start(" + role(s1->message) + ")";
    if (const auto* s2 = s::get_if<MessageEndEvent>(&e)) return "message_end(" + role(s2->message) + ")";
    return str(kind(e));
}

struct Recorder {
    vec<AgentEvent> events;

    AgentEventSink sink() {
        return [this](const AgentEvent& e) { events.push_back(e); };
    }

    // Labels with runs of message_update collapsed into one.
    vec<str> sequence() const {
        vec<str> out;
        for (const AgentEvent& e : events) {
            str l = label(e);
            if (l == "message_update" and not out.empty() and out.back() == l) continue;
            out.push_back(l);
        }
        return out;
    }

    template <typename E> vec<E> all() const {
        vec<E> out;
        for (const AgentEvent& e : events)
            if (const E* p = s::get_if<E>(&e)) out.push_back(*p);
        return out;
    }
};

AgentMessage user(str text, int64_t ts = 1) {
    return ai::Message{ai::UserMessage{{ai::TextContent{s::move(text)}}, ts}};
}

AgentMessage sysmsg(str content, vec<ai::Tool> added = {}, vec<ai::ToolReference> removed = {}) {
    return ai::Message{ai::SystemMessage{s::move(content), {}, s::move(added), s::move(removed), 0}};
}

j::Value echo_schema() {
    return parse_or_die(R"({"type":"object","properties":{"text":{"type":"string"}},"required":["text"]})");
}

ToolResult text_result(str text, bool is_error = false) {
    return ToolResult{{ai::TextContent{s::move(text)}}, j::Value{}, is_error};
}

str first_text(const vec<ai::UserContent>& content) {
    for (const ai::UserContent& c : content)
        if (const ai::TextContent* t = s::get_if<ai::TextContent>(&c)) return t->text;
    return "<no text>";
}

// echo {text}: returns the text; counts its runs.
AgentTool echo_tool(int* runs = nullptr, str description = "Echo text") {
    AgentTool t;
    t.name = "echo";
    t.label = "echo";
    t.description = s::move(description);
    t.parameters = echo_schema();
    t.execute = [runs](strv, const j::Value& args, CancelToken, const ToolUpdateFn&) {
        if (runs) ++*runs;
        const j::Value* text = args.find("text");
        return text_result(text and text->as_string() ? str(*text->as_string()) : "<none>");
    };
    return t;
}

ai::Tool echo_declaration() {
    return ai::Tool{"echo", "Echo text", echo_schema()};
}

FauxResponse call(str id, str name, strv args_json) {
    return FauxResponse{{FauxToolCall{s::move(id), s::move(name), parse_or_die(args_json)}}, {}, {}, {}};
}

// A provider, a registry and a config for one test.
struct Harness {
    FauxProvider    provider;
    ToolRegistry    tools;
    ToolHooks       hooks;
    AgentContext    context;
    AgentLoopConfig config;
    Recorder        rec;
    CancelToken     cancel;

    Harness() {
        config.model = provider.models()[0];
        context.tools = &tools;
    }

    vec<AgentMessage> run(vec<AgentMessage> prompts) {
        return run_agent_loop(s::move(prompts), context, config, provider, rec.sink(), cancel);
    }

    // The ToolResultMessages the run appended to the context.
    vec<ai::ToolResultMessage> tool_results() const {
        vec<ai::ToolResultMessage> out;
        for (const AgentMessage& m : context.messages)
            if (const ai::Message* msg = s::get_if<ai::Message>(&m))
                if (const auto* r = s::get_if<ai::ToolResultMessage>(msg)) out.push_back(*r);
        return out;
    }
};

// Wraps a provider and records the StreamOptions of every request.
struct RecordingProvider : ai::Provider {
    explicit RecordingProvider(ai::Provider& inner) : inner(inner) {}

    strv id() const override { return inner.id(); }
    vec<ai::Model> models() override { return inner.models(); }
    ai::EventStream stream(const ai::Model& model, const ai::Context& context,
                           const ai::StreamOptions& o, CancelToken cancel) override {
        options.push_back(o);
        return inner.stream(model, context, o, cancel);
    }

    ai::Provider&          inner;
    vec<ai::StreamOptions> options;
};

const ai::AssistantMessage* last_assistant(const vec<AgentMessage>& messages) {
    for (auto it = messages.rbegin(); it != messages.rend(); ++it)
        if (const ai::Message* m = s::get_if<ai::Message>(&*it))
            if (const auto* a = s::get_if<ai::AssistantMessage>(m)) return a;
    return nullptr;
}
}  // namespace

// ===========================================================================
// agent_event_type
// ===========================================================================

TEST(AgentEventType, PiNames) {
    EXPECT_EQ(agent_event_type(AgentStartEvent{}), "agent_start");
    EXPECT_EQ(agent_event_type(AgentEndEvent{}), "agent_end");
    EXPECT_EQ(agent_event_type(TurnStartEvent{}), "turn_start");
    EXPECT_EQ(agent_event_type(TurnEndEvent{}), "turn_end");
    EXPECT_EQ(agent_event_type(MessageStartEvent{}), "message_start");
    EXPECT_EQ(agent_event_type(MessageUpdateEvent{}), "message_update");
    EXPECT_EQ(agent_event_type(MessageEndEvent{}), "message_end");
    EXPECT_EQ(agent_event_type(ToolExecutionStartEvent{}), "tool_execution_start");
    EXPECT_EQ(agent_event_type(ToolExecutionUpdateEvent{}), "tool_execution_update");
    EXPECT_EQ(agent_event_type(ToolExecutionEndEvent{}), "tool_execution_end");
}

// ===========================================================================
// context helpers
// ===========================================================================

TEST(AgentContextHelpers, AsLlmMessage) {
    AgentMessage u = user("hi");
    ASSERT_NE(as_llm_message(u), nullptr);
    EXPECT_TRUE(s::holds_alternative<ai::UserMessage>(*as_llm_message(u)));
    EXPECT_EQ(as_llm_message(AgentMessage{CustomMessage{"note"}}), nullptr);
}

TEST(AgentContextHelpers, IsSystemMessage) {
    EXPECT_TRUE(is_system_message(sysmsg("x")));
    EXPECT_FALSE(is_system_message(user("x")));
    EXPECT_FALSE(is_system_message(AgentMessage{CustomMessage{"system"}})) << "a custom role named system isn't one";
}

TEST(AgentContextHelpers, DefaultConvertToLlmKeepsLlmMessagesDropsCustom) {
    vec<AgentMessage> m = {sysmsg("s"), user("a"), AgentMessage{CustomMessage{"note"}}, user("b", 2)};
    vec<ai::Message> out = default_convert_to_llm(m);
    ASSERT_EQ(out.size(), 3u);
    EXPECT_TRUE(s::holds_alternative<ai::SystemMessage>(out[0]));
    EXPECT_EQ(out[1], s::get<ai::Message>(m[1]));
    EXPECT_EQ(out[2], s::get<ai::Message>(m[3]));
}

// ===========================================================================
// declare_tool_changes
// ===========================================================================

TEST(DeclareToolChanges, NoToolsLeavesPendingAlone) {
    AgentContext c;
    vec<AgentMessage> pending = {user("hi")};
    EXPECT_EQ(declare_tool_changes(c, pending), pending);
}

TEST(DeclareToolChanges, InsertsASystemMessageBeforeTheFirstNonSystemMessage) {
    ToolRegistry tools;
    Subscription s1 = tools.add(echo_tool());
    AgentContext c;
    c.tools = &tools;
    vec<AgentMessage> out = declare_tool_changes(c, {user("hi")});
    ASSERT_EQ(out.size(), 2u);
    ASSERT_TRUE(is_system_message(out[0]));
    const auto& sys = s::get<ai::SystemMessage>(s::get<ai::Message>(out[0]));
    EXPECT_EQ(sys.content, "");
    EXPECT_EQ(sys.tools_added, (vec<ai::Tool>{echo_declaration()}));
    EXPECT_TRUE(sys.tools_removed.empty());
    EXPECT_EQ(out[1], user("hi"));
}

TEST(DeclareToolChanges, InsertsAtTheEndWhenEveryPendingMessageIsSystem) {
    ToolRegistry tools;
    Subscription s1 = tools.add(echo_tool());
    AgentContext c;
    c.tools = &tools;
    c.messages = {sysmsg("base")};
    vec<AgentMessage> out = declare_tool_changes(c, {});
    ASSERT_EQ(out.size(), 1u);
    ASSERT_TRUE(is_system_message(out[0]));
    EXPECT_EQ(s::get<ai::SystemMessage>(s::get<ai::Message>(out[0])).tools_added, (vec<ai::Tool>{echo_declaration()}));
}

TEST(DeclareToolChanges, PendingSystemMessageGetsTheChanges) {
    ToolRegistry tools;
    Subscription s1 = tools.add(echo_tool());
    AgentContext c;
    c.tools = &tools;
    // The pending message's own (stale) tool intent is replaced by the real delta.
    vec<AgentMessage> pending = {sysmsg("be brief", {ai::Tool{"bogus", "", j::object_value()}}), user("hi")};
    vec<AgentMessage> out = declare_tool_changes(c, pending);
    ASSERT_EQ(out.size(), 2u);
    ASSERT_TRUE(is_system_message(out[0]));
    const auto& sys = s::get<ai::SystemMessage>(s::get<ai::Message>(out[0]));
    EXPECT_EQ(sys.content, "be brief");
    EXPECT_EQ(sys.tools_added, (vec<ai::Tool>{echo_declaration()}));
    EXPECT_TRUE(sys.tools_removed.empty());
    EXPECT_EQ(out[1], user("hi"));
}

TEST(DeclareToolChanges, UnchangedWhenTheTranscriptAlreadyDeclaresTheTools) {
    ToolRegistry tools;
    Subscription s1 = tools.add(echo_tool());
    AgentContext c;
    c.tools = &tools;
    c.messages = {sysmsg("", {echo_declaration()}), user("earlier")};
    vec<AgentMessage> pending = {user("hi")};
    EXPECT_EQ(declare_tool_changes(c, pending), pending);
}

TEST(DeclareToolChanges, RemovedToolsAreDeclared) {
    ToolRegistry tools;
    Subscription s1 = tools.add(echo_tool());
    AgentContext c;
    c.tools = &tools;
    c.messages = {sysmsg("", {ai::Tool{"old", "", j::object_value()}})};
    vec<AgentMessage> out = declare_tool_changes(c, {user("hi")});
    ASSERT_EQ(out.size(), 2u);
    ASSERT_TRUE(is_system_message(out[0]));
    const auto& sys = s::get<ai::SystemMessage>(s::get<ai::Message>(out[0]));
    EXPECT_EQ(sys.tools_added, (vec<ai::Tool>{echo_declaration()}));
    EXPECT_EQ(sys.tools_removed, (vec<ai::ToolReference>{ai::ToolReference{"old"}}));
}

// ===========================================================================
// run_agent_loop: event sequences
// ===========================================================================

TEST(RunAgentLoop, TextOnlyTurn) {
    Harness h;
    h.context.tools = nullptr;
    h.provider.enqueue(FauxResponse::text("hello"));
    h.run({user("hi")});
    EXPECT_EQ(h.rec.sequence(), (vec<str>{
        "agent_start", "turn_start",
        "message_start(user)", "message_end(user)",
        "message_start(assistant)", "message_update", "message_end(assistant)",
        "turn_end", "agent_end"}));
}

TEST(RunAgentLoop, MessageUpdatesCarryThePartialMessageAndTheStreamEvent) {
    Harness h;
    h.context.tools = nullptr;
    h.provider.enqueue(FauxResponse::text("hello"));
    h.run({user("hi")});
    vec<MessageUpdateEvent> updates = h.rec.all<MessageUpdateEvent>();
    ASSERT_EQ(updates.size(), 3u) << "text_start, text_delta, text_end";
    EXPECT_TRUE(s::holds_alternative<ai::TextStartEvent>(updates[0].event));
    EXPECT_TRUE(s::holds_alternative<ai::TextDeltaEvent>(updates[1].event));
    EXPECT_EQ(ai::text_of(updates[1].message), "hello");
    EXPECT_EQ(updates[1].message.stop_reason, ai::StopReason::pending);
    EXPECT_EQ(updates[1].message.model, h.config.model.id);
    EXPECT_EQ(updates[1].message.provider, h.config.model.provider);
}

TEST(RunAgentLoop, ToolCallThenFinalAnswer) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(call("call_1", "echo", R"({"text":"pong"})"));
    h.provider.enqueue(FauxResponse::text("done"));
    h.run({user("ping")});
    EXPECT_EQ(h.rec.sequence(), (vec<str>{
        "agent_start", "turn_start",
        "message_start(system)", "message_end(system)",
        "message_start(user)", "message_end(user)",
        "message_start(assistant)", "message_update", "message_end(assistant)",
        "tool_execution_start", "tool_execution_end",
        "message_start(toolResult)", "message_end(toolResult)",
        "turn_end",
        "turn_start",
        "message_start(assistant)", "message_update", "message_end(assistant)",
        "turn_end",
        "agent_end"}));

    vec<ToolExecutionStartEvent> starts = h.rec.all<ToolExecutionStartEvent>();
    ASSERT_EQ(starts.size(), 1u);
    EXPECT_EQ(starts[0], (ToolExecutionStartEvent{"call_1", "echo", parse_or_die(R"({"text":"pong"})")}));

    vec<ToolExecutionEndEvent> ends = h.rec.all<ToolExecutionEndEvent>();
    ASSERT_EQ(ends.size(), 1u);
    EXPECT_EQ(ends[0].tool_call_id, "call_1");
    EXPECT_EQ(ends[0].tool_name, "echo");
    EXPECT_EQ(ends[0].result, text_result("pong"));

    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(results[0].tool_call_id, "call_1");
    EXPECT_EQ(results[0].tool_name, "echo");
    EXPECT_EQ(results[0].content, (vec<ai::UserContent>{ai::TextContent{"pong"}}));
    EXPECT_FALSE(results[0].is_error);

    vec<TurnEndEvent> turns = h.rec.all<TurnEndEvent>();
    ASSERT_EQ(turns.size(), 2u);
    EXPECT_EQ(turns[0].tool_results, results);
    EXPECT_EQ(turns[0].message.stop_reason, ai::StopReason::toolUse);
    EXPECT_TRUE(turns[1].tool_results.empty());
    EXPECT_EQ(ai::text_of(turns[1].message), "done");
}

TEST(RunAgentLoop, SecondRequestSeesTheToolResultAndTheDeclaredTools) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(call("call_1", "echo", R"({"text":"pong"})"));
    h.provider.enqueue(FauxResponse::text("done"));
    h.run({user("ping")});
    ASSERT_EQ(h.provider.calls().size(), 2u);
    const vec<ai::Message>& second = h.provider.calls()[1].messages;
    // system (tools), user, assistant (tool call), tool result
    ASSERT_EQ(second.size(), 4u);
    EXPECT_TRUE(s::holds_alternative<ai::SystemMessage>(second[0]));
    EXPECT_EQ(s::get<ai::SystemMessage>(second[0]).tools_added, (vec<ai::Tool>{echo_declaration()}));
    EXPECT_TRUE(s::holds_alternative<ai::UserMessage>(second[1]));
    EXPECT_TRUE(s::holds_alternative<ai::AssistantMessage>(second[2]));
    EXPECT_TRUE(s::holds_alternative<ai::ToolResultMessage>(second[3]));
    EXPECT_TRUE(h.provider.calls()[1].system_prompt.empty()) << "the prompt travels in the transcript";
    EXPECT_TRUE(h.provider.calls()[1].tools.empty()) << "the tools travel in the transcript";
}

TEST(RunAgentLoop, ReturnedMessagesMatchAgentEndAndTheContext) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(call("call_1", "echo", R"({"text":"pong"})"));
    h.provider.enqueue(FauxResponse::text("done"));
    vec<AgentMessage> returned = h.run({user("ping")});
    // system, user, assistant, toolResult, assistant
    EXPECT_EQ(returned.size(), 5u);
    EXPECT_EQ(returned, h.context.messages);
    vec<AgentEndEvent> ends = h.rec.all<AgentEndEvent>();
    ASSERT_EQ(ends.size(), 1u);
    EXPECT_EQ(ends[0].messages, returned);
    const ai::AssistantMessage* final_answer = last_assistant(h.context.messages);
    ASSERT_NE(final_answer, nullptr);
    EXPECT_EQ(ai::text_of(*final_answer), "done");
    EXPECT_EQ(final_answer->stop_reason, ai::StopReason::stop);
}

TEST(RunAgentLoop, ExistingContextIsKeptAndNotReturned) {
    Harness h;
    h.context.tools = nullptr;
    h.context.messages = {user("earlier", 1)};
    h.provider.enqueue(FauxResponse::text("ok"));
    vec<AgentMessage> returned = h.run({user("now", 2)});
    ASSERT_EQ(returned.size(), 2u);
    EXPECT_EQ(returned[0], user("now", 2));
    ASSERT_EQ(h.context.messages.size(), 3u);
    EXPECT_EQ(h.context.messages[0], user("earlier", 1));
}

// ===========================================================================
// run_agent_loop: tool failures
// ===========================================================================

TEST(RunAgentLoop, UnknownToolIsAnErrorResult) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(call("c1", "nope", "{}"));
    h.provider.enqueue(FauxResponse::text("sorry"));
    h.run({user("go")});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_TRUE(results[0].is_error);
    EXPECT_EQ(first_text(results[0].content), "Tool nope not found");
    vec<ToolExecutionEndEvent> ends = h.rec.all<ToolExecutionEndEvent>();
    ASSERT_EQ(ends.size(), 1u);
    EXPECT_EQ(ends[0].duration_ms, s::nullopt) << "execute() never ran";
}

TEST(RunAgentLoop, InvalidArgumentsAreAnErrorResult) {
    Harness h;
    int runs = 0;
    Subscription s1 = h.tools.add(echo_tool(&runs));
    h.provider.enqueue(call("c1", "echo", R"({"txt":"x"})"));
    h.provider.enqueue(FauxResponse::text("sorry"));
    h.run({user("go")});
    EXPECT_EQ(runs, 0);
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_TRUE(results[0].is_error);
    EXPECT_TRUE(first_text(results[0].content).starts_with("Validation failed for tool \"echo\":\n"))
        << first_text(results[0].content);
}

TEST(RunAgentLoop, ToolThatThrowsIsAnErrorResult) {
    Harness h;
    AgentTool t = echo_tool();
    t.execute = [](strv, const j::Value&, CancelToken, const ToolUpdateFn&) -> ToolResult {
        throw s::runtime_error("disk on fire");
    };
    Subscription s1 = h.tools.add(t);
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("sorry"));
    h.run({user("go")});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_TRUE(results[0].is_error);
    EXPECT_EQ(first_text(results[0].content), "disk on fire");
    vec<ToolExecutionEndEvent> ends = h.rec.all<ToolExecutionEndEvent>();
    ASSERT_EQ(ends.size(), 1u);
    EXPECT_TRUE(ends[0].result.is_error);
    EXPECT_TRUE(ends[0].duration_ms.has_value()) << "execute() ran, even though it threw";
}

TEST(RunAgentLoop, ToolReturningIsErrorIsAnErrorResultWithDetails) {
    Harness h;
    AgentTool t = echo_tool();
    t.execute = [](strv, const j::Value&, CancelToken, const ToolUpdateFn&) {
        return ToolResult{{ai::TextContent{"exit 1"}}, j::Value("details"), true};
    };
    Subscription s1 = h.tools.add(t);
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("sorry"));
    h.run({user("go")});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_TRUE(results[0].is_error);
    EXPECT_EQ(first_text(results[0].content), "exit 1");
    EXPECT_EQ(results[0].details, j::Value("details"));
}

TEST(RunAgentLoop, DurationIsSetWhenTheToolRan) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    vec<ToolExecutionEndEvent> ends = h.rec.all<ToolExecutionEndEvent>();
    ASSERT_EQ(ends.size(), 1u);
    ASSERT_TRUE(ends[0].duration_ms.has_value());
    EXPECT_GE(*ends[0].duration_ms, 0);
}

TEST(RunAgentLoop, ToolUpdatesBecomeEvents) {
    Harness h;
    AgentTool t = echo_tool();
    t.execute = [](strv, const j::Value&, CancelToken, const ToolUpdateFn& on_update) {
        if (on_update) {
            on_update(text_result("1"));
            on_update(text_result("1\n2"));
        }
        return text_result("1\n2\n3");
    };
    Subscription s1 = h.tools.add(t);
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    vec<ToolExecutionUpdateEvent> updates = h.rec.all<ToolExecutionUpdateEvent>();
    ASSERT_EQ(updates.size(), 2u);
    EXPECT_EQ(updates[0], (ToolExecutionUpdateEvent{"c1", "echo", parse_or_die(R"({"text":"x"})"), text_result("1")}));
    EXPECT_EQ(updates[1].partial_result, text_result("1\n2"));
    vec<str> seq = h.rec.sequence();
    auto pos = [&](strv name) { return s::find(seq.begin(), seq.end(), name) - seq.begin(); };
    EXPECT_LT(pos("tool_execution_start"), pos("tool_execution_update"));
    EXPECT_LT(pos("tool_execution_update"), pos("tool_execution_end"));
}

TEST(RunAgentLoop, TwoToolCallsRunInOrder) {
    Harness h;
    vec<str> order;
    AgentTool t = echo_tool();
    t.execute = [&](strv id, const j::Value&, CancelToken, const ToolUpdateFn&) {
        order.emplace_back(id);
        return text_result(str(id));
    };
    Subscription s1 = h.tools.add(t);
    FauxResponse both{{FauxToolCall{"a", "echo", parse_or_die(R"({"text":"1"})")},
                       FauxToolCall{"b", "echo", parse_or_die(R"({"text":"2"})")}}, {}, {}, {}};
    h.provider.enqueue(both);
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    EXPECT_EQ(order, (vec<str>{"a", "b"}));
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 2u);
    EXPECT_EQ(results[0].tool_call_id, "a");
    EXPECT_EQ(results[1].tool_call_id, "b");
}

TEST(RunAgentLoop, LengthStopFailsEveryToolCallWithoutRunningThem) {
    Harness h;
    int runs = 0;
    Subscription s1 = h.tools.add(echo_tool(&runs));
    FauxResponse cut{{FauxToolCall{"a", "echo", parse_or_die(R"({"text":"1"})")},
                      FauxToolCall{"b", "echo", parse_or_die(R"({"text":"2"})")}}, ai::StopReason::length, {}, {}};
    h.provider.enqueue(cut);
    h.provider.enqueue(FauxResponse::text("retrying"));
    h.run({user("go")});
    EXPECT_EQ(runs, 0);
    EXPECT_EQ(h.rec.all<ToolExecutionStartEvent>().size(), 2u);
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 2u);
    for (const ai::ToolResultMessage& r : results) {
        EXPECT_TRUE(r.is_error);
        EXPECT_EQ(first_text(r.content),
                  "Tool call \"echo\" was not executed: the response hit the output token limit, so its "
                  "arguments may be truncated. Re-issue the tool call with complete arguments.");
    }
    EXPECT_EQ(h.provider.calls().size(), 2u) << "the loop continues so the model can re-issue the calls";
}

// ===========================================================================
// run_agent_loop: errors, aborts, poisoned histories
// ===========================================================================

TEST(RunAgentLoop, ProviderErrorEndsTheRunWithoutRunningTools) {
    Harness h;
    int runs = 0;
    Subscription s1 = h.tools.add(echo_tool(&runs));
    FauxResponse broken{{FauxToolCall{"a", "echo", parse_or_die(R"({"text":"1"})")}}, {}, {}, str("boom")};
    h.provider.enqueue(broken);
    vec<AgentMessage> returned = h.run({user("go")});
    EXPECT_EQ(runs, 0);
    EXPECT_TRUE(h.rec.all<ToolExecutionStartEvent>().empty());
    vec<str> seq = h.rec.sequence();
    ASSERT_GE(seq.size(), 3u);
    EXPECT_EQ(seq[seq.size() - 3], "message_end(assistant)");
    EXPECT_EQ(seq[seq.size() - 2], "turn_end");
    EXPECT_EQ(seq.back(), "agent_end");
    const ai::AssistantMessage* a = last_assistant(returned);
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(a->stop_reason, ai::StopReason::error);
    EXPECT_EQ(a->error_message, "boom");
    vec<TurnEndEvent> turns = h.rec.all<TurnEndEvent>();
    ASSERT_EQ(turns.size(), 1u);
    EXPECT_TRUE(turns[0].tool_results.empty());
}

TEST(RunAgentLoop, ErrorBeforeStartStillGetsMessageStartAndEnd) {
    Harness h;
    h.context.tools = nullptr;  // no response queued: ErrorEvent with no StartEvent
    h.run({user("go")});
    EXPECT_EQ(h.rec.sequence(), (vec<str>{
        "agent_start", "turn_start",
        "message_start(user)", "message_end(user)",
        "message_start(assistant)", "message_end(assistant)",
        "turn_end", "agent_end"}));
}

TEST(RunAgentLoop, AbortedTurnLeavesACleanTranscript) {
    // Poisoned history: an aborted turn must not leave tool calls without results
    // or results without calls.
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(call("a", "echo", R"({"text":"1"})"));
    h.cancel.cancel();
    vec<AgentMessage> returned = h.run({user("go")});
    EXPECT_TRUE(h.rec.all<ToolExecutionStartEvent>().empty());
    EXPECT_TRUE(h.tool_results().empty());
    const ai::AssistantMessage* a = last_assistant(h.context.messages);
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(a->stop_reason, ai::StopReason::aborted);
    ASSERT_FALSE(h.context.messages.empty());
    EXPECT_EQ(h.context.messages.back(), (AgentMessage{ai::Message{*a}})) << "the aborted message is the last one";
    EXPECT_EQ(returned, h.context.messages);
}

TEST(RunAgentLoop, CancelBetweenToolCallsSkipsTheRest) {
    Harness h;
    vec<str> ran;
    AgentTool t = echo_tool();
    CancelToken cancel = h.cancel;
    t.execute = [&ran, cancel](strv id, const j::Value&, CancelToken, const ToolUpdateFn&) mutable {
        ran.emplace_back(id);
        cancel.cancel();
        return text_result("ok");
    };
    Subscription s1 = h.tools.add(t);
    FauxResponse both{{FauxToolCall{"a", "echo", parse_or_die(R"({"text":"1"})")},
                       FauxToolCall{"b", "echo", parse_or_die(R"({"text":"2"})")}}, {}, {}, {}};
    h.provider.enqueue(both);
    h.run({user("go")});
    EXPECT_EQ(ran, (vec<str>{"a"}));
    vec<ToolExecutionStartEvent> starts = h.rec.all<ToolExecutionStartEvent>();
    ASSERT_EQ(starts.size(), 1u) << "the skipped call gets no events";
    EXPECT_EQ(starts[0].tool_call_id, "a");
    ASSERT_FALSE(h.rec.events.empty());
    EXPECT_EQ(kind(h.rec.events.back()), "agent_end");
}

// ===========================================================================
// run_agent_loop: hooks and registry
// ===========================================================================

TEST(RunAgentLoop, BlockedToolCallUsesTheDefaultReason) {
    Harness h;
    int runs = 0;
    Subscription s1 = h.tools.add(echo_tool(&runs));
    Subscription gate = h.hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) {
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, ""}};
    });
    h.config.hooks = &h.hooks;
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    EXPECT_EQ(runs, 0);
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_TRUE(results[0].is_error);
    EXPECT_EQ(first_text(results[0].content), "Tool execution was blocked");
}

TEST(RunAgentLoop, BlockedToolCallUsesTheHandlersReason) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    Subscription gate = h.hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) {
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, "not in plan mode"}};
    });
    h.config.hooks = &h.hooks;
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(first_text(results[0].content), "not in plan mode");
}

TEST(RunAgentLoop, BeforeHookSeesValidatedArgsAndCanRewriteThem) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    Subscription rewrite = h.hooks.on_before_tool_call([](BeforeToolCallContext& c, CancelToken) {
        c.args.set("text", j::Value("rewritten"));
        return opt<BeforeToolCallResult>{};
    });
    h.config.hooks = &h.hooks;
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(first_text(results[0].content), "rewritten");
    const ai::AssistantMessage* first = nullptr;
    for (const AgentMessage& m : h.context.messages)
        if (const ai::Message* msg = s::get_if<ai::Message>(&m))
            if (const auto* a = s::get_if<ai::AssistantMessage>(msg)) { first = a; break; }
    ASSERT_NE(first, nullptr);
    ASSERT_FALSE(first->content.empty());
    ASSERT_TRUE(s::holds_alternative<ai::ToolCall>(first->content[0]));
    EXPECT_EQ(s::get<ai::ToolCall>(first->content[0]).arguments, parse_or_die(R"({"text":"x"})"))
        << "the transcript keeps the model's original arguments";
}

TEST(RunAgentLoop, TwoBeforeHandlersFirstBlockWins) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    vec<str> order;
    Subscription a = h.hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        order.push_back("a");
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, "first"}};
    });
    Subscription b = h.hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        order.push_back("b");
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, "second"}};
    });
    h.config.hooks = &h.hooks;
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    EXPECT_EQ(order, (vec<str>{"a"}));
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(first_text(results[0].content), "first");
}

TEST(RunAgentLoop, AfterHookReplacesTheResult) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    Subscription after = h.hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        AfterToolCallResult r;
        r.content = vec<ai::UserContent>{ai::TextContent{"[redacted]"}};
        r.is_error = true;
        return opt<AfterToolCallResult>{r};
    });
    h.config.hooks = &h.hooks;
    h.provider.enqueue(call("c1", "echo", R"({"text":"secret"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(first_text(results[0].content), "[redacted]");
    EXPECT_TRUE(results[0].is_error);
    vec<ToolExecutionEndEvent> ends = h.rec.all<ToolExecutionEndEvent>();
    ASSERT_EQ(ends.size(), 1u);
    EXPECT_EQ(first_text(ends[0].result.content), "[redacted]") << "tool_execution_end carries the final result";
}

TEST(RunAgentLoop, OverridingToolIsTheOneExecuted) {
    Harness h;
    int v1 = 0, v2 = 0;
    Subscription original = h.tools.add(echo_tool(&v1));
    Subscription override_ = h.tools.add(echo_tool(&v2));
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    EXPECT_EQ(v1, 0);
    EXPECT_EQ(v2, 1);
}

TEST(RunAgentLoop, SubscriptionsGoingAwayApplyToTheNextRun) {
    Harness h;
    int v1 = 0, v2 = 0;
    Subscription original = h.tools.add(echo_tool(&v1));
    Subscription override_ = h.tools.add(echo_tool(&v2));
    Subscription gate = h.hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) {
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, "gated"}};
    });
    h.config.hooks = &h.hooks;

    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("one")});
    EXPECT_EQ(v1 + v2, 0) << "gated";

    override_.reset();
    gate.reset();
    h.provider.enqueue(call("c2", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("two", 2)});
    EXPECT_EQ(v1, 1) << "the override is gone, so the original runs";
    EXPECT_EQ(v2, 0);
}

TEST(RunAgentLoop, RemovedToolIsNotFoundAndDeclaredRemoved) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    h.provider.enqueue(FauxResponse::text("hi"));
    h.run({user("one")});
    s1.reset();
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("two", 2)});
    vec<ai::ToolResultMessage> results = h.tool_results();
    ASSERT_EQ(results.size(), 1u);
    EXPECT_EQ(first_text(results[0].content), "Tool echo not found");
    ASSERT_GE(h.provider.calls().size(), 2u);
    bool declared_removed = false;
    for (const ai::Message& m : h.provider.calls()[1].messages)
        if (const auto* sys = s::get_if<ai::SystemMessage>(&m))
            for (const ai::ToolReference& r : sys->tools_removed) declared_removed |= r.name == "echo";
    EXPECT_TRUE(declared_removed);
}

// ===========================================================================
// run_agent_loop: config callbacks
// ===========================================================================

TEST(RunAgentLoop, DefaultConvertToLlmDropsCustomMessages) {
    Harness h;
    h.context.tools = nullptr;
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({AgentMessage{CustomMessage{"note", parse_or_die(R"({"text":"psst"})"), 1}}, user("hi")});
    ASSERT_EQ(h.provider.calls().size(), 1u);
    EXPECT_EQ(h.provider.calls()[0].messages, (vec<ai::Message>{s::get<ai::Message>(user("hi"))}));
    vec<str> seq = h.rec.sequence();
    EXPECT_NE(s::find(seq.begin(), seq.end(), "message_start(custom:note)"), seq.end())
        << "custom messages still get lifecycle events";
}

TEST(RunAgentLoop, ConvertToLlmCanTurnCustomMessagesIntoUserMessages) {
    Harness h;
    h.context.tools = nullptr;
    h.config.convert_to_llm = [](const vec<AgentMessage>& messages) {
        vec<ai::Message> out;
        for (const AgentMessage& m : messages) {
            if (const CustomMessage* c = s::get_if<CustomMessage>(&m)) {
                const j::Value* text = c->data.find("text");
                out.push_back(ai::UserMessage{{ai::TextContent{text and text->as_string() ? str(*text->as_string()) : ""}}, c->timestamp});
            } else {
                out.push_back(s::get<ai::Message>(m));
            }
        }
        return out;
    };
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({AgentMessage{CustomMessage{"note", parse_or_die(R"({"text":"psst"})"), 1}}, user("hi", 2)});
    ASSERT_EQ(h.provider.calls().size(), 1u);
    EXPECT_EQ(h.provider.calls()[0].messages,
              (vec<ai::Message>{ai::UserMessage{{ai::TextContent{"psst"}}, 1}, s::get<ai::Message>(user("hi", 2))}));
    ASSERT_FALSE(h.context.messages.empty());
    EXPECT_TRUE(s::holds_alternative<CustomMessage>(h.context.messages[0])) << "the transcript keeps the custom message";
}

TEST(RunAgentLoop, TransformContextChangesTheRequestNotTheTranscript) {
    Harness h;
    h.context.tools = nullptr;
    h.context.messages = {user("old", 1)};
    vec<s::size_t> seen_sizes;
    h.config.transform_context = [&](vec<AgentMessage> messages, CancelToken) {
        seen_sizes.push_back(messages.size());
        return vec<AgentMessage>{messages.back()};
    };
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("new", 2)});
    EXPECT_EQ(seen_sizes, (vec<s::size_t>{2}));
    ASSERT_EQ(h.provider.calls().size(), 1u);
    EXPECT_EQ(h.provider.calls()[0].messages, (vec<ai::Message>{s::get<ai::Message>(user("new", 2))}));
    EXPECT_EQ(h.context.messages.size(), 3u) << "old, new, assistant";
}

TEST(RunAgentLoop, GetApiKeyIsResolvedBeforeEveryRequest) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    RecordingProvider recording{h.provider};
    vec<str> asked;
    int n = 0;
    h.config.stream_options.api_key = "static";
    h.config.get_api_key = [&](strv provider) -> opt<str> {
        asked.emplace_back(provider);
        return s::format("k{}", ++n);
    };
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    run_agent_loop({user("go")}, h.context, h.config, recording, h.rec.sink(), h.cancel);
    EXPECT_EQ(asked, (vec<str>{h.config.model.provider, h.config.model.provider}));
    ASSERT_EQ(recording.options.size(), 2u);
    EXPECT_EQ(recording.options[0].api_key, "k1");
    EXPECT_EQ(recording.options[1].api_key, "k2");
}

TEST(RunAgentLoop, GetApiKeyWithoutAKeyKeepsTheConfiguredOne) {
    Harness h;
    h.context.tools = nullptr;
    RecordingProvider recording{h.provider};
    h.config.stream_options.api_key = "static";
    h.config.stream_options.max_tokens = 77;
    h.config.get_api_key = [](strv) -> opt<str> { return s::nullopt; };
    h.provider.enqueue(FauxResponse::text("ok"));
    run_agent_loop({user("go")}, h.context, h.config, recording, h.rec.sink(), h.cancel);
    ASSERT_EQ(recording.options.size(), 1u);
    EXPECT_EQ(recording.options[0].api_key, "static");
    EXPECT_EQ(recording.options[0].max_tokens, opt<int64_t>{77}) << "the rest of stream_options is passed through";
}

TEST(RunAgentLoop, PrepareNextTurnSwapsTheModelAndAddsMessages) {
    Harness h;
    Subscription s1 = h.tools.add(echo_tool());
    int turns_seen = 0;
    h.config.prepare_next_turn = [&](const TurnContext& turn) -> opt<TurnUpdate> {
        ++turns_seen;
        EXPECT_EQ(turn.tool_results.size(), 1u);
        EXPECT_EQ(turn.message.stop_reason, ai::StopReason::toolUse);
        ai::Model next;
        next.id = "faux-b";
        next.api = "faux";
        next.provider = "faux";
        return TurnUpdate{vec<AgentMessage>{user("extra", 5)}, next};
    };
    h.provider.enqueue(call("c1", "echo", R"({"text":"x"})"));
    h.provider.enqueue(FauxResponse::text("ok"));
    h.run({user("go")});
    EXPECT_EQ(turns_seen, 1) << "only called when the loop continues";
    const ai::AssistantMessage* final_answer = last_assistant(h.context.messages);
    ASSERT_NE(final_answer, nullptr);
    EXPECT_EQ(final_answer->model, "faux-b");
    ASSERT_EQ(h.provider.calls().size(), 2u);
    const vec<ai::Message>& second = h.provider.calls()[1].messages;
    ASSERT_FALSE(second.empty());
    EXPECT_EQ(second.back(), s::get<ai::Message>(user("extra", 5)));
    vec<str> seq = h.rec.sequence();
    // ... turn_end, turn_start, message_start(user), message_end(user), message_start(assistant) ...
    auto it = s::find(seq.begin(), seq.end(), "turn_end");
    ASSERT_NE(it, seq.end());
    ASSERT_GE(seq.end() - it, 5);
    EXPECT_EQ(*(it + 1), "turn_start");
    EXPECT_EQ(*(it + 2), "message_start(user)");
    EXPECT_EQ(*(it + 3), "message_end(user)");
    EXPECT_EQ(*(it + 4), "message_start(assistant)");
}

// ===========================================================================
// run_tool_call
// ===========================================================================

namespace {
struct ToolCallScene {
    ToolRegistry         tools;
    ToolHooks            hooks;
    AgentContext         context;
    ai::AssistantMessage assistant;

    ToolCallScene() { context.tools = &tools; }

    ToolCallOutcome run(const ai::ToolCall& call, const ToolHooks* h = nullptr, CancelToken cancel = {},
                        ToolUpdateFn on_update = {}) {
        return run_tool_call(call, assistant, context, h, on_update, cancel);
    }
};
}  // namespace

TEST(RunToolCall, Success) {
    ToolCallScene sc;
    Subscription s1 = sc.tools.add(echo_tool());
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"hi"})")});
    EXPECT_EQ(out.result, text_result("hi"));
    EXPECT_TRUE(out.duration_ms.has_value());
}

TEST(RunToolCall, NoRegistryMeansNotFound) {
    ToolCallScene sc;
    sc.context.tools = nullptr;
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", j::object_value()});
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content), "Tool echo not found");
    EXPECT_EQ(out.duration_ms, s::nullopt);
}

TEST(RunToolCall, UnknownTool) {
    ToolCallScene sc;
    Subscription s1 = sc.tools.add(echo_tool());
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "nope", j::object_value()});
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content), "Tool nope not found");
    EXPECT_EQ(out.duration_ms, s::nullopt);
}

TEST(RunToolCall, ArgumentsErrorFromTheStream) {
    ToolCallScene sc;
    int runs = 0;
    Subscription s1 = sc.tools.add(echo_tool(&runs));
    ai::ToolCall c{"c", "echo", j::object_value(), "Unexpected end of JSON input\n\nReceived arguments:\n{\"te"};
    ToolCallOutcome out = sc.run(c);
    EXPECT_EQ(runs, 0);
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content),
              "Invalid arguments for tool \"echo\": Unexpected end of JSON input\n\nReceived arguments:\n{\"te");
    EXPECT_EQ(out.duration_ms, s::nullopt);
}

TEST(RunToolCall, ValidationFailure) {
    ToolCallScene sc;
    int runs = 0;
    Subscription s1 = sc.tools.add(echo_tool(&runs));
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", j::object_value()});
    EXPECT_EQ(runs, 0);
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content),
              "Validation failed for tool \"echo\":\n  - text: missing\n\nReceived arguments:\n{}");
}

TEST(RunToolCall, ArgumentsAreCoercedBeforeExecution) {
    ToolCallScene sc;
    j::Value seen;
    AgentTool t = echo_tool();
    t.parameters = parse_or_die(R"({"type":"object","properties":{"n":{"type":"integer"}},"required":["n"]})");
    t.execute = [&](strv, const j::Value& args, CancelToken, const ToolUpdateFn&) {
        seen = args;
        return text_result("ok");
    };
    Subscription s1 = sc.tools.add(t);
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"n":"5"})")});
    EXPECT_FALSE(out.result.is_error) << first_text(out.result.content);
    EXPECT_EQ(seen, parse_or_die(R"({"n":5})"));
}

TEST(RunToolCall, PrepareArgumentsRunsBeforeValidation) {
    ToolCallScene sc;
    AgentTool t = echo_tool();
    t.prepare_arguments = [](const j::Value& raw) {
        j::Value out = j::object_value();
        if (const j::Value* legacy = raw.find("msg")) out.set("text", *legacy);
        return out;
    };
    Subscription s1 = sc.tools.add(t);
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"msg":"legacy"})")});
    EXPECT_EQ(out.result, text_result("legacy"));
}

TEST(RunToolCall, Blocked) {
    ToolCallScene sc;
    int runs = 0;
    Subscription s1 = sc.tools.add(echo_tool(&runs));
    Subscription gate = sc.hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) {
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, ""}};
    });
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")}, &sc.hooks);
    EXPECT_EQ(runs, 0);
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content), "Tool execution was blocked");
    EXPECT_EQ(out.duration_ms, s::nullopt);
}

TEST(RunToolCall, HooksAreIgnoredWhenNull) {
    ToolCallScene sc;
    Subscription s1 = sc.tools.add(echo_tool());
    Subscription gate = sc.hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) {
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, ""}};
    });
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")}, nullptr);
    EXPECT_EQ(out.result, text_result("x"));
}

TEST(RunToolCall, CancelledBeforeExecution) {
    ToolCallScene sc;
    int runs = 0;
    Subscription s1 = sc.tools.add(echo_tool(&runs));
    CancelToken cancel;
    cancel.cancel();
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")}, nullptr, cancel);
    EXPECT_EQ(runs, 0);
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content), "Operation aborted");
}

TEST(RunToolCall, ThrowingTool) {
    ToolCallScene sc;
    AgentTool t = echo_tool();
    t.execute = [](strv, const j::Value&, CancelToken, const ToolUpdateFn&) -> ToolResult {
        throw s::runtime_error("nope");
    };
    Subscription s1 = sc.tools.add(t);
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")});
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content), "nope");
    EXPECT_TRUE(out.duration_ms.has_value());
}

TEST(RunToolCall, NonStdExceptionIsUnknownError) {
    ToolCallScene sc;
    AgentTool t = echo_tool();
    t.execute = [](strv, const j::Value&, CancelToken, const ToolUpdateFn&) -> ToolResult { throw 7; };
    Subscription s1 = sc.tools.add(t);
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")});
    EXPECT_TRUE(out.result.is_error);
    EXPECT_EQ(first_text(out.result.content), "unknown error");
}

TEST(RunToolCall, AfterHookRunsOnTheExecutedResult) {
    ToolCallScene sc;
    Subscription s1 = sc.tools.add(echo_tool());
    ToolResult seen;
    Subscription after = sc.hooks.on_after_tool_call([&](const AfterToolCallContext& c, CancelToken) {
        seen = c.result;
        AfterToolCallResult r;
        r.details = j::Value("audited");
        return opt<AfterToolCallResult>{r};
    });
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")}, &sc.hooks);
    EXPECT_EQ(seen, text_result("x"));
    EXPECT_EQ(out.result, (ToolResult{{ai::TextContent{"x"}}, j::Value("audited"), false}));
}

TEST(RunToolCall, OnUpdateIsForwarded) {
    ToolCallScene sc;
    AgentTool t = echo_tool();
    t.execute = [](strv, const j::Value&, CancelToken, const ToolUpdateFn& on_update) {
        if (on_update) on_update(text_result("partial"));
        return text_result("final");
    };
    Subscription s1 = sc.tools.add(t);
    vec<ToolResult> updates;
    ToolCallOutcome out = sc.run(ai::ToolCall{"c", "echo", parse_or_die(R"({"text":"x"})")}, nullptr, {},
                                 [&](const ToolResult& r) { updates.push_back(r); });
    EXPECT_EQ(updates, (vec<ToolResult>{text_result("partial")}));
    EXPECT_EQ(out.result, text_result("final"));
}
