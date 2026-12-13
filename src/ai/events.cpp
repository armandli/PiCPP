#include <ai/events.h>

#include <util/language.h>

namespace pi::ai {

bool is_terminal(const AssistantMessageEvent& event) {
  return s::holds_alternative<DoneEvent>(event) or
         s::holds_alternative<ErrorEvent>(event);
}

strv event_type(const AssistantMessageEvent& event) {
  return s::visit(util::Overloaded {
    [](const StartEvent&) -> strv { return "start"; },
    [](const TextStartEvent&) -> strv { return "text_start"; },
    [](const TextDeltaEvent&) -> strv { return "text_delta"; },
    [](const TextEndEvent&) -> strv { return "text_end"; },
    [](const ThinkingStartEvent&) -> strv { return "thinking_start"; },
    [](const ThinkingDeltaEvent&) -> strv { return "thinking_delta"; },
    [](const ThinkingEndEvent&) -> strv { return "thinking_end"; },
    [](const ToolCallStartEvent&) -> strv { return "toolcall_start"; },
    [](const ToolCallDeltaEvent&) -> strv { return "toolcall_delta"; },
    [](const ToolCallEndEvent&) -> strv { return "toolcall_end"; },
    [](const DoneEvent&) -> strv { return "done"; },
    [](const ErrorEvent&) -> strv { return "error"; },
  }, event);
}

// TODO(M5): implement MessageAccumulator (see header).

MessageAccumulator::MessageAccumulator(AssistantMessage initial)
  : mMessage(s::move(initial)) {}

void MessageAccumulator::apply(const AssistantMessageEvent& event) {
  (void)event;
}

const AssistantMessage& MessageAccumulator::message() const {
  return mMessage;
}

}  // namespace pi::ai
