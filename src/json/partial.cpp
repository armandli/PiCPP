#include <json/partial.h>

namespace pi::json {

// TODO(M5): implement (see header).

str repair_json(strv text) {
  return str(text);
}

s::expected<Value, ParseError> parse_json_with_repair(strv text) {
  return parse(text);
}

ToolCallArguments parse_tool_call_arguments(strv text) {
  (void)text;
  return {};
}

Value parse_streaming_json(strv text) {
  (void)text;
  return object_value();
}

}  // namespace pi::json
