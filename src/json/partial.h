#ifndef JSON_PARTIAL_H
#define JSON_PARTIAL_H

#include <expected>
#include <string>

#include <json/parse.h>
#include <json/value.h>
#include <util/aliases.h>

// Lenient JSON for tool-call arguments (Pi v1.5.0: ai/src/utils/json-parse.ts,
// which uses the `partial-json` npm package for the incomplete case).
//
// Two situations:
//  - while a tool call streams, its arguments text is an unfinished prefix such
//    as {"path":"src/ma.  parse_streaming_json shows what has arrived so far.
//  - once the call is finished, parse_tool_call_arguments parses the complete
//    text.  Malformed text is not a stream error in Pi v1.5.0: the call keeps
//    `{}` arguments plus an error the agent loop reports back to the model.
//
// TODO(M5): every function below is a stub (see partial.cpp); the contracts
// here are what test/json/partial_test.cpp checks.

namespace pi::json {

// Pi's repairJson: fixes two mistakes models make inside string literals, and
// leaves everything outside strings untouched:
//  - a raw control character (U+0000–U+001F) is escaped: \b \f \n \r \t, else
//    \u00XX (lowercase hex)
//  - a backslash before a character that can't follow one (anything but
//    " \ / b f n r t, or u + 4 hex digits) is doubled; so is a backslash at the
//    very end of the input
// "Inside a string" starts at any '"' outside a string and ends at the next
// unescaped '"'.
str repair_json(strv text);

// Pi's parseJsonWithRepair: parse(text); if that fails and
// repair_json(text) != text, parse(repair_json(text)); otherwise the first
// error.
s::expected<Value, ParseError> parse_json_with_repair(strv text);

// What a finished tool call's arguments text becomes (Pi: parseToolCallArguments).
struct ToolCallArguments {
  Value arguments = object_value();
  str   error;  // empty when the text was fine (Pi: argumentsError)

  bool operator==(const ToolCallArguments&) const = default;
};

// Pi's parseToolCallArguments:
//  - blank text (empty or only whitespace) → {} with no error
//  - parse_json_with_repair(text) is a JSON object → it, no error
//  - otherwise {} and an error:
//      not JSON:      "<parse error message>\n\nReceived arguments:\n<text>"
//      not an object: "Tool arguments must be a JSON object\n\nReceived arguments:\n<text>"
//    (null, arrays, strings and numbers are "not an object", as in Pi)
// The parse error message is json::parse's, not JavaScript's.
ToolCallArguments parse_tool_call_arguments(strv text);

// Pi's parseStreamingJson: never fails, always returns *something* usable for
// display while arguments stream in.
//  - blank text → {}
//  - parse_json_with_repair(text) succeeds → that value
//  - else parse the longest usable prefix, closing whatever is open:
//      * an unterminated string keeps what it has: {"a":"hel → {"a":"hel"}
//        (a trailing lone backslash or partial \uXXXX escape is dropped)
//      * open arrays / objects are closed: [1,[2 → [1,[2]]
//      * a number keeps its digits so far: {"n":12 → {"n":12}; a bare "-" or
//        "1." / "1e" is cut back to the last valid number, or dropped
//      * an object member without a complete value is dropped:
//        {"a":1,"b → {"a":1};  {"a":1,"b": → {"a":1};  {"a":tr → {}
//        (partial-json's Allow.ALL completes "tr" to true; this port drops
//        incomplete literals instead: a documented divergence, harmless for
//        display)
//      * a trailing comma is ignored: [1, → [1]
//  - nothing usable (e.g. "}" or "x") → {}
// The same prefix rule applied to repair_json(text) is tried before giving up.
Value parse_streaming_json(strv text);

}  // namespace pi::json

#endif  // JSON_PARTIAL_H
