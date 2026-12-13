#ifndef AI_PROVIDERS_OPENAI_COMPLETIONS_H
#define AI_PROVIDERS_OPENAI_COMPLETIONS_H

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <ai/provider.h>
#include <ai/stream_builder.h>
#include <ai/types.h>
#include <http/transport.h>
#include <json/value.h>
#include <util/aliases.h>
#include <util/cancel.h>

// OpenAI chat-completions over SSE, as served by Ollama's /v1 endpoint
// (Pi: ai/src/api/openai-completions.ts — buildParams, convertMessages, the
// stream loop, mapStopReason; PiG: ai/openai.go).  Text + thinking since M3;
// tool calls and tool results in M5 (TODO(M5) items below).

namespace pi::ai::providers {

inline constexpr strv OPENAI_COMPLETIONS_API = "openai-completions";

// Limits for a model when the server doesn't report them: Ollama's /v1 API
// never does.  Configurable per model from models.json in M7.
struct ModelDefaults {
  int64_t context_window = 32768;
  int64_t max_tokens     = 8192;

  bool operator==(const ModelDefaults&) const = default;
};

// A Model for an Ollama-served model id: api "openai-completions", provider
// "ollama", name = id, base_url as given (trailing '/' removed), reasoning true
// (Ollama emits delta.reasoning for thinking models and nothing otherwise),
// context_window / max_tokens from `defaults`, compat = ollama_compat().
Model make_ollama_model(
    str id,
    str base_url = "http://localhost:11434/v1",
    const ModelDefaults& defaults = {});

// The body of GET <base_url>/models (OpenAI's model list, as Ollama serves it):
//   {"object":"list","data":[{"id":"qwen3.8:27b-mlx","object":"model",
//     "created":1794783953,"owned_by":"library"}, ...]}
// Each data[i] with a string "id" → make_ollama_model(id, base_url, defaults),
// in server order; entries without one are skipped.  Embedding models are
// listed too: /v1 doesn't say which models can chat.
// Errors: unparsable JSON → "invalid models response: <parse error>";
// no "data" array → "invalid models response: no data array".
s::expected<vec<Model>, str> parse_models_response(
    strv body,
    strv base_url,
    const ModelDefaults& defaults = {});

// GET <base_url>/models with "Accept: application/json" then `extra_headers`,
// and parse_models_response(...) the body.  `base_url` has no trailing '/'.
// Transport errors: Cancelled → "request aborted"; Status →
// "HTTP <status>: <body>"; others → their message.
s::expected<vec<Model>, str> list_models(
    http::HttpTransport& transport,
    strv base_url,
    const ModelDefaults& defaults,
    const util::CancelToken& cancel,
    const http::HttpHeaders& extra_headers = {});

// The "messages" array (Pi: convertMessages):
//  - system messages come from the resolved transcript (below); the role is
//    {"role":"developer"} when compat.supports_developer_role and
//    model.reasoning, else {"role":"system"}
//  - UserMessage: content is a string when every block is text (joined with
//    "\n"), else an array of {"type":"text","text"} /
//    {"type":"image_url","image_url":{"url":"data:<mime>;base64,<data>"}}
//  - AssistantMessage: {"role":"assistant","content":text_of(message)}; thinking
//    is dropped.
//    TODO(M5): with tool calls, "tool_calls" follows (after "content", which is
//    left out when there is no text):
//      [{"id":<id>,"type":"function",
//        "function":{"name":<name>,"arguments":json::to_json(arguments)}}, ...]
//    The message is skipped only when it has neither text nor tool calls.
//  - TODO(M5): ToolResultMessage → {"role":"tool","content":<text>,
//    "tool_call_id":<tool_call_id>} where <text> is its text blocks joined with
//    "\n", or, when that is blank, "(see attached image)" if it has images,
//    else "(no tool output)".  Images in tool results are not forwarded yet
//    (Pi sends them as a follow-up user message for vision models: M16).
//    Until M5 tool results are skipped.
//
// Built from the transcript, like Pi's convertMessages:
//   TranscriptContext t = resolve_transcript(normalize_context(context),
//                                            model.compat.supports_mid_convo_system_messages);
// then walk t.messages.  A SystemMessage at index 0 → system_message_text(m),
// a later one (only left in place when the model supports it) →
// render_system_message_update(m); either way skipped when the text is empty,
// with the developer/system role choice above.  context.system_prompt and
// context.tools are never read directly.
json::Value convert_messages(const Model& model, const Context& context);

// The full request body (Pi: buildParams), keys in this order:
//   "model", "messages", "stream": true,
//   "stream_options": {"include_usage": true}   (if compat.supports_usage_in_streaming)
//   <compat.max_tokens_field>: options.max_tokens, else model.max_tokens (omitted if neither > 0)
//   "temperature"                              (if options.temperature)
//   TODO(M5): "tools": convert_tools(get_current_tools(<resolved transcript>))
//     when that is non-empty; else "tools": [] when the conversation already
//     has tool calls or tool results (Pi: hasToolHistory; some proxies reject
//     tool history without a tools param); else omitted
json::Value build_request(const Model& model, const Context& context, const StreamOptions& options);

// TODO(M5): the "tools" array (Pi: convertTools):
//   [{"type":"function","function":{"name":..,"description":..,"parameters":..}}, ...]
// in the given order.  Pi adds "strict": false for servers that support strict
// mode; Ollama doesn't, so it is never sent (an OpenAiCompat flag arrives with
// more providers in M15).
json::Value convert_tools(const vec<Tool>& tools);

// finish_reason → StopReason (Pi: mapStopReason): "stop" → stop, "length" →
// length, "tool_calls" / "function_call" → toolUse, anything else → error.
StopReason map_stop_reason(strv finish_reason);

// The chunk's "usage" object → Usage:
//   cache_read   = prompt_tokens_details.cached_tokens (0 if absent)
//   input        = prompt_tokens - cache_read
//   output       = completion_tokens
//   total_tokens = total_tokens if present, else input + output + cache_read
Usage parse_usage(const json::Value& usage);

// Turns SSE `data:` payloads into StreamBuilder calls.  One per request.
//
//  - "[DONE]" → finish with the remembered finish_reason (none → stop)
//  - other payloads are JSON chunks; unparsable JSON →
//    fail(error, "invalid chunk: <parse error>")
//  - {"error":{"message":...}} (servers report mid-stream errors this way) →
//    fail(error, message)
//  - choices[0].delta: "reasoning_content" / "reasoning" / "reasoning_text"
//    (first present, non-empty) → thinking_delta; then "content" → text_delta
//  - choices[0].finish_reason (non-null) is *remembered*, not acted on: the
//    usage chunk (with empty "choices") arrives after it
//  - "usage" (non-null) → set_usage(parse_usage(...))
//  - the first chunk triggers builder.start() if not yet started
//  - TODO(M5): choices[0].delta.tool_calls (after reasoning and content), each
//    entry {"index":i,"id":..,"function":{"name":..,"arguments":".."}}:
//      * the entry belongs to the call with the same "index" if it has one,
//        else to the call with the same "id"; a new call otherwise
//      * a new call → builder.toolcall_start(id, name) (OpenAI sends id and
//        name only in a call's first entry; either may be missing: use "")
//      * an entry for a call that isn't the builder's open block switches
//        blocks: OpenAI never interleaves calls, so treat it as a new
//        toolcall_start only if that call hasn't been started yet (a later
//        entry for an *earlier* call is ignored; it would corrupt closed JSON)
//      * non-empty function.arguments → builder.toolcall_delta(arguments)
//    Ollama sends each call whole in one entry; OpenAI splits the arguments
//    over many chunks.
// on_end() is called when the HTTP body ends: if nothing finished the stream
// yet, finish with the remembered finish_reason, or, without one,
// fail(error, "stream ended without finish_reason").
struct ChunkDecoder {
  explicit ChunkDecoder(StreamBuilder& builder);

