#include <ai/providers/openai_completions.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include <ai/event_helpers.h>
#include <http/fake_transport.h>
#include <json/parse.h>
#include <json/write.h>
#include <util/aliases.h>
#include <util/cancel.h>

using namespace pi::ai;
using namespace pi::ai::providers;
using namespace pi::ai::test;
using pi::util::CancelToken;
namespace h = pi::http;
namespace j = pi::json;

namespace {
// Recorded from Ollama 0.40.11 / qwen3.8:27b-mlx: reasoning first (each chunk
// also carries "content":""), then content, finish_reason "stop", then a usage
// chunk with empty choices, then [DONE].
constexpr strv FIXTURE = "ai/fixtures/ollama_thinking_text.sse";
constexpr strv FIXTURE_THINKING = "The user asks a simple math question. 2+2=4. They want a short sentence answer.";
constexpr strv FIXTURE_TEXT = "2 + 2 equals 4.";

j::Value parse_or_die(strv text) {
    auto v = j::parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON: " << text;
    return v ? *v : j::Value{};
}

Model ollama(str id = "qwen3.8:27b-mlx") {
    return make_ollama_model(s::move(id), "http://localhost:11434/v1");
}

Context ask(str text, str system = "") {
    Context c;
    c.system_prompt = s::move(system);
    c.messages = {UserMessage{{TextContent{s::move(text)}}, 1}};
    return c;
}

const h::HttpHeader* header(const h::HttpHeaders& headers, strv name) {
    return h::find_header(headers, name);
}

// Runs one request through a FakeTransport and drains the events.
struct Harness {
    sptr<h::FakeTransport> transport = s::make_shared<h::FakeTransport>();
    OpenAiCompletionsProvider provider{transport};
    CancelToken cancel;

    vec<AssistantMessageEvent> run(const Context& context = ask("What is 2+2?"), const StreamOptions& options = {}) {
        EventStream stream = provider.stream(ollama(), context, options, cancel);
        return drain(stream);
    }
};

// Feeds payloads straight into a ChunkDecoder.
struct DecoderHarness {
    EventStream   stream;
    StreamBuilder builder{stream, AssistantMessage{.content = {}, .api = "openai-completions", .provider = "ollama",
                                                   .model = "m", .usage = {}, .stop_reason = StopReason::stop,
                                                   .error_message = {}, .timestamp = 1}};
    ChunkDecoder  decoder{builder};

    vec<AssistantMessageEvent> events() { return drain(stream); }
};

str delta_chunk(strv delta_json, strv finish_reason = "null") {
    return R"({"choices":[{"index":0,"delta":)" + str(delta_json) + R"(,"finish_reason":)" + str(finish_reason) + "}]}";
}

// Delivers its first chunk, then waits (up to 5 s) for cancellation, like a
// slow server.  Lets a test cancel mid-stream deterministically.
struct StallingTransport : h::HttpTransport {
    str first_chunk;

    s::expected<h::HttpStatus, h::HttpError> post_stream(
        strv, const h::HttpHeaders&, strv, h::ChunkCallback on_chunk, const CancelToken& cancel) override {
        on_chunk(first_chunk);
        auto deadline = sc::steady_clock::now() + sc::seconds(5);
        while (not cancel.is_cancelled() and sc::steady_clock::now() < deadline) st::sleep_for(sc::milliseconds(2));
        if (cancel.is_cancelled()) return s::unexpected(h::HttpError{h::HttpErrorKind::Cancelled, 0, "cancelled"});
        return s::unexpected(h::HttpError{h::HttpErrorKind::Timeout, 0, "test timed out waiting for cancel"});
    }
    s::expected<h::HttpResponse, h::HttpError> get(strv, const h::HttpHeaders&, const CancelToken&) override {
        return s::unexpected(h::HttpError{h::HttpErrorKind::Other, 0, "unused"});
    }
};
}  // namespace

// ===========================================================================
// make_ollama_model
// ===========================================================================

TEST(MakeOllamaModel, Fields) {
    Model m = make_ollama_model("qwen3.8:27b-mlx", "http://localhost:11434/v1");
    EXPECT_EQ(m.id, "qwen3.8:27b-mlx");
    EXPECT_EQ(m.name, "qwen3.8:27b-mlx");
    EXPECT_EQ(m.api, "openai-completions");
    EXPECT_EQ(m.api, OPENAI_COMPLETIONS_API);
    EXPECT_EQ(m.provider, "ollama");
    EXPECT_EQ(m.base_url, "http://localhost:11434/v1");
    EXPECT_TRUE(m.reasoning);
    EXPECT_EQ(m.context_window, 32768);
    EXPECT_EQ(m.max_tokens, 8192);
    EXPECT_EQ(m.compat, ollama_compat());
}

TEST(MakeOllamaModel, StripsTrailingSlash) {
    EXPECT_EQ(make_ollama_model("m", "http://host:1/v1/").base_url, "http://host:1/v1");
}

TEST(MakeOllamaModel, DefaultBaseUrl) {
    EXPECT_EQ(make_ollama_model("m").base_url, "http://localhost:11434/v1");
}

TEST(MakeOllamaModel, DefaultLimits) {
    Model m = make_ollama_model("m");
    EXPECT_EQ(m.context_window, ModelDefaults{}.context_window);
    EXPECT_EQ(m.max_tokens, ModelDefaults{}.max_tokens);
}

TEST(MakeOllamaModel, CustomLimits) {
    Model m = make_ollama_model("m", "http://h/v1", ModelDefaults{.context_window = 131072, .max_tokens = 1024});
    EXPECT_EQ(m.context_window, 131072);
    EXPECT_EQ(m.max_tokens, 1024);
}

// ===========================================================================
// Model discovery: GET /v1/models
// ===========================================================================

namespace {
// Shape of Ollama 0.40's /v1/models, trimmed.
constexpr strv MODELS_BODY = R"({"object":"list","data":[)"
    R"({"id":"qwen3.8:27b-mlx","object":"model","created":1794783953,"owned_by":"library"},)"
    R"({"id":"gemma4:31b-mlx","object":"model","created":1794700000,"owned_by":"library"}]})";
}  // namespace

TEST(ParseModelsResponse, OllamaList) {
    auto models = parse_models_response(MODELS_BODY, "http://h:1/v1", ModelDefaults{.context_window = 4096, .max_tokens = 512});
    ASSERT_TRUE(models.has_value()) << models.error();
    ASSERT_EQ(models->size(), 2u);
    EXPECT_EQ((*models)[0], make_ollama_model("qwen3.8:27b-mlx", "http://h:1/v1", ModelDefaults{.context_window = 4096, .max_tokens = 512}));
    EXPECT_EQ((*models)[1].id, "gemma4:31b-mlx") << "server order is kept";
}

