#include <ai/validation.h>

namespace pi::ai {

// TODO(M5): implement (see header).

str format_validation_path(strv pointer) {
  return str(pointer);
}

s::expected<json::Value, str> validate_tool_arguments(const Tool& tool, const ToolCall& call) {
  (void)tool;
  return call.arguments;
}

}  // namespace pi::ai
