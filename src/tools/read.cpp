#include <tools/read.h>

namespace pi::tools {

// TODO(M5): implement (see header).

json::Value read_tool_schema() {
  return json::object_value();
}

str read_tool_description() {
  return {};
}

ReadArgs parse_read_args(const json::Value& args) {
  (void)args;
  return {};
}

s::expected<agent::ToolResult, str> read_file(const ReadArgs& args, strv cwd, util::CancelToken cancel) {
  (void)args; (void)cwd; (void)cancel;
  return s::unexpected(str("not implemented"));
}

agent::AgentTool make_read_tool(str cwd) {
  (void)cwd;
  return {};
}

}  // namespace pi::tools