TEST(ParseModelsResponse, EmptyList) {
    auto models = parse_models_response(R"({"object":"list","data":[]})", "http://h/v1");
    ASSERT_TRUE(models.has_value()) << models.error();
    EXPECT_TRUE(models->empty());
}

TEST(ParseModelsResponse, EntriesWithoutAStringIdAreSkipped) {
    auto models = parse_models_response(R"({"data":[{"object":"model"},{"id":7},{"id":"ok"}]})", "http://h/v1");
    ASSERT_TRUE(models.has_value()) << models.error();
    ASSERT_EQ(models->size(), 1u);
    EXPECT_EQ((*models)[0].id, "ok");
}

TEST(ParseModelsResponse, Errors) {
    auto bad_json = parse_models_response("{nope", "http://h/v1");
    ASSERT_FALSE(bad_json.has_value());
    EXPECT_TRUE(bad_json.error().starts_with("invalid models response: ")) << bad_json.error();

    auto no_data = parse_models_response(R"({"object":"list"})", "http://h/v1");
    ASSERT_FALSE(no_data.has_value());
    EXPECT_EQ(no_data.error(), "invalid models response: no data array");

    EXPECT_FALSE(parse_models_response(R"({"data":{}})", "http://h/v1").has_value());
}

TEST(ListModels, GetsTheModelsEndpoint) {
    h::FakeTransport transport;
    transport.enqueue(h::FakeResponse::from_body(str(MODELS_BODY)));
    CancelToken cancel;
    auto models = list_models(transport, "http://h:1/v1", {}, cancel, {{"X-Test", "1"}});
    ASSERT_TRUE(models.has_value()) << models.error();
    EXPECT_EQ(models->size(), 2u);
    ASSERT_EQ(transport.requests().size(), 1u);
    const h::RecordedRequest& req = transport.requests()[0];
    EXPECT_EQ(req.method, "GET");
    EXPECT_EQ(req.url, "http://h:1/v1/models");
    ASSERT_NE(header(req.headers, "Accept"), nullptr);
    EXPECT_EQ(header(req.headers, "Accept")->value, "application/json");
    ASSERT_NE(header(req.headers, "X-Test"), nullptr);
}

TEST(ListModels, HttpErrorStatus) {
    h::FakeTransport transport;
    transport.enqueue(h::FakeResponse::from_body("server down", 503));
    CancelToken cancel;
    auto models = list_models(transport, "http://h/v1", {}, cancel);
    ASSERT_FALSE(models.has_value());
    EXPECT_EQ(models.error(), "HTTP 503: server down");
}

TEST(ListModels, ConnectionError) {
    h::FakeTransport transport;  // nothing queued
    CancelToken cancel;
    auto models = list_models(transport, "http://h/v1", {}, cancel);
    ASSERT_FALSE(models.has_value());
    EXPECT_EQ(models.error(), "no fake response queued");
}

TEST(ListModels, Cancelled) {
    h::FakeTransport transport;
    transport.enqueue(h::FakeResponse::from_body(str(MODELS_BODY)));
    CancelToken cancel;
    cancel.cancel();
    auto models = list_models(transport, "http://h/v1", {}, cancel);
    ASSERT_FALSE(models.has_value());
    EXPECT_EQ(models.error(), "request aborted");
}

// ===========================================================================
// convert_messages
// ===========================================================================

TEST(ConvertMessages, SystemPromptUsesSystemRoleForOllama) {
    j::Value msgs = convert_messages(ollama(), ask("hi", "be brief"));
    EXPECT_EQ(j::to_json(msgs), R"([{"role":"system","content":"be brief"},{"role":"user","content":"hi"}])");
}

TEST(ConvertMessages, DeveloperRoleWhenSupportedAndReasoning) {
    Model m = ollama();
    m.compat = OpenAiCompat{};
    m.reasoning = true;
    EXPECT_EQ(j::to_json(convert_messages(m, ask("hi", "sys"))),
              R"([{"role":"developer","content":"sys"},{"role":"user","content":"hi"}])");
    m.reasoning = false;
    EXPECT_EQ(j::to_json(convert_messages(m, ask("hi", "sys"))),
              R"([{"role":"system","content":"sys"},{"role":"user","content":"hi"}])");
}

TEST(ConvertMessages, EmptySystemPromptIsOmitted) {
    EXPECT_EQ(j::to_json(convert_messages(ollama(), ask("hi"))), R"([{"role":"user","content":"hi"}])");
}

TEST(ConvertMessages, MultipleTextBlocksJoinWithNewline) {
    Context c;
    c.messages = {UserMessage{{TextContent{"a"}, TextContent{"b"}}, 1}};
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)), R"([{"role":"user","content":"a\nb"}])");
}

TEST(ConvertMessages, ImagesUseContentArray) {
    Context c;
    c.messages = {UserMessage{{TextContent{"what is this?"}, ImageContent{"AAAA", "image/png"}}, 1}};
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":[{"type":"text","text":"what is this?"},)"
              R"({"type":"image_url","image_url":{"url":"data:image/png;base64,AAAA"}}]}])");
}

TEST(ConvertMessages, AssistantKeepsTextDropsThinking) {
    AssistantMessage a;
    a.content = {ThinkingContent{"secret"}, TextContent{"4"}};
    Context c = ask("2+2?");
    c.messages.push_back(a);
    c.messages.push_back(UserMessage{{TextContent{"and 3+3?"}}, 2});
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"2+2?"},{"role":"assistant","content":"4"},)"
              R"({"role":"user","content":"and 3+3?"}])");
}

TEST(ConvertMessages, AssistantWithoutTextIsSkipped) {
    AssistantMessage a;
    a.content = {ThinkingContent{"only thinking"}};
    Context c = ask("q");
    c.messages.push_back(a);
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)), R"([{"role":"user","content":"q"}])");
}

// ---------------------------------------------------------------------------
// TODO(M5): tool calls and tool results in convert_messages (replaces the M3
// test ToolResultsAreSkippedUntilM5).  Expected JSON follows Pi v1.5.0's
// convertMessages in ai/src/api/openai-completions.ts.
// ---------------------------------------------------------------------------

namespace {
AssistantMessage calls_tools(vec<AssistantContent> content) {
    AssistantMessage a;
    a.content = s::move(content);
    a.stop_reason = StopReason::toolUse;
    return a;
}
}  // namespace

TEST(ConvertMessages, ToolResultBecomesToolRole) {
    Context c = ask("q");
    c.messages.push_back(ToolResultMessage{"call_1", "read", {TextContent{"x"}}, false, 2});
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"q"},{"role":"tool","content":"x","tool_call_id":"call_1"}])");
}

