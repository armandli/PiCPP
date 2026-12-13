#include <tools/ls.h>

namespace pi::tools {

// TODO(M5): implement (see header).

json::Value ls_tool_schema() {
  return json::object_value();
}

str ls_tool_description() {
  return {};
}

LsArgs parse_ls_args(const json::Value& args) {
  (void)args;
  return {};
}

s::expected<agent::ToolResult, str> list_directory(const LsArgs& args, strv cwd, util::CancelToken cancel) {
  (void)args; (void)cwd; (void)cancel;
  return s::unexpected(str("not implemented"));
}

agent::AgentTool make_ls_tool(str cwd) {
  (void)cwd;
  return {};
}

}  // namespace pi::tools
