#ifndef AI_VALIDATION_H
#define AI_VALIDATION_H

#include <expected>
#include <string>

#include <ai/types.h>
#include <json/schema.h>
#include <json/value.h>
#include <util/aliases.h>

// Tool-call argument validation (Pi v1.5.0: ai/src/utils/validation.ts).  The
// agent loop calls validate_tool_arguments before running a tool; on failure
// the message becomes the error tool result the model sees.
//
// TODO(M5): every function below is a stub (see validation.cpp); the contracts
// here are what test/ai/validation_test.cpp checks.

namespace pi::ai {

// A JSON Pointer as the dotted path the model sees (Pi:
// formatValidationPath): "" → "root"; "/edits/0/oldText" → "edits.0.oldText";
// "~1" → "/" and "~0" → "~" inside segments.
str format_validation_path(strv pointer);

// Pi's validateToolArguments:
//  - call.arguments_error non-empty →
//      "Invalid arguments for tool \"<name>\": <arguments_error>"
//  - else json::coerce_and_validate(tool.parameters, call.arguments): the
//    coerced arguments when valid (call itself is never modified), else
//      Validation failed for tool "<name>":
//        - <format_validation_path(path)>: <message>      (one line per error)
//
//      Received arguments:
//      <json::to_json_pretty(call.arguments)>
//    i.e. "Validation failed for tool \"<name>\":\n" + lines joined with "\n" +
//    "\n\nReceived arguments:\n" + pretty JSON (the *original* arguments).
s::expected<json::Value, str> validate_tool_arguments(const Tool& tool, const ToolCall& call);

}  // namespace pi::ai

#endif  // AI_VALIDATION_H