TEST(ConvertMessages, ToolResultTextBlocksJoinWithNewline) {
    Context c = ask("q");
    c.messages.push_back(ToolResultMessage{"call_1", "read", {TextContent{"a"}, TextContent{"b"}}, true, 2});
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"q"},{"role":"tool","content":"a\nb","tool_call_id":"call_1"}])");
}

TEST(ConvertMessages, EmptyToolResultGetsAPlaceholder) {
    for (vec<UserContent> content : {vec<UserContent>{}, vec<UserContent>{TextContent{"  \n"}}}) {
        Context c = ask("q");
        c.messages.push_back(ToolResultMessage{"call_1", "bash", content, false, 2});
        EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
                  R"js([{"role":"user","content":"q"},{"role":"tool","content":"(no tool output)","tool_call_id":"call_1"}])js");
    }
}

TEST(ConvertMessages, ImageOnlyToolResultGetsAPlaceholder) {
    Context c = ask("q");
    c.messages.push_back(ToolResultMessage{"call_1", "read", {ImageContent{"AAAA", "image/png"}}, false, 2});
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"q"},)"
              R"js({"role":"tool","content":"(see attached image)","tool_call_id":"call_1"}])js");
}

TEST(ConvertMessages, AssistantToolCallsWithoutTextOmitContent) {
    Context c = ask("q");
    c.messages.push_back(calls_tools({ToolCall{"call_1", "read", parse_or_die(R"({"path":"a.txt"})")}}));
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"q"},{"role":"assistant","tool_calls":[)"
              R"({"id":"call_1","type":"function","function":{"name":"read","arguments":"{\"path\":\"a.txt\"}"}}]}])");
}

TEST(ConvertMessages, AssistantTextComesBeforeToolCalls) {
    Context c = ask("q");
    c.messages.push_back(calls_tools({ThinkingContent{"hmm"}, TextContent{"Let me look."},
                                      ToolCall{"call_1", "ls", j::object_value()},
                                      ToolCall{"call_2", "read", parse_or_die(R"({"path":"b"})")}}));
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"q"},{"role":"assistant","content":"Let me look.","tool_calls":[)"
              R"({"id":"call_1","type":"function","function":{"name":"ls","arguments":"{}"}},)"
              R"({"id":"call_2","type":"function","function":{"name":"read","arguments":"{\"path\":\"b\"}"}}]}])");
}

TEST(ConvertMessages, AssistantWithNeitherTextNorToolCallsIsStillSkipped) {
    Context c = ask("q");
    c.messages.push_back(calls_tools({ThinkingContent{"only"}, TextContent{""}}));
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)), R"([{"role":"user","content":"q"}])");
}

TEST(ConvertMessages, FullToolRoundTrip) {
    Context c = ask("what is in a.txt?");
    c.messages.push_back(calls_tools({ToolCall{"call_1", "read", parse_or_die(R"({"path":"a.txt"})")}}));
    c.messages.push_back(ToolResultMessage{"call_1", "read", {TextContent{"hello"}}, false, 3});
    AssistantMessage answer;
    answer.content = {TextContent{"It says hello."}};
    c.messages.push_back(answer);
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"user","content":"what is in a.txt?"},)"
              R"({"role":"assistant","tool_calls":[{"id":"call_1","type":"function",)"
              R"("function":{"name":"read","arguments":"{\"path\":\"a.txt\"}"}}]},)"
              R"({"role":"tool","content":"hello","tool_call_id":"call_1"},)"
              R"({"role":"assistant","content":"It says hello."}])");
}

// ===========================================================================
// build_request
// ===========================================================================

TEST(BuildRequest, OllamaDefaults) {
    EXPECT_EQ(j::to_json(build_request(ollama("m"), ask("hi"), {})),
              R"({"model":"m","messages":[{"role":"user","content":"hi"}],"stream":true,)"
              R"("stream_options":{"include_usage":true},"max_tokens":8192})");
}

TEST(BuildRequest, OptionsOverrideMaxTokensAndAddTemperature) {
    StreamOptions o;
    o.max_tokens = 16;
    o.temperature = 0.5;
    EXPECT_EQ(j::to_json(build_request(ollama("m"), ask("hi"), o)),
              R"({"model":"m","messages":[{"role":"user","content":"hi"}],"stream":true,)"
              R"("stream_options":{"include_usage":true},"max_tokens":16,"temperature":0.5})");
}

TEST(BuildRequest, MaxTokensFieldFollowsCompat) {
    Model m = ollama("m");
    m.compat = OpenAiCompat{};
    j::Value body = build_request(m, ask("hi"), {});
    EXPECT_NE(body.find("max_completion_tokens"), nullptr);
    EXPECT_EQ(body.find("max_tokens"), nullptr);
}

TEST(BuildRequest, MaxTokensOmittedWhenUnknown) {
    Model m = ollama("m");
    m.max_tokens = 0;
    j::Value body = build_request(m, ask("hi"), {});
    EXPECT_EQ(body.find("max_tokens"), nullptr);
    EXPECT_EQ(body.find("max_completion_tokens"), nullptr);
}

TEST(BuildRequest, NoStreamOptionsWithoutUsageSupport) {
    Model m = ollama("m");
    m.compat.supports_usage_in_streaming = false;
    EXPECT_EQ(build_request(m, ask("hi"), {}).find("stream_options"), nullptr);
}

TEST(BuildRequest, NeverSendsReasoningEffortToOllama) {
    EXPECT_EQ(build_request(ollama("m"), ask("hi"), {}).find("reasoning_effort"), nullptr);
}

// ===========================================================================
// map_stop_reason / parse_usage
// ===========================================================================

TEST(MapStopReason, Table) {
    EXPECT_EQ(map_stop_reason("stop"), StopReason::stop);
    EXPECT_EQ(map_stop_reason("length"), StopReason::length);
    EXPECT_EQ(map_stop_reason("tool_calls"), StopReason::toolUse);
    EXPECT_EQ(map_stop_reason("function_call"), StopReason::toolUse);
    EXPECT_EQ(map_stop_reason("content_filter"), StopReason::error);
    EXPECT_EQ(map_stop_reason(""), StopReason::error);
}

TEST(ParseUsage, FromOllamaChunk) {
    Usage u = parse_usage(parse_or_die(
        R"({"prompt_tokens":28,"prompt_tokens_details":{"cached_tokens":0},"completion_tokens":33,"total_tokens":61})"));
    EXPECT_EQ(u.input, 28);
    EXPECT_EQ(u.output, 33);
    EXPECT_EQ(u.cache_read, 0);
    EXPECT_EQ(u.total_tokens, 61);
}

TEST(ParseUsage, CachedTokensAreNotInput) {
    Usage u = parse_usage(parse_or_die(
        R"({"prompt_tokens":100,"prompt_tokens_details":{"cached_tokens":60},"completion_tokens":5,"total_tokens":105})"));
    EXPECT_EQ(u.input, 40);
    EXPECT_EQ(u.cache_read, 60);
    EXPECT_EQ(u.output, 5);
    EXPECT_EQ(u.total_tokens, 105);
}

