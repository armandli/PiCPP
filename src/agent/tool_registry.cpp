#include <agent/tool_registry.h>

namespace pi::agent {

// TODO(M5): implement (see header).

util::Subscription ToolRegistry::add(AgentTool tool) {
  (void)tool; (void)mNextId;
  return {};
}

sptr<const AgentTool> ToolRegistry::find(strv name) const {
  (void)name;
  return nullptr;
}

vec<sptr<const AgentTool>> ToolRegistry::tools() const {
  return {};
}

vec<ai::Tool> ToolRegistry::definitions() const {
  return {};
}

s::size_t ToolRegistry::size() const {
  return 0;
}

void ToolRegistry::remove(uint64_t id) {
  (void)id;
}

}  // namespace pi::agent
