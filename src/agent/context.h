#ifndef AGENT_CONTEXT_H
#define AGENT_CONTEXT_H

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include <ai/types.h>
#include <json/value.h>
#include <util/aliases.h>

// What the agent loop works on (Pi v1.5.0: AgentMessage / AgentContext in
// agent/src/types.ts).  The loop keeps AgentMessages throughout and converts to
// ai::Messages only at the provider boundary (AgentLoopConfig::convert_to_llm).

namespace pi::agent {

struct ToolRegistry;

// An app-defined message that is not an LLM message (Pi: CustomAgentMessages,
// extended by declaration merging).  The coding layer adds bashExecution,
// compactionSummary, branchSummary and custom in M10–M17; until then the role
// names the kind and `data` holds its fields.  convert_to_llm decides whether
// the model sees it.
struct CustomMessage {
  str         role;
  json::Value data = json::object_value();
  int64_t     timestamp = 0;

  bool operator==(const CustomMessage&) const = default;
};

using AgentMessage = s::variant<ai::Message, CustomMessage>;

// Pi: AgentContext.  `messages` is the transcript (system messages carry the
// prompt and the declared tools); `tools` is what can actually be executed,
// looked up per call.  nullptr = no tools.  Not owned: the registry outlives
// the run.
struct AgentContext {
  vec<AgentMessage>   messages;
  const ToolRegistry* tools = nullptr;
};

// The ai::Message inside `message`, or nullptr for a CustomMessage.
// TODO(M5): stubs below live in context.cpp; tested in test/agent/loop_test.cpp.
const ai::Message* as_llm_message(const AgentMessage& message);

// True when `message` is an ai::SystemMessage.
bool is_system_message(const AgentMessage& message);

// The Agent's default convert_to_llm: every ai::Message in order; custom
// messages dropped.
vec<ai::Message> default_convert_to_llm(const vec<AgentMessage>& messages);

}  // namespace pi::agent

#endif  // AGENT_CONTEXT_H