TEST(ParseUsage, MissingTotalIsComputed) {
    Usage u = parse_usage(parse_or_die(R"({"prompt_tokens":10,"completion_tokens":5})"));
    EXPECT_EQ(u.input, 10);
    EXPECT_EQ(u.total_tokens, 15);
}

TEST(ParseUsage, GarbageIsZero) {
    EXPECT_EQ(parse_usage(parse_or_die(R"({"prompt_tokens":"many"})")), Usage{});
    EXPECT_EQ(parse_usage(parse_or_die("null")), Usage{});
}

// ===========================================================================
// ChunkDecoder
// ===========================================================================

TEST(ChunkDecoder, TextThenDone) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"role":"assistant","content":"Hi"})"));
    d.decoder.on_data(delta_chunk(R"({"content":" there"})"));
    d.decoder.on_data(delta_chunk("{}", R"("stop")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(kinds(ev), (vec<str>{"start", "text_start", "text_delta", "text_delta", "text_end", "done"}));
    EXPECT_EQ(text_of(terminal_message(ev)), "Hi there");
}

TEST(ChunkDecoder, ReasoningBecomesThinkingAndEmptyContentIsIgnored) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"","reasoning":"hmm"})"));
    d.decoder.on_data(delta_chunk(R"({"content":"ok"})"));
    d.decoder.on_data(delta_chunk("{}", R"("stop")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(kinds(ev), (vec<str>{"start", "thinking_start", "thinking_delta", "thinking_end",
                                   "text_start", "text_delta", "text_end", "done"}));
    EXPECT_EQ(terminal_message(ev).content, (vec<AssistantContent>{ThinkingContent{"hmm"}, TextContent{"ok"}}));
}

TEST(ChunkDecoder, ReasoningContentAlias) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"reasoning_content":"deep"})"));
    d.decoder.on_data("[DONE]");
    EXPECT_EQ(joined_thinking_deltas(d.events()), "deep");
}

TEST(ChunkDecoder, UsageAfterFinishReasonIsKept) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"x"})"));
    d.decoder.on_data(delta_chunk("{}", R"("length")"));
    d.decoder.on_data(R"({"choices":[],"usage":{"prompt_tokens":3,"completion_tokens":4,"total_tokens":7}})");
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<DoneEvent>(ev.back())) << kind_name(ev.back());
    const DoneEvent& done = s::get<DoneEvent>(ev.back());
    EXPECT_EQ(done.reason, StopReason::length);
    EXPECT_EQ(done.message.usage.input, 3);
    EXPECT_EQ(done.message.usage.output, 4);
    EXPECT_EQ(done.message.usage.total_tokens, 7);
}

TEST(ChunkDecoder, DoneWithoutFinishReasonIsStop) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"x"})"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<DoneEvent>(ev.back()));
    EXPECT_EQ(s::get<DoneEvent>(ev.back()).reason, StopReason::stop);
}

TEST(ChunkDecoder, EndWithoutDoneUsesFinishReason) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"x"})", R"("stop")"));
    d.decoder.on_end();
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    EXPECT_EQ(kind_name(ev.back()), "done");
}

TEST(ChunkDecoder, EndWithoutFinishReasonIsError) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"cut"})"));
    d.decoder.on_end();
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    const ErrorEvent& e = s::get<ErrorEvent>(ev.back());
    EXPECT_EQ(e.reason, StopReason::error);
    EXPECT_EQ(e.message.error_message, "stream ended without finish_reason");
    EXPECT_EQ(text_of(e.message), "cut");
}

TEST(ChunkDecoder, EndAfterDoneIsANoop) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"x"})", R"("stop")"));
    d.decoder.on_data("[DONE]");
    d.decoder.on_end();
    EXPECT_EQ(kinds(d.events()), (vec<str>{"start", "text_start", "text_delta", "text_end", "done"}));
}

TEST(ChunkDecoder, InvalidJsonFails) {
    DecoderHarness d;
    d.decoder.on_data("{not json");
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    EXPECT_TRUE(s::get<ErrorEvent>(ev.back()).message.error_message.starts_with("invalid chunk"))
        << s::get<ErrorEvent>(ev.back()).message.error_message;
}

TEST(ChunkDecoder, ErrorObjectFails) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"x"})"));
    d.decoder.on_data(R"({"error":{"message":"model ran out of memory"}})");
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    EXPECT_EQ(s::get<ErrorEvent>(ev.back()).message.error_message, "model ran out of memory");
}

TEST(ChunkDecoder, PayloadsAfterTerminalAreIgnored) {
    DecoderHarness d;
    d.decoder.on_data("[DONE]");
    d.decoder.on_data(delta_chunk(R"({"content":"late"})"));
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(joined_text_deltas(ev), "");
    ASSERT_FALSE(ev.empty());
    EXPECT_EQ(kind_name(ev.back()), "done");
}

// ===========================================================================
// Provider: recorded Ollama stream
// ===========================================================================

TEST(OpenAiCompletions, RecordedStreamDecodes) {
    str bytes = read_fixture(FIXTURE);
    ASSERT_FALSE(bytes.empty()) << "missing fixture " << FIXTURE;
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(bytes));
    vec<AssistantMessageEvent> ev = t.run();

    EXPECT_EQ(collapsed_kinds(ev), (vec<str>{"start", "thinking_start", "thinking_delta", "thinking_end",
                                             "text_start", "text_delta", "text_end", "done"}));
    EXPECT_EQ(joined_thinking_deltas(ev), FIXTURE_THINKING);
    EXPECT_EQ(joined_text_deltas(ev), FIXTURE_TEXT);

    AssistantMessage m = terminal_message(ev);
    EXPECT_EQ(m.content, (vec<AssistantContent>{ThinkingContent{str(FIXTURE_THINKING)}, TextContent{str(FIXTURE_TEXT)}}));
    EXPECT_EQ(m.stop_reason, StopReason::stop);
    EXPECT_EQ(m.usage.input, 28);
    EXPECT_EQ(m.usage.output, 33);
    EXPECT_EQ(m.usage.total_tokens, 61);
    EXPECT_EQ(m.api, "openai-completions");
    EXPECT_EQ(m.provider, "ollama");
    EXPECT_EQ(m.model, "qwen3.8:27b-mlx");
}

TEST(OpenAiCompletions, BlockIndicesFollowContent) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    vec<AssistantMessageEvent> ev = t.run();
    ASSERT_FALSE(ev.empty());
    for (const AssistantMessageEvent& e : ev) {
        if (const auto* x = s::get_if<ThinkingDeltaEvent>(&e)) EXPECT_EQ(x->content_index, 0u);
        if (const auto* x = s::get_if<TextDeltaEvent>(&e)) EXPECT_EQ(x->content_index, 1u);
    }
}

