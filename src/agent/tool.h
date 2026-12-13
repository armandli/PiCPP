#ifndef AGENT_TOOL_H
#define AGENT_TOOL_H

#include <functional>
#include <string>
#include <vector>

#include <ai/types.h>
#include <json/value.h>
#include <util/aliases.h>
#include <util/cancel.h>

// A tool the agent can execute (Pi v1.5.0: AgentTool / AgentToolResult in
// agent/src/types.ts).  The LLM only ever sees its ai::Tool declaration
// (to_llm_tool); the rest is for the runtime and the UI.

namespace pi::agent {

// What a tool returns (Pi: AgentToolResult).  `content` goes to the model;
// `details` (JSON null = none) is for the UI and logs.  is_error marks a
// failure the model should see as one; throwing from execute() is the other
// way to fail, and the loop turns the exception into an error result.
//
// Not ported yet: structuredContent / outputSchema (codemode, M17), usage, and
// terminate (M8, with the early-termination rule).
struct ToolResult {
  vec<ai::UserContent> content;
  json::Value          details;
  bool                 is_error = false;

  bool operator==(const ToolResult&) const = default;
};

// Streams a partial result while a tool runs (bash output, M6).  The loop turns
// each call into a tool_execution_update event.  Calls after execute() returns
// are ignored.
using ToolUpdateFn = s::function<void(const ToolResult& partial)>;

// execute(tool_call_id, args, cancel, on_update).  `args` are validated and
// coerced against `parameters` (and prepare_arguments, if set, ran first).
// Throw on failure, or return is_error = true; never only describe the failure
// in `content`.  Honour `cancel`: Pi's tools fail with "Operation aborted".
using ToolExecuteFn = s::function<ToolResult(
    strv tool_call_id,
    const json::Value& args,
    util::CancelToken cancel,
    const ToolUpdateFn& on_update)>;

// Pi: AgentTool.  Plain data plus callbacks, so tests and extensions can build
// one inline.  execute must be set; prepare_arguments is optional.
struct AgentTool {
  str           name;
  str           label;        // human-readable, for the UI
  str           description;
  json::Value   parameters = json::object_value();  // JSON Schema of the arguments
  ToolExecuteFn execute;
  // Optional compatibility shim run on the raw arguments before validation
  // (Pi: prepareArguments).  M6's edit tool uses it to accept legacy shapes.
  s::function<json::Value(const json::Value& raw_args)> prepare_arguments;
};

// The declaration sent to the model: {name, description, parameters}
// (Pi: toToolDeclaration).
// TODO(M5): stubs below live in tool.cpp; tested in test/agent/tool_test.cpp.
ai::Tool to_llm_tool(const AgentTool& tool);

// Pi's createErrorToolResult: content = [TextContent{message}], details = {}
// (an empty object), is_error = true.
ToolResult error_tool_result(str message);

// content = [TextContent{text}], the given details, is_error = false.
ToolResult text_tool_result(str text, json::Value details = {});

}  // namespace pi::agent

#endif  // AGENT_TOOL_H
