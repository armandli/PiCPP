#include <agent/tool.h>

namespace pi::agent {

// TODO(M5): implement (see header).

ai::Tool to_llm_tool(const AgentTool& tool) {
  (void)tool;
  return {};
}

ToolResult error_tool_result(str message) {
  (void)message;
  return {};
}

ToolResult text_tool_result(str text, json::Value details) {
  (void)text; (void)details;
  return {};
}

}  // namespace pi::agent
