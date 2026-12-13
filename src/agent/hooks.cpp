#include <agent/hooks.h>

namespace pi::agent {

// TODO(M5): implement (see header).

util::Subscription ToolHooks::on_before_tool_call(BeforeToolCallHandler handler) {
  (void)handler; (void)mNextId;
  return {};
}

util::Subscription ToolHooks::on_after_tool_call(AfterToolCallHandler handler) {
  (void)handler;
  return {};
}

opt<BeforeToolCallResult> ToolHooks::run_before(BeforeToolCallContext& context, util::CancelToken cancel) const {
  (void)context; (void)cancel;
  return s::nullopt;
}

ToolResult ToolHooks::run_after(const AfterToolCallContext& context, util::CancelToken cancel) const {
  (void)cancel;
  return context.result;
}

bool ToolHooks::empty() const {
  return true;
}

}  // namespace pi::agent
