#include <modes/repl_mode.h>

#include <modes/print_mode.h>
#include <util/strings.h>

namespace pi::modes {

ReplLine parse_repl_line(strv line) {
  strv trimmed = util::trim(line);

  if (trimmed.size() == 0) return {};

  if (not util::starts_with(trimmed, "/"))
    return {ReplLineKind::Prompt, (str)trimmed};

  // The command word runs up to the first whitespace; arguments are ignored.
  strv word = trimmed.substr(0, trimmed.find_first_of(" \t\r\n\v\f"));

  if (word == "/quit" or word == "/exit") return {ReplLineKind::Quit, ""};
  if (word == "/clear")                   return {ReplLineKind::Clear, ""};
  if (word == "/models")                  return {ReplLineKind::Models, ""};
  return {ReplLineKind::Unknown, (str)word};
}

str format_model_list(const vec<ai::Model>& models, strv current_id) {
  if (models.size() == 0) return "no models available\n";

  str ret;
  for (const ai::Model& model : models){
    ret += s::format("{} {}\n", model.id == current_id ? "*" : " ", model.id);
  }
  return ret;
}

// TODO(M5): implement (see header).
str format_tool_start(strv name, const json::Value& args) {
  (void)name; (void)args;
  return {};
}

str format_tool_end(strv name, const agent::ToolResult& result) {
  (void)name; (void)result;
  return {};
}

int run_repl_mode(
    ai::Provider& provider,
    const ai::Model& model,
    strv system_prompt,
    const ai::StreamOptions& stream_options,
    const ReplOptions& options,
    s::istream& in,
    s::ostream& out,
    s::ostream& err,
    util::CancelToken cancel
){
  // TODO(M5): when options.tools is set, run prompts through
  // agent::run_agent_loop instead of print_reply (see header).
  vec<ai::Message> conversation;
  for (;;){
    out << options.prompt << s::flush;
    str line;
    if (not s::getline(in, line)) { out << '\n'; return 0; }
    ReplLine r = parse_repl_line(line);
    switch (r.kind){
    break; case ReplLineKind::Prompt: {
      conversation.push_back(ai::UserMessage{vec<ai::UserContent>{ai::TextContent{r.text}}, ai::now_ms()});
      PrintedReply reply = print_reply(
          provider,
          model,
          ai::Context{(str)system_prompt, conversation, {}},
          stream_options,
          PrintOptions{options.show_thinking, options.show_usage},
          out,
          err,
          cancel
      );
      if (reply.code == 130) return 130;
      // Any failure drops the unanswered UserMessage so the history stays clean.
      if (reply.code == 0) conversation.push_back(reply.message);
      else                 conversation.pop_back();
    }
    break; case ReplLineKind::Models:
      out << format_model_list(provider.models(), model.id) << s::flush;
    break; case ReplLineKind::Clear:
      conversation.clear();
      err << "context cleared\n" << s::flush;
    break; case ReplLineKind::Quit:
      return 0;
    break; case ReplLineKind::Empty:; // do nothing
    break; case ReplLineKind::Unknown:
      err << s::format("unknown command: {} (try /models, /clear, /quit)\n", r.text) << s::flush;
    }
  }
}

}  // namespace pi::modes
