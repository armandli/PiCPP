#ifndef AGENT_EVENTS_H
#define AGENT_EVENTS_H

#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <vector>

#include <agent/context.h>
#include <agent/tool.h>
#include <ai/events.h>
#include <ai/types.h>
#include <json/value.h>
#include <util/aliases.h>

// What the agent loop reports while it runs (Pi v1.5.0: AgentEvent in
// agent/src/types.ts).  Every UI (REPL, TUI, json mode) is driven by these.
//
// A run with one tool call looks like:
//
//   agent_start
//   turn_start
//     message_start/end   (system: tool declarations, when the tools changed)
//     message_start/end   (each prompt message)
//     message_start  message_update*  message_end      (assistant)
//     tool_execution_start  tool_execution_update*  tool_execution_end
//     message_start/end   (the tool result)
//   turn_end
//   turn_start
//     message_start  message_update*  message_end      (assistant, final answer)
//   turn_end
//   agent_end
//
// Names match Pi's `type` tags (agent_event_type).

namespace pi::agent {

struct AgentStartEvent {
  bool operator==(const AgentStartEvent&) const = default;
};

// The last event of a run.  `messages`: every message this run added (prompts
// included), the same list run_agent_loop returns.
struct AgentEndEvent {
  vec<AgentMessage> messages;
  bool operator==(const AgentEndEvent&) const = default;
};

// A turn is one assistant response plus its tool calls and results.
struct TurnStartEvent {
  bool operator==(const TurnStartEvent&) const = default;
};
struct TurnEndEvent {
  ai::AssistantMessage          message;
  vec<ai::ToolResultMessage>    tool_results;
  bool operator==(const TurnEndEvent&) const = default;
};

// For every message the run adds: system, user, assistant, tool result, custom.
struct MessageStartEvent {
  AgentMessage message;
  bool operator==(const MessageStartEvent&) const = default;
};
// Assistant messages only, once per non-terminal stream event.  `message` is
// the partial message after applying `event` (ai::MessageAccumulator).
struct MessageUpdateEvent {
  ai::AssistantMessage      message;
  ai::AssistantMessageEvent event;
  bool operator==(const MessageUpdateEvent&) const = default;
};
struct MessageEndEvent {
  AgentMessage message;
  bool operator==(const MessageEndEvent&) const = default;
};

// `args` are the tool call's raw arguments (as the model sent them).
struct ToolExecutionStartEvent {
  str         tool_call_id;
  str         tool_name;
  json::Value args;
  bool operator==(const ToolExecutionStartEvent&) const = default;
};
struct ToolExecutionUpdateEvent {
  str         tool_call_id;
  str         tool_name;
  json::Value args;
  ToolResult  partial_result;
  bool operator==(const ToolExecutionUpdateEvent&) const = default;
};
// `result` is final (after after_tool_call hooks); result.is_error is Pi's
// isError.  duration_ms: how long execute() took, unset when the tool never
// ran (unknown tool, invalid arguments, blocked).
struct ToolExecutionEndEvent {
  str          tool_call_id;
  str          tool_name;
  ToolResult   result;
  opt<int64_t> duration_ms;
  bool operator==(const ToolExecutionEndEvent&) const = default;
};

using AgentEvent = s::variant<
    AgentStartEvent, AgentEndEvent,
    TurnStartEvent, TurnEndEvent,
    MessageStartEvent, MessageUpdateEvent, MessageEndEvent,
    ToolExecutionStartEvent, ToolExecutionUpdateEvent, ToolExecutionEndEvent>;

// Receives events synchronously, on the thread running the loop.
using AgentEventSink = s::function<void(const AgentEvent& event)>;

// "agent_start", "agent_end", "turn_start", "turn_end", "message_start",
// "message_update", "message_end", "tool_execution_start",
// "tool_execution_update", "tool_execution_end".
// TODO(M5): stub in events.cpp; tested in test/agent/loop_test.cpp.
strv agent_event_type(const AgentEvent& event);

}  // namespace pi::agent

#endif  // AGENT_EVENTS_H
