#include <agent/context.h>

namespace pi::agent {

// TODO(M5): implement (see header).

const ai::Message* as_llm_message(const AgentMessage& message) {
  (void)message;
  return nullptr;
}

bool is_system_message(const AgentMessage& message) {
  (void)message;
  return false;
}

vec<ai::Message> default_convert_to_llm(const vec<AgentMessage>& messages) {
  (void)messages;
  return {};
}

}  // namespace pi::agent