TEST(OpenAiCompletions, ByteByByteGivesTheSameEvents) {
    str bytes = read_fixture(FIXTURE);
    Harness whole;
    whole.transport->enqueue(h::FakeResponse::from_body(bytes));
    Harness bytewise;
    bytewise.transport->enqueue(h::FakeResponse::byte_by_byte(bytes));
    vec<AssistantMessageEvent> a = whole.run();
    vec<AssistantMessageEvent> b = bytewise.run();
    ASSERT_FALSE(a.empty());
    // timestamps differ between runs; compare everything else
    EXPECT_EQ(kinds(a), kinds(b));
    EXPECT_EQ(terminal_message(a).content, terminal_message(b).content);
    EXPECT_EQ(terminal_message(a).usage, terminal_message(b).usage);
}

TEST(OpenAiCompletions, RandomSplitsGiveTheSameEvents) {
    str bytes = read_fixture(FIXTURE);
    Harness whole;
    whole.transport->enqueue(h::FakeResponse::from_body(bytes));
    vec<AssistantMessageEvent> expected = whole.run();
    ASSERT_FALSE(expected.empty());
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        Harness split;
        split.transport->enqueue(h::FakeResponse::split_randomly(bytes, seed, 37));
        vec<AssistantMessageEvent> got = split.run();
        EXPECT_EQ(kinds(got), kinds(expected)) << "seed " << seed;
        EXPECT_EQ(terminal_message(got).content, terminal_message(expected).content) << "seed " << seed;
    }
}

// ===========================================================================
// Provider: the request
// ===========================================================================

TEST(OpenAiCompletions, PostsToChatCompletions) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    t.run(ask("What is 2+2?", "Answer in one short sentence."));
    ASSERT_EQ(t.transport->requests().size(), 1u);
    const h::RecordedRequest& r = t.transport->requests()[0];
    EXPECT_EQ(r.method, "POST");
    EXPECT_EQ(r.url, "http://localhost:11434/v1/chat/completions");
}

TEST(OpenAiCompletions, BodyIsBuildRequest) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    StreamOptions o;
    o.max_tokens = 400;
    Context c = ask("What is 2+2?", "Answer in one short sentence.");
    t.run(c, o);
    ASSERT_EQ(t.transport->requests().size(), 1u);
    auto sent = j::parse(t.transport->requests()[0].body);
    ASSERT_TRUE(sent.has_value()) << t.transport->requests()[0].body;
    EXPECT_EQ(*sent, build_request(ollama(), c, o));
}

TEST(OpenAiCompletions, Headers) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    t.run();
    ASSERT_EQ(t.transport->requests().size(), 1u);
    const h::HttpHeaders& hs = t.transport->requests()[0].headers;
    ASSERT_NE(header(hs, "Content-Type"), nullptr);
    EXPECT_EQ(header(hs, "Content-Type")->value, "application/json");
    ASSERT_NE(header(hs, "Accept"), nullptr);
    EXPECT_EQ(header(hs, "Accept")->value, "text/event-stream");
    EXPECT_EQ(header(hs, "Authorization"), nullptr) << "no api key → no Authorization header";
}

TEST(OpenAiCompletions, ApiKeyBecomesBearerToken) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    StreamOptions o;
    o.api_key = "sk-test";
    t.run(ask("q"), o);
    ASSERT_EQ(t.transport->requests().size(), 1u);
    const h::HttpHeader* auth = header(t.transport->requests()[0].headers, "Authorization");
    ASSERT_NE(auth, nullptr);
    EXPECT_EQ(auth->value, "Bearer sk-test");
}

TEST(OpenAiCompletions, ExtraHeadersAreSent) {
    auto transport = s::make_shared<h::FakeTransport>();
    transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    OpenAiCompletionsOptions options;
    options.extra_headers = {{"X-Test", "1"}};
    OpenAiCompletionsProvider provider(transport, options);
    CancelToken cancel;
    EventStream stream = provider.stream(ollama(), ask("q"), {}, cancel);
    stream.result();
    ASSERT_EQ(transport->requests().size(), 1u);
    const h::HttpHeader* x = header(transport->requests()[0].headers, "X-Test");
    ASSERT_NE(x, nullptr);
    EXPECT_EQ(x->value, "1");
}

// ===========================================================================
// Provider: failures
// ===========================================================================

TEST(OpenAiCompletions, HttpErrorStatusIsErrorEvent) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(R"({"error":"model 'nope' not found"})", 404));
    vec<AssistantMessageEvent> ev = t.run();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    const ErrorEvent& e = s::get<ErrorEvent>(ev.back());
    EXPECT_EQ(e.reason, StopReason::error);
    EXPECT_EQ(e.message.error_message, R"(HTTP 404: {"error":"model 'nope' not found"})");
}

TEST(OpenAiCompletions, ConnectionErrorIsErrorEvent) {
    Harness t;  // nothing queued → FakeTransport reports a Connection error
    vec<AssistantMessageEvent> ev = t.run();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    EXPECT_EQ(s::get<ErrorEvent>(ev.back()).message.error_message, "no fake response queued");
}

TEST(OpenAiCompletions, MidStreamTransportErrorKeepsPartialContent) {
    Harness t;
    h::FakeResponse r;
    r.chunks = {"data: " + delta_chunk(R"({"content":"Hel"})") + "\n\n"};
    r.error = h::HttpError{h::HttpErrorKind::Connection, 0, "connection reset"};
    t.transport->enqueue(r);
    vec<AssistantMessageEvent> ev = t.run();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    const ErrorEvent& e = s::get<ErrorEvent>(ev.back());
    EXPECT_EQ(e.reason, StopReason::error);
    EXPECT_EQ(e.message.error_message, "connection reset");
    EXPECT_EQ(text_of(e.message), "Hel");
}

TEST(OpenAiCompletions, BodyEndingWithoutFinishIsError) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body("data: " + delta_chunk(R"({"content":"cut"})") + "\n\n"));
    AssistantMessage m = terminal_message(t.run());
    EXPECT_EQ(m.stop_reason, StopReason::error);
    EXPECT_EQ(m.error_message, "stream ended without finish_reason");
}

TEST(OpenAiCompletions, CancelledBeforeStartIsAborted) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE)));
    t.cancel.cancel();
    vec<AssistantMessageEvent> ev = t.run();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    EXPECT_EQ(s::get<ErrorEvent>(ev.back()).reason, StopReason::aborted);
}

