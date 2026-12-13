#include <ai/events.h>

#include <gtest/gtest.h>

#include <util/aliases.h>

using namespace pi::ai;

TEST(Events, OnlyDoneAndErrorAreTerminal) {
    EXPECT_TRUE(is_terminal(DoneEvent{}));
    EXPECT_TRUE(is_terminal(ErrorEvent{}));
    EXPECT_FALSE(is_terminal(StartEvent{}));
    EXPECT_FALSE(is_terminal(TextDeltaEvent{0, "x"}));
    EXPECT_FALSE(is_terminal(ThinkingEndEvent{0, "x"}));
    EXPECT_FALSE(is_terminal(ToolCallEndEvent{}));
}

TEST(Events, TypeTagsMatchPi) {
    EXPECT_EQ(event_type(StartEvent{}), "start");
    EXPECT_EQ(event_type(TextStartEvent{}), "text_start");
    EXPECT_EQ(event_type(TextDeltaEvent{}), "text_delta");
    EXPECT_EQ(event_type(TextEndEvent{}), "text_end");
    EXPECT_EQ(event_type(ThinkingStartEvent{}), "thinking_start");
    EXPECT_EQ(event_type(ThinkingDeltaEvent{}), "thinking_delta");
    EXPECT_EQ(event_type(ThinkingEndEvent{}), "thinking_end");
    EXPECT_EQ(event_type(ToolCallStartEvent{}), "toolcall_start");
    EXPECT_EQ(event_type(ToolCallDeltaEvent{}), "toolcall_delta");
    EXPECT_EQ(event_type(ToolCallEndEvent{}), "toolcall_end");
    EXPECT_EQ(event_type(DoneEvent{}), "done");
    EXPECT_EQ(event_type(ErrorEvent{}), "error");
}

// ===========================================================================
// TODO(M5): MessageAccumulator tests fail until it is implemented in
// ai/events.cpp (see events.h).
// ===========================================================================

namespace {
AssistantMessage initial() {
    AssistantMessage m;
    m.api = "openai-completions";
    m.provider = "ollama";
    m.model = "m";
    m.stop_reason = StopReason::pending;
    return m;
}

pi::json::Value obj(strv key, strv value) {
    pi::json::Object o;
    o.set(key, pi::json::Value(value));
    return pi::json::Value(o);
}
}  // namespace

TEST(MessageAccumulator, StartsFromInitial) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    EXPECT_EQ(acc.message(), initial());
}

TEST(MessageAccumulator, TextBlockGrowsWithDeltas) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(TextStartEvent{0});
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{TextContent{""}}));
    acc.apply(TextDeltaEvent{0, "Hel"});
    acc.apply(TextDeltaEvent{0, "lo"});
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{TextContent{"Hello"}}));
    acc.apply(TextEndEvent{0, "Hello!"});
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{TextContent{"Hello!"}}))
        << "*_end sets the block's full text";
    EXPECT_EQ(acc.message().api, "openai-completions");
}

TEST(MessageAccumulator, ThinkingThenText) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(ThinkingStartEvent{0});
    acc.apply(ThinkingDeltaEvent{0, "hmm"});
    acc.apply(ThinkingEndEvent{0, "hmm"});
    acc.apply(TextStartEvent{1});
    acc.apply(TextDeltaEvent{1, "ok"});
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{ThinkingContent{"hmm"}, TextContent{"ok"}}));
}

TEST(MessageAccumulator, ToolCallArgumentsArePartiallyParsed) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(ToolCallStartEvent{0, "call_1", "read"});
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{ToolCall{"call_1", "read", pi::json::object_value()}}));
    acc.apply(ToolCallDeltaEvent{0, R"({"path":"src/ma)"});
    ASSERT_EQ(acc.message().content.size(), 1u);
    EXPECT_EQ(s::get<ToolCall>(acc.message().content[0]).arguments, obj("path", "src/ma"));
    acc.apply(ToolCallDeltaEvent{0, R"(in.cpp"})"});
    EXPECT_EQ(s::get<ToolCall>(acc.message().content[0]).arguments, obj("path", "src/main.cpp"));
}

TEST(MessageAccumulator, ToolCallEndReplacesTheBlock) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(ToolCallStartEvent{0, "call_1", "read"});
    acc.apply(ToolCallDeltaEvent{0, R"({"pa)"});
    ToolCall final_call{"call_1", "read", obj("path", "a.txt")};
    acc.apply(ToolCallEndEvent{0, final_call});
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{final_call}));
}

TEST(MessageAccumulator, SecondToolCallKeepsItsOwnArguments) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(ToolCallStartEvent{0, "a", "ls"});
    acc.apply(ToolCallDeltaEvent{0, R"({"path":"x"})"});
    acc.apply(ToolCallEndEvent{0, ToolCall{"a", "ls", obj("path", "x")}});
    acc.apply(ToolCallStartEvent{1, "b", "read"});
    acc.apply(ToolCallDeltaEvent{1, R"({"path":"y)"});
    ASSERT_EQ(acc.message().content.size(), 2u);
    EXPECT_EQ(s::get<ToolCall>(acc.message().content[0]).arguments, obj("path", "x"));
    EXPECT_EQ(s::get<ToolCall>(acc.message().content[1]).arguments, obj("path", "y"));
}

TEST(MessageAccumulator, DoneReplacesTheWholeMessage) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(TextStartEvent{0});
    acc.apply(TextDeltaEvent{0, "partial"});
    AssistantMessage final_msg = initial();
    final_msg.content = {TextContent{"final"}};
    final_msg.stop_reason = StopReason::stop;
    acc.apply(DoneEvent{StopReason::stop, final_msg});
    EXPECT_EQ(acc.message(), final_msg);
}

TEST(MessageAccumulator, ErrorReplacesTheWholeMessage) {
    MessageAccumulator acc{initial()};
    AssistantMessage failed = initial();
    failed.stop_reason = StopReason::aborted;
    failed.error_message = "request aborted";
    acc.apply(ErrorEvent{StopReason::aborted, failed});
    EXPECT_EQ(acc.message(), failed);
}

TEST(MessageAccumulator, MismatchedContentIndexIsIgnored) {
    MessageAccumulator acc{initial()};
    acc.apply(StartEvent{});
    acc.apply(TextStartEvent{0});
    acc.apply(TextDeltaEvent{0, "a"});
    acc.apply(TextStartEvent{5});         // not content.size()
    acc.apply(TextDeltaEvent{3, "x"});    // no such block
    acc.apply(ThinkingDeltaEvent{0, "x"}); // block 0 is text, not thinking
    acc.apply(ToolCallDeltaEvent{0, "{"}); // block 0 is not a tool call
    EXPECT_EQ(acc.message().content, (vec<AssistantContent>{TextContent{"a"}}));
}
