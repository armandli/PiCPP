#include <modes/dispatch.h>

#include <ai/providers/faux.h>
#include <ai/providers/openai_completions.h>
#include <http/curl_client.h>
#include <modes/print_mode.h>
#include <modes/repl_mode.h>

namespace pi::modes {

uptr<ai::Provider> make_provider(const CliArgs& args) {
  if (args.model.has_value() and (*args.model).provider == "ollama"){
    ai::providers::OpenAiCompletionsOptions options;
    options.provider_id = (*args.model).provider;
    options.base_url = ollama_base_url(args);
    return s::make_unique<ai::providers::OpenAiCompletionsProvider>(
        s::make_shared<http::CurlClient>(http::CurlOptions{}), s::move(options));
  }
  if (args.model.has_value() and (*args.model).provider == "faux"){
    return s::make_unique<ai::providers::FauxProvider>(ai::providers::FauxOptions{0, (*args.model).provider});
  }
  return nullptr;
}

str ollama_base_url(const CliArgs& args) {
  strv url = args.ollama_url;
  if (url.ends_with('/'))
    url.remove_suffix(1);
  return str(url) + "/v1";
}

opt<ai::Model> resolve_model(const CliArgs& args) {
  if (args.model.has_value() and (*args.model).provider == "ollama"){
    return ai::providers::make_ollama_model((*args.model).id, ollama_base_url(args));
  }
  if (args.model.has_value() and (*args.model).provider == "faux"){
    ai::providers::FauxProvider p;
    ai::Model model = p.models()[0];
    model.id = (*args.model).id;
    return model;
  }
  return s::nullopt;
}

int dispatch(
    const CliArgs& args,
    s::istream& in,
    s::ostream& out,
    s::ostream& err,
    util::CancelToken cancel
){
  if (not args.model.has_value()){
    err << "no model: pass --model <provider>/<id> or set PI_MODEL\n" << s::flush;
    return 2;
  }

  uptr<ai::Provider> provider = make_provider(args);
  opt<ai::Model> model = resolve_model(args);
  if (provider == nullptr or not model.has_value()){
    err << s::format("unknown provider \"{}\"\n", (*args.model).provider) << s::flush;
    return 2;
  }

  ai::StreamOptions so;
  so.max_tokens = args.max_tokens;

  if (args.print_prompt.has_value()){
    ai::Context context = make_print_context(*args.print_prompt, args.system_prompt);
    PrintOptions po{.show_thinking = args.show_thinking};
    return run_print_mode(*provider, *model, context, so, po, out, err, cancel);
  }

  // TODO(M5): register tools::make_read_tool / make_ls_tool (cwd =
  // s::filesystem::current_path()) into an agent::ToolRegistry, keep the
  // Subscriptions alive for the session, and pass it as ReplOptions::tools.
  ReplOptions ro{.show_thinking = args.show_thinking};
  return run_repl_mode(*provider, *model, args.system_prompt, so, ro, in, out, err, cancel);
}

}  // namespace pi::modes