TEST(OpenAiCompletions, CancelMidStreamIsAbortedWithPartialContent) {
    auto transport = s::make_shared<StallingTransport>();
    transport->first_chunk = "data: " + delta_chunk(R"({"content":"Hel"})") + "\n\n";
    OpenAiCompletionsProvider provider(transport);
    CancelToken cancel;
    EventStream stream = provider.stream(ollama(), ask("q"), {}, cancel);
    vec<AssistantMessageEvent> ev;
    while (auto event = stream.next()) {
        if (s::holds_alternative<TextDeltaEvent>(*event)) cancel.cancel();
        ev.push_back(s::move(*event));
    }
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<ErrorEvent>(ev.back())) << kind_name(ev.back());
    const ErrorEvent& e = s::get<ErrorEvent>(ev.back());
    EXPECT_EQ(e.reason, StopReason::aborted);
    EXPECT_EQ(e.message.stop_reason, StopReason::aborted);
    EXPECT_EQ(text_of(e.message), "Hel");
}

TEST(OpenAiCompletions, StreamOutlivesProvider) {
    auto transport = s::make_shared<h::FakeTransport>();
    transport->enqueue(h::FakeResponse::byte_by_byte(read_fixture(FIXTURE)));
    CancelToken cancel;
    EventStream stream = [&] {
        OpenAiCompletionsProvider provider(transport);
        return provider.stream(ollama(), ask("q"), {}, cancel);
    }();
    EXPECT_EQ(text_of(stream.result()), FIXTURE_TEXT);
}

TEST(OpenAiCompletions, IdAndModels) {
    Harness t;  // nothing queued: models() can't reach the server
    EXPECT_EQ(t.provider.id(), "ollama");
    EXPECT_TRUE(t.provider.models().empty());
}

TEST(OpenAiCompletions, ModelsQueriesTheServer) {
    auto transport = s::make_shared<h::FakeTransport>();
    transport->enqueue(h::FakeResponse::from_body(str(MODELS_BODY)));
    OpenAiCompletionsProvider provider(transport, OpenAiCompletionsOptions{
        .provider_id = "ollama",
        .extra_headers = {},
        .base_url = "http://gpu:11434/v1",
        .model_defaults = ModelDefaults{.context_window = 65536, .max_tokens = 2048},
    });
    vec<Model> models = provider.models();
    ASSERT_EQ(models.size(), 2u);
    EXPECT_EQ(models[0].base_url, "http://gpu:11434/v1");
    EXPECT_EQ(models[0].context_window, 65536);
    ASSERT_EQ(transport->requests().size(), 1u);
    EXPECT_EQ(transport->requests()[0].url, "http://gpu:11434/v1/models");
}

TEST(OpenAiCompletions, ModelsIsEmptyOnHttpError) {
    auto transport = s::make_shared<h::FakeTransport>();
    transport->enqueue(h::FakeResponse::from_body("nope", 500));
    OpenAiCompletionsProvider provider(transport);
    EXPECT_TRUE(provider.models().empty());
}

// ===========================================================================
// convert_messages reads the system prompt from the resolved transcript.
// ===========================================================================

TEST(ConvertMessages, LeadingSystemMessageInTheTranscriptIsTheSystemPrompt) {
    Context c;
    c.messages = {SystemMessage{"be brief", {{"rules", str("<rules>x</rules>")}}, {}, {}, 0},
                  UserMessage{{TextContent{"hi"}}, 1}};
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"system","content":"be brief\n\n<rules>x</rules>"},{"role":"user","content":"hi"}])");
}

TEST(ConvertMessages, LaterSystemMessagesCollapseForOllama) {
    Context c = ask("q1", "base");
    c.messages.push_back(SystemMessage{"also terse", {}, {}, {}, 2});
    c.messages.push_back(UserMessage{{TextContent{"q2"}}, 3});
    EXPECT_EQ(j::to_json(convert_messages(ollama(), c)),
              R"([{"role":"system","content":"base\n\nalso terse"},)"
              R"({"role":"user","content":"q1"},{"role":"user","content":"q2"}])");
}

TEST(ConvertMessages, LaterSystemMessageStaysInPlaceWhenSupported) {
    Model m = ollama();
    m.compat.supports_mid_convo_system_messages = true;
    Context c = ask("q1", "base");
    c.messages.push_back(SystemMessage{"", {{"rules", str("<rules>b</rules>")}}, {}, {}, 2});
    c.messages.push_back(UserMessage{{TextContent{"q2"}}, 3});
    EXPECT_EQ(j::to_json(convert_messages(m, c)),
              R"([{"role":"system","content":"base"},{"role":"user","content":"q1"},)"
              R"({"role":"system","content":"Updated system prompt section \"rules\":\n\n<rules>b</rules>"},)"
              R"({"role":"user","content":"q2"}])");
}

// ===========================================================================
// TODO(M5): tool calling.  Every test below fails until convert_tools,
// build_request's "tools" and ChunkDecoder's delta.tool_calls handling are
// implemented in ai/providers/openai_completions.cpp (see the header).
// Expected values follow Pi v1.5.0's convertTools / buildParams / the stream
// loop in ai/src/api/openai-completions.ts.
// ===========================================================================

namespace {
Tool read_tool() {
    return Tool{"read", "Read a file", parse_or_die(R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})")};
}
Tool ls_tool() {
    return Tool{"ls", "List a directory", parse_or_die(R"({"type":"object"})")};
}

// delta.tool_calls entry; empty fields are left out.
str tool_call_entry(opt<int> index, strv id, strv name, opt<strv> arguments) {
    j::Object e;
    if (index) e.set("index", j::Value(*index));
    if (not id.empty()) e.set("id", j::Value(id));
    if (not id.empty() or not name.empty()) e.set("type", j::Value("function"));
    j::Object f;
    if (not name.empty()) f.set("name", j::Value(name));
    if (arguments) f.set("arguments", j::Value(*arguments));
    e.set("function", j::Value(f));
    return j::to_json(j::Value(e));
}
str tool_calls_delta(const vec<str>& entries) {
    str out = R"({"tool_calls":[)";
    for (s::size_t i = 0; i < entries.size(); ++i) out += (i ? "," : "") + entries[i];
    return out + "]}";
}
const ToolCall& call_at(const AssistantMessage& m, s::size_t i) {
    return s::get<ToolCall>(m.content.at(i));
}

// Synthetic fixtures, hand-written in the documented chunk shapes:
//  - openai_tool_call_split.sse: OpenAI style.  The first entry carries index,
//    id and name with empty arguments; the arguments then arrive in 11
//    fragments with only "index"; finish_reason "tool_calls"; a usage chunk.
//  - ollama_two_tool_calls.sse: Ollama 0.40 style.  A reasoning chunk, then
//    one chunk with two whole calls (index, id, name, complete arguments),
//    finish_reason "tool_calls", a usage chunk.
constexpr strv FIXTURE_OPENAI_SPLIT = "ai/fixtures/openai_tool_call_split.sse";
constexpr strv FIXTURE_OLLAMA_TWO   = "ai/fixtures/ollama_two_tool_calls.sse";
}  // namespace