  void on_data(strv payload);
  void on_end();

private:
  StreamBuilder& mBuilder;
  opt<str>       mFinishReason;
  bool           mStarted;
  // TODO(M5): tool-call bookkeeping for delta.tool_calls, e.g. the stream
  // index and id of every call started so far, in order.
};

struct OpenAiCompletionsOptions {
  str               provider_id = "ollama";
  http::HttpHeaders extra_headers;  // sent with every request
  // Server for models(); stream() uses Model::base_url instead.
  str               base_url = "http://localhost:11434/v1";
  ModelDefaults     model_defaults;  // limits for the models models() lists
};

// stream():
//  - POST <model.base_url>/chat/completions with build_request(...) serialized
//    by json::to_json, headers: Content-Type: application/json,
//    Accept: text/event-stream, Authorization: Bearer <api_key> (if set),
//    then extra_headers
//  - runs on a worker s::jthread adopted by the returned EventStream; the
//    worker owns a copy of the transport sptr, the model, the request and the
//    CancelToken, so the provider may be destroyed mid-stream
//  - body bytes → http::SseDecoder → ChunkDecoder::on_data
//  - transport errors: Cancelled → fail(aborted, "request aborted");
//    Status → fail(error, "HTTP <status>: <body>"); others → fail(error, message);
//    success → ChunkDecoder::on_end()
//  - message metadata: api OPENAI_COMPLETIONS_API, provider = provider_id, model = model.id
struct OpenAiCompletionsProvider : Provider {
  explicit OpenAiCompletionsProvider(sptr<http::HttpTransport> transport, OpenAiCompletionsOptions options = {});

  strv id() const override;
  // list_models(*transport, options.base_url, options.model_defaults, a fresh
  // CancelToken, options.extra_headers); any error → empty (the caller can't
  // tell "no models" from "server down" yet; M7's registry reports errors).
  vec<Model> models() override;
  EventStream stream(
      const Model& model,
      const Context& context,
      const StreamOptions& options,
      util::CancelToken cancel) override;

private:
  sptr<http::HttpTransport> mTransport;
  OpenAiCompletionsOptions  mOptions;
};

}  // namespace pi::ai::providers

#endif  // AI_PROVIDERS_OPENAI_COMPLETIONS_H
