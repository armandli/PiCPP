#ifndef AGENT_LOOP_H
#define AGENT_LOOP_H

#include <functional>
#include <string>
#include <vector>

#include <agent/context.h>
#include <agent/events.h>
#include <agent/hooks.h>
#include <agent/tool.h>
#include <ai/provider.h>
#include <ai/types.h>
#include <util/aliases.h>
#include <util/cancel.h>

// The agent loop: stream an assistant response, run its tool calls, append the
// results, repeat until the model stops calling tools (Pi v1.5.0:
// agent/src/agent-loop.ts, runAgentLoop / runLoop / streamAssistantResponse /
// executeToolCallsSequential / prepareToolCall / finalizeExecutedToolCall).
//
// M5 ports the sequential path.  Parallel tool execution, steering and
// follow-up queues, finishTurn, prepareRequest, continue-from-context and the
// early-termination hint arrive in M8; thinking levels in M16.
//
// TODO(M5): every function below is a stub (see loop.cpp); the contract here is
// what test/agent/loop_test.cpp checks.

namespace pi::agent {

// AgentMessage[] → the ai::Messages sent to the provider (Pi: convertToLlm).
// Must not throw.
using ConvertToLlmFn = s::function<vec<ai::Message>(const vec<AgentMessage>& messages)>;

// Rewrites the transcript before convert_to_llm, for each request
// (Pi: transformContext): pruning, injecting context.  The result is only sent,
// never stored back into AgentContext::messages.  Must not throw.
using TransformContextFn =
    s::function<vec<AgentMessage>(vec<AgentMessage> messages, util::CancelToken cancel)>;

// The API key for a provider id, resolved before *every* request because keys
// can expire during long tool runs (Pi: getApiKey).  nullopt / "" → keep
// AgentLoopConfig::stream_options.api_key.  Must not throw.
using GetApiKeyFn = s::function<opt<str>(strv provider)>;

// Pi: AgentTurnContext / PrepareNextTurnContext.
struct TurnContext {
  const ai::AssistantMessage&       message;
  const vec<ai::ToolResultMessage>& tool_results;
  const AgentContext&               context;       // after this turn's messages were appended
  const vec<AgentMessage>&          new_messages;  // what the run would return if it ended now
};

// Pi: AgentLoopTurnUpdate (thinking level: M16).  Set fields replace the
// runtime state for the next request and the rest of the run.
struct TurnUpdate {
  opt<vec<AgentMessage>> messages;  // appended (with message_start/end) before the next request
  opt<ai::Model>         model;
};

// Called after turn_end when the loop will continue, before the next
// turn_start (Pi: prepareNextTurn).  nullopt = keep going unchanged.
using PrepareNextTurnFn = s::function<opt<TurnUpdate>(const TurnContext& turn)>;

// Pi: AgentLoopConfig (the parts M5 needs).
struct AgentLoopConfig {
  ai::Model          model;
  ai::StreamOptions  stream_options;
  ConvertToLlmFn     convert_to_llm;      // empty → default_convert_to_llm
  TransformContextFn transform_context;   // optional
  GetApiKeyFn        get_api_key;         // optional
  PrepareNextTurnFn  prepare_next_turn;   // optional
  const ToolHooks*   hooks = nullptr;     // optional; not owned
  // TODO(M8): tool_execution (sequential | parallel, Pi's default parallel),
  // get_steering_messages, get_follow_up_messages, finish_turn, prepare_request.
};

// Pi's declareToolChanges.  `context.tools` is what the runtime can execute;
// the transcript's system messages declare what the model may call.  Returns
// `pending` with the difference declared:
//  - target = context.tools->definitions() ({} when tools is nullptr);
//    current = ai::get_current_tools(context.messages + pending, as ai::Messages)
//  - if `pending` holds a SystemMessage (the last one if several): its
//    tools_added / tools_removed are replaced by
//    ai::get_tool_state_changes(current without that message's own tool
//    changes, target).  Returned unchanged when it declared nothing and
//    nothing changed
//  - else, when the tools changed: a new SystemMessage{content "", the
//    changes, timestamp now_ms()} is inserted before the first non-system
//    pending message (at the end if there is none)
//  - else `pending` unchanged
vec<AgentMessage> declare_tool_changes(const AgentContext& context, vec<AgentMessage> pending);

// Pi's runAgentLoop.  Runs on the calling thread; returns when the model stops
// calling tools, or on error / abort.  Every message the run adds is appended
// to context.messages as it happens (the assistant message once it is final),
// and the same list is returned (prompts included) and carried by agent_end.
//
//  1. prompts = declare_tool_changes(context, prompts); emit agent_start,
//     turn_start, then message_start + message_end for each prompt; append them
//  2. each turn: messages = context.messages → transform_context →
//     convert_to_llm; ai::Context{messages = those} (the system prompt and tools
//     travel inside them); api key from get_api_key(model.provider) if it gives
//     one; provider.stream(model, ..., cancel)
//  3. stream events, with an ai::MessageAccumulator started from
//     {api, provider = model.provider, model = model.id, stop_reason pending}:
//     StartEvent → message_start(partial); other non-terminal events →
//     message_update(partial after the event, the event); Done / Error →
//     message_end(final), plus message_start first if no StartEvent came.  The
//     final message is the terminal event's
//  4. stop_reason error or aborted → turn_end{message, {}}, agent_end, return
//  5. tool calls, in content order (none → step 7):
//     - stop_reason length: none is executed (arguments may be cut off); each
//       gets tool_execution_start, then an error result:
//         Tool call "<name>" was not executed: the response hit the output
//         token limit, so its arguments may be truncated. Re-issue the tool
//         call with complete arguments.
//     - otherwise each call, one at a time (run_tool_call below), emitting
//       tool_execution_start, tool_execution_update per on_update, and
//       tool_execution_end
//     - after each call: a ToolResultMessage{id, name, result.content,
//       result.is_error, now_ms(), result.details} gets message_start +
//       message_end and is appended
//     - cancelled after a call → the remaining calls are skipped (no events);
//       the run carries on as Pi does: turn_end, then the next request, which
//       the provider ends with ErrorEvent{aborted} (step 4)
//  6. turn_end{message, the tool results}
//  7. no tool calls → agent_end, return.  Else prepare_next_turn (if set) may
//     swap the model / add messages; turn_start; those messages, run through
//     declare_tool_changes (tools may have changed during the turn), get
//     message_start/end and are appended; back to 2
vec<AgentMessage> run_agent_loop(
    vec<AgentMessage> prompts,
    AgentContext& context,
    const AgentLoopConfig& config,
    ai::Provider& provider,
    const AgentEventSink& emit,
    util::CancelToken cancel);

// One tool call through every step except events and messages (Pi:
// runToolCall / prepareToolCall + executePreparedToolCall +
// finalizeExecutedToolCall).  Never throws; every failure is an is_error result:
//  - no tool of that name in context.tools → "Tool <name> not found"
//  - tool.prepare_arguments (if set), then ai::validate_tool_arguments against
//    to_llm_tool(tool) → its error message on failure
//  - hooks->run_before (if hooks): a block → reason, or
//    "Tool execution was blocked"
//  - cancelled before execution → "Operation aborted"
//  - execute(id, args, cancel, on_update); an exception → its what() (non-std:
//    "unknown error"); duration_ms measured around execute() (steady clock)
//  - hooks->run_after (if hooks) on the executed result
struct ToolCallOutcome {
  ToolResult   result;
  opt<int64_t> duration_ms;  // unset when execute() never ran
};

ToolCallOutcome run_tool_call(
    const ai::ToolCall& call,
    const ai::AssistantMessage& assistant_message,
    const AgentContext& context,
    const ToolHooks* hooks,
    const ToolUpdateFn& on_update,
    util::CancelToken cancel);

}  // namespace pi::agent

#endif  // AGENT_LOOP_H