// ---------------------------------------------------------------------------
// convert_tools
// ---------------------------------------------------------------------------

TEST(ConvertTools, FunctionDeclarationsInOrder) {
    EXPECT_EQ(j::to_json(convert_tools({read_tool(), ls_tool()})),
              R"([{"type":"function","function":{"name":"read","description":"Read a file",)"
              R"("parameters":{"type":"object","properties":{"path":{"type":"string"}},"required":["path"]}}},)"
              R"({"type":"function","function":{"name":"ls","description":"List a directory","parameters":{"type":"object"}}}])");
}

TEST(ConvertTools, NeverSendsStrictForOllama) {
    j::Value tools = convert_tools({read_tool()});
    ASSERT_TRUE(tools.is_array());
    ASSERT_EQ(tools.size(), 1u);
    const j::Value* fn = tools[0].find("function");
    ASSERT_NE(fn, nullptr);
    EXPECT_EQ(fn->find("strict"), nullptr);
}

TEST(ConvertTools, NoToolsIsEmptyArray) {
    EXPECT_EQ(j::to_json(convert_tools({})), "[]");
}

// ---------------------------------------------------------------------------
// build_request: "tools"
// ---------------------------------------------------------------------------

TEST(BuildRequest, ToolsComeLast) {
    Context c = ask("hi");
    c.tools = {ls_tool()};
    StreamOptions o;
    o.temperature = 0.5;
    EXPECT_EQ(j::to_json(build_request(ollama("m"), c, o)),
              R"({"model":"m","messages":[{"role":"user","content":"hi"}],"stream":true,)"
              R"("stream_options":{"include_usage":true},"max_tokens":8192,"temperature":0.5,)"
              R"("tools":[{"type":"function","function":{"name":"ls","description":"List a directory",)"
              R"("parameters":{"type":"object"}}}]})");
}

TEST(BuildRequest, ToolsComeFromTheTranscript) {
    // Declared in system messages, not Context::tools: read added, then ls added and read removed.
    Context c;
    c.messages = {SystemMessage{"", {}, {read_tool()}, {}, 0}, UserMessage{{TextContent{"q1"}}, 1},
                  SystemMessage{"", {}, {ls_tool()}, {ToolReference{"read"}}, 2}, UserMessage{{TextContent{"q2"}}, 3}};
    j::Value body = build_request(ollama("m"), c, {});
    const j::Value* tools = body.find("tools");
    ASSERT_NE(tools, nullptr);
    EXPECT_EQ(*tools, convert_tools({ls_tool()}));
}

TEST(BuildRequest, ContextToolsReachTheRequestThroughNormalization) {
    Context c = ask("hi");
    c.tools = {read_tool(), ls_tool()};
    const j::Value* tools = build_request(ollama("m"), c, {}).find("tools");
    ASSERT_NE(tools, nullptr);
    EXPECT_EQ(*tools, convert_tools({read_tool(), ls_tool()}));
}

TEST(BuildRequest, ToolHistoryWithoutToolsSendsEmptyTools) {
    Context c = ask("q");
    c.messages.push_back(calls_tools({ToolCall{"call_1", "ls", j::object_value()}}));
    c.messages.push_back(ToolResultMessage{"call_1", "ls", {TextContent{"a"}}, false, 2});
    const j::Value* tools = build_request(ollama("m"), c, {}).find("tools");
    ASSERT_NE(tools, nullptr);
    EXPECT_EQ(j::to_json(*tools), "[]");
}

TEST(BuildRequest, ToolResultAloneCountsAsToolHistory) {
    Context c = ask("q");
    c.messages.push_back(ToolResultMessage{"call_1", "ls", {TextContent{"a"}}, false, 2});
    EXPECT_NE(build_request(ollama("m"), c, {}).find("tools"), nullptr);
}

TEST(BuildRequest, NoToolsAndNoHistoryOmitsTools) {
    EXPECT_EQ(build_request(ollama("m"), ask("hi"), {}).find("tools"), nullptr);
}

// ---------------------------------------------------------------------------
// ChunkDecoder: delta.tool_calls
// ---------------------------------------------------------------------------

TEST(ChunkDecoder, ToolCallSplitAcrossChunks) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "call_1", "read", "")})));
    for (strv frag : {R"({")", "path", R"(":")", "a.txt", R"("})"})
        d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "", "", frag)})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(collapsed_kinds(ev), (vec<str>{"start", "toolcall_start", "toolcall_delta", "toolcall_end", "done"}));
    ASSERT_GE(ev.size(), 2u);
    EXPECT_EQ(ev[1], (AssistantMessageEvent{(ToolCallStartEvent{0, "call_1", "read"})}));
    EXPECT_EQ(s::count_if(ev.begin(), ev.end(), [](const auto& e) { return s::holds_alternative<ToolCallDeltaEvent>(e); }), 5)
        << "one delta per non-empty arguments fragment";
    AssistantMessage m = terminal_message(ev);
    EXPECT_EQ(m.stop_reason, StopReason::toolUse);
    EXPECT_EQ(m.content, (vec<AssistantContent>{ToolCall{"call_1", "read", parse_or_die(R"({"path":"a.txt"})")}}));
}

TEST(ChunkDecoder, TwoParallelCallsByIndex) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "call_a", "ls", "")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "", "", R"({"path":)")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "", "", R"("."})")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(1, "call_b", "read", "")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(1, "", "", R"({"path":"b"})")})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(collapsed_kinds(ev), (vec<str>{"start", "toolcall_start", "toolcall_delta", "toolcall_end",
                                             "toolcall_start", "toolcall_delta", "toolcall_end", "done"}));
    AssistantMessage m = terminal_message(ev);
    ASSERT_EQ(m.content.size(), 2u);
    EXPECT_EQ(call_at(m, 0), (ToolCall{"call_a", "ls", parse_or_die(R"({"path":"."})")}));
    EXPECT_EQ(call_at(m, 1), (ToolCall{"call_b", "read", parse_or_die(R"({"path":"b"})")}));
}

