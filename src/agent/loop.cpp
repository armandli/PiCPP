#include <agent/loop.h>

namespace pi::agent {

// TODO(M5): implement (see header).

vec<AgentMessage> declare_tool_changes(const AgentContext& context, vec<AgentMessage> pending) {
  (void)context;
  return pending;
}

vec<AgentMessage> run_agent_loop(
    vec<AgentMessage> prompts,
    AgentContext& context,
    const AgentLoopConfig& config,
    ai::Provider& provider,
    const AgentEventSink& emit,
    util::CancelToken cancel
){
  (void)prompts; (void)context; (void)config; (void)provider; (void)emit; (void)cancel;
  return {};
}

ToolCallOutcome run_tool_call(
    const ai::ToolCall& call,
    const ai::AssistantMessage& assistant_message,
    const AgentContext& context,
    const ToolHooks* hooks,
    const ToolUpdateFn& on_update,
    util::CancelToken cancel
){
  (void)call; (void)assistant_message; (void)context; (void)hooks; (void)on_update; (void)cancel;
  return {};
}

}  // namespace pi::agent
