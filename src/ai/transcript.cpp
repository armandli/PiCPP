#include <ai/transcript.h>

namespace pi::ai {

opt<SystemMessage> create_initial_system_message(strv system_prompt, const vec<Tool>& tools) {
  if (system_prompt.empty() and tools.size() == 0)
    return s::nullopt;
  SystemMessage ret;
  ret.content = system_prompt;
  ret.tools_added = tools;
  return ret;
}

TranscriptContext normalize_context(const Context& context) {
  TranscriptContext ret;
  opt<SystemMessage> ism = create_initial_system_message(context.system_prompt, context.tools);
  if (ism)
    ret.messages.push_back(*ism);
  for (const Message& msg : context.messages)
    ret.messages.push_back(msg);
  return ret;
}

const SystemMessage* get_initial_system_message(const vec<Message>& messages) {
  if (not messages.empty() and s::holds_alternative<SystemMessage>(messages[0]))
    return &s::get<SystemMessage>(messages[0]);
  return nullptr;
}

vec<Tool> get_current_tools(const vec<Message>& messages) {
  vec<Tool> ret;
  for (const Message& msg : messages){
    if (s::holds_alternative<SystemMessage>(msg)){
      const SystemMessage& sm = s::get<SystemMessage>(msg);
      for (const ToolReference& tr : sm.tools_removed)
        for (decltype(s::begin(ret)) it = s::begin(ret); it != s::end(ret); ++it)
          if ((*it).name == tr.name){
            ret.erase(it);
            break;
          }
      for (const Tool& t : sm.tools_added){
        size_t found_idx = -1;
        for (size_t i = 0; i < ret.size(); ++i)
          if (ret[i].name == t.name){
            found_idx = i;
            break;
          }
        if (found_idx == -1UL) ret.push_back(t);
        else                 ret[found_idx] = t;
      }
    }
  }
  return ret;
}

opt<SystemMessage> get_current_system_message(const vec<Message>& messages) {
  SystemMessage ret;
  bool seen = false;
  for (const Message& m : messages)
    if (s::holds_alternative<SystemMessage>(m)){
      const SystemMessage& sm = s::get<SystemMessage>(m);
      if (not seen)
        ret.timestamp = sm.timestamp;
      if (not sm.content.empty()){
        if (ret.content.empty())
          ret.content = sm.content;
        else
          ret.content = s::format("{}\n\n{}", ret.content, sm.content);
      }
      for (const auto& [sk, sv] : sm.sections){
        if (sv.has_value()){
          bool found = false;
          for (auto& [rk, rv] : ret.sections)
            if (rk == sk){
              rv = sv;
              found = true;
              break;
            }
          if (not found)
            ret.sections.emplace_back(sk, sv);
        } else
          ret.sections.erase(s::remove_if(s::begin(ret.sections), s::end(ret.sections),
            [&sk](s::pair<str, opt<str>>& section){
              return section.first == sk;
            }
          ), s::end(ret.sections));
      }
      seen = true;
    }
  if (seen){
    ret.tools_added = get_current_tools(messages);
    return ret;
  }
  return s::nullopt;
}

str system_message_text(const SystemMessage& message) {
  str ret;
  if (not message.content.empty())
    ret = message.content;
  for (const auto& [sk, sv] : message.sections){
    if (sv.has_value() and not (*sv).empty()){
      if (ret.empty()) ret = *sv;
      else             ret = s::format("{}\n\n{}", ret, *sv);
    }
  }
  return ret;
}

str get_current_system_prompt(const vec<Message>& messages) {
  opt<SystemMessage> sm = get_current_system_message(messages);
  if (not sm.has_value()) return "";
  else                    return system_message_text(*sm);
}

str render_system_message_update(const SystemMessage& message) {
  str ret;
  if (not message.content.empty())
    ret = message.content;
  for (const auto& [sk, sv] : message.sections){
    if (not sv.has_value()){
      if (ret.empty())
        ret = s::format("Removed system prompt section \"{}\".", sk);
      else
        ret = s::format("{}\n\nRemoved system prompt section \"{}\".", ret, sk);
    } else {
      if (ret.empty())
        ret = s::format("Updated system prompt section \"{}\":\n\n{}", sk, *sv);
      else
        ret = s::format("{}\n\nUpdated system prompt section \"{}\":\n\n{}", ret, sk, *sv);
    }
  }
  return ret;
}

TranscriptContext collapse_system_messages(const TranscriptContext& context) {
  TranscriptContext ret;
  opt<SystemMessage> sm = get_current_system_message(context.messages);
  if (sm.has_value())
    ret.messages.push_back(*sm);
  for (const Message& msg : context.messages)
    if (not s::holds_alternative<SystemMessage>(msg))
      ret.messages.push_back(msg);
  return ret;
}

TranscriptContext resolve_transcript(const TranscriptContext& context, bool supports_mid_convo_system_messages) {
  if (supports_mid_convo_system_messages)
    return context;
  else               
    return collapse_system_messages(context);
}

ToolStateChanges get_tool_state_changes(const vec<Tool>& current, const vec<Tool>& target) {
  // TODO(M5): implement (see header).
  (void)current; (void)target;
  return {};
}

}  // namespace pi::ai