TEST(ChunkDecoder, OllamaSendsWholeCallsInOneEntry) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"role":"assistant","content":"",)" +
                                  tool_calls_delta({tool_call_entry(0, "call_1", "ls", R"({"path":"."})"),
                                                    tool_call_entry(1, "call_2", "read", R"({"path":"x"})")})
                                      .substr(1)));
    d.decoder.on_data(delta_chunk(R"({"content":""})", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(kinds(ev), (vec<str>{"start", "toolcall_start", "toolcall_delta", "toolcall_end",
                                   "toolcall_start", "toolcall_delta", "toolcall_end", "done"}));
    AssistantMessage m = terminal_message(ev);
    ASSERT_EQ(m.content.size(), 2u);
    EXPECT_EQ(call_at(m, 0).name, "ls");
    EXPECT_EQ(call_at(m, 1), (ToolCall{"call_2", "read", parse_or_die(R"({"path":"x"})")}));
}

TEST(ChunkDecoder, EntriesWithoutIndexMatchById) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(s::nullopt, "c1", "read", R"({"a")")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(s::nullopt, "c1", "", ":1}")})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    AssistantMessage m = terminal_message(d.events());
    EXPECT_EQ(m.content, (vec<AssistantContent>{ToolCall{"c1", "read", parse_or_die(R"({"a":1})")}}));
}

TEST(ChunkDecoder, LateEntryForAnEarlierCallIsIgnored) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "a", "ls", "{}")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(1, "b", "ls", "{}")})));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "", "", R"({"x":1})")})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    AssistantMessage m = terminal_message(ev);
    EXPECT_EQ(m.stop_reason, StopReason::toolUse);
    ASSERT_EQ(m.content.size(), 2u);
    EXPECT_EQ(call_at(m, 0), (ToolCall{"a", "ls", j::object_value()}));
    EXPECT_EQ(call_at(m, 1), (ToolCall{"b", "ls", j::object_value()}));
    EXPECT_EQ(s::count_if(ev.begin(), ev.end(), [](const auto& e) { return s::holds_alternative<ToolCallStartEvent>(e); }), 2);
}

TEST(ChunkDecoder, MissingIdAndNameBecomeEmpty) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "", "", "{}")})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_GE(ev.size(), 2u);
    EXPECT_EQ(ev[1], (AssistantMessageEvent{(ToolCallStartEvent{0, "", ""})}));
}

TEST(ChunkDecoder, TextThenToolCall) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(R"({"content":"Let me look."})"));
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "call_1", "ls", "{}")})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    EXPECT_EQ(kinds(ev), (vec<str>{"start", "text_start", "text_delta", "text_end",
                                   "toolcall_start", "toolcall_delta", "toolcall_end", "done"}));
    EXPECT_EQ(terminal_message(ev).content,
              (vec<AssistantContent>{TextContent{"Let me look."}, ToolCall{"call_1", "ls", j::object_value()}}));
}

TEST(ChunkDecoder, ToolCallsFinishReasonIsToolUse) {
    DecoderHarness d;
    d.decoder.on_data(delta_chunk(tool_calls_delta({tool_call_entry(0, "c", "ls", "{}")})));
    d.decoder.on_data(delta_chunk("{}", R"("tool_calls")"));
    d.decoder.on_data("[DONE]");
    vec<AssistantMessageEvent> ev = d.events();
    ASSERT_FALSE(ev.empty());
    ASSERT_TRUE(s::holds_alternative<DoneEvent>(ev.back())) << kind_name(ev.back());
    EXPECT_EQ(s::get<DoneEvent>(ev.back()).reason, StopReason::toolUse);
}

// ---------------------------------------------------------------------------
// Provider: synthetic tool-call streams
// ---------------------------------------------------------------------------

TEST(OpenAiCompletions, OpenAiSplitToolCallFixture) {
    str bytes = read_fixture(FIXTURE_OPENAI_SPLIT);
    ASSERT_FALSE(bytes.empty()) << "missing fixture " << FIXTURE_OPENAI_SPLIT;
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(bytes));
    vec<AssistantMessageEvent> ev = t.run();
    EXPECT_EQ(collapsed_kinds(ev), (vec<str>{"start", "toolcall_start", "toolcall_delta", "toolcall_end", "done"}));
    EXPECT_EQ(s::count_if(ev.begin(), ev.end(), [](const auto& e) { return s::holds_alternative<ToolCallDeltaEvent>(e); }), 11);
    AssistantMessage m = terminal_message(ev);
    EXPECT_EQ(m.stop_reason, StopReason::toolUse);
    EXPECT_EQ(m.content, (vec<AssistantContent>{
                             ToolCall{"call_abc123", "read", parse_or_die(R"({"path":"src/main.cpp","limit":20})")}}));
    EXPECT_EQ(m.usage.input, 120);
    EXPECT_EQ(m.usage.output, 22);
}

TEST(OpenAiCompletions, OpenAiSplitToolCallFixtureRandomSplits) {
    str bytes = read_fixture(FIXTURE_OPENAI_SPLIT);
    Harness whole;
    whole.transport->enqueue(h::FakeResponse::from_body(bytes));
    vec<AssistantMessageEvent> expected = whole.run();
    ASSERT_FALSE(expected.empty());
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        Harness split;
        split.transport->enqueue(h::FakeResponse::split_randomly(bytes, seed, 23));
        vec<AssistantMessageEvent> got = split.run();
        EXPECT_EQ(kinds(got), kinds(expected)) << "seed " << seed;
        EXPECT_EQ(terminal_message(got).content, terminal_message(expected).content) << "seed " << seed;
    }
}

TEST(OpenAiCompletions, OllamaTwoToolCallsFixture) {
    str bytes = read_fixture(FIXTURE_OLLAMA_TWO);
    ASSERT_FALSE(bytes.empty()) << "missing fixture " << FIXTURE_OLLAMA_TWO;
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(bytes));
    vec<AssistantMessageEvent> ev = t.run();
    EXPECT_EQ(kinds(ev), (vec<str>{"start", "thinking_start", "thinking_delta", "thinking_end",
                                   "toolcall_start", "toolcall_delta", "toolcall_end",
                                   "toolcall_start", "toolcall_delta", "toolcall_end", "done"}));
    AssistantMessage m = terminal_message(ev);
    EXPECT_EQ(m.stop_reason, StopReason::toolUse);
    EXPECT_EQ(m.content, (vec<AssistantContent>{ThinkingContent{"Look first."},
                                                ToolCall{"call_ls01", "ls", parse_or_die(R"({"path":"."})")},
                                                ToolCall{"call_rd02", "read", parse_or_die(R"({"path":"README.md"})")}}));
    EXPECT_EQ(m.usage.total_tokens, 340);
}

TEST(OpenAiCompletions, ToolsAreSentInTheRequestBody) {
    Harness t;
    t.transport->enqueue(h::FakeResponse::from_body(read_fixture(FIXTURE_OLLAMA_TWO)));
    Context c = ask("look around");
    c.tools = {ls_tool(), read_tool()};
    t.run(c);
    ASSERT_EQ(t.transport->requests().size(), 1u);
    j::Value body = parse_or_die(t.transport->requests()[0].body);
    const j::Value* tools = body.find("tools");
    ASSERT_NE(tools, nullptr);
    EXPECT_EQ(*tools, convert_tools({ls_tool(), read_tool()}));
}
