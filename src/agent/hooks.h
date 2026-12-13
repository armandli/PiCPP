#ifndef AGENT_HOOKS_H
#define AGENT_HOOKS_H

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <agent/context.h>
#include <agent/tool.h>
#include <ai/types.h>
#include <json/value.h>
#include <util/aliases.h>
#include <util/cancel.h>
#include <util/subscription.h>

// before_tool_call / after_tool_call as handler chains (Pi v1.5.0:
// AgentLoopConfig.beforeToolCall / afterToolCall in agent/src/types.ts, with
// the composition rules of coding-agent/docs/extensions.md, "Handler
// Composition").  Pi's agent core takes one callback each; its extension
// runner chains every extension's handler into that callback.  PiCPP keeps the
// chain here so built-in code and M17's extensions register the same way.

namespace pi::agent {

// Pi: BeforeToolCallContext.  `args` are the validated arguments; a handler may
// change them in place, and later handlers and the tool see the change.
struct BeforeToolCallContext {
  const ai::AssistantMessage& assistant_message;
  const ai::ToolCall&         tool_call;  // raw, as in the transcript
  json::Value&                args;
  const AgentContext&         context;
};

// Pi: BeforeToolCallResult.  block = true stops the call; the model gets an
// error result with `reason` (or "Tool execution was blocked" when empty).
// `terminate` arrives with M8.
struct BeforeToolCallResult {
  bool block = false;
  str  reason;

  bool operator==(const BeforeToolCallResult&) const = default;
};

// Pi: AfterToolCallContext.  `result` is the current result: the executed one
// for the first handler, the previous handler's output for later ones.
struct AfterToolCallContext {
  const ai::AssistantMessage& assistant_message;
  const ai::ToolCall&         tool_call;
  const json::Value&          args;
  const ToolResult&           result;
  const AgentContext&         context;
};

// Pi: AfterToolCallResult.  Field-by-field override, no deep merge: each set
// field replaces the result's, unset fields keep it.
struct AfterToolCallResult {
  opt<vec<ai::UserContent>> content;
  opt<json::Value>          details;
  opt<bool>                 is_error;

  bool operator==(const AfterToolCallResult&) const = default;
};

// nullopt = "no opinion".  Handlers may throw; see run_before / run_after.
using BeforeToolCallHandler =
    s::function<opt<BeforeToolCallResult>(BeforeToolCallContext& context, util::CancelToken cancel)>;
using AfterToolCallHandler =
    s::function<opt<AfterToolCallResult>(const AfterToolCallContext& context, util::CancelToken cancel)>;

// Ordered handler lists.  Registration order is run order; a Subscription
// removes its handler.  Thread-safe like ToolRegistry; the run methods call
// handlers on a snapshot, so a handler may (un)register others without
// deadlocking; the change applies to the next call.
//
// TODO(M5): every member below is a stub (see hooks.cpp); the contract here is
// what test/agent/hooks_test.cpp checks.
struct ToolHooks {
  ToolHooks() = default;
  ToolHooks(const ToolHooks&)            = delete;
  ToolHooks& operator=(const ToolHooks&) = delete;

  [[nodiscard]] util::Subscription on_before_tool_call(BeforeToolCallHandler handler);
  [[nodiscard]] util::Subscription on_after_tool_call(AfterToolCallHandler handler);

  // A gate, failing closed: run handlers in order until one returns
  // block = true, and return that result (later handlers don't run).
  // A handler that throws counts as a block whose reason is the exception's
  // what() ("unknown error" for non-std exceptions).  No handler blocked →
  // nullopt.
  opt<BeforeToolCallResult> run_before(BeforeToolCallContext& context, util::CancelToken cancel) const;

  // A chained transformation: each handler sees the result as merged so far,
  // and its override is merged in (AfterToolCallResult).  A handler that
  // throws replaces the result with error_tool_result(what()) and stops the
  // chain (Pi: an afterToolCall error becomes the result).
  ToolResult run_after(const AfterToolCallContext& context, util::CancelToken cancel) const;

  bool empty() const;

private:
  template <typename F> struct Handler {
    uint64_t id = 0;
    F        fn;
  };

  mutable s::mutex                   mMutex;
  vec<Handler<BeforeToolCallHandler>> mBefore;
  vec<Handler<AfterToolCallHandler>>  mAfter;
  uint64_t                           mNextId = 1;
};

}  // namespace pi::agent

#endif  // AGENT_HOOKS_H
