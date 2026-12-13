#include <agent/hooks.h>

#include <stdexcept>
#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <util/aliases.h>
#include <util/subscription.h>

// TODO(M5): every test here fails until the stubs in agent/hooks.cpp are
// implemented.  Composition rules follow Pi v1.5.0's
// coding-agent/docs/extensions.md ("Handler Composition") and
// finalizeExecutedToolCall in agent/src/agent-loop.ts.

using namespace pi::agent;
using pi::util::CancelToken;
using pi::util::Subscription;
namespace ai = pi::ai;
namespace j = pi::json;

namespace {
j::Value parse_or_die(strv text) {
    auto v = j::parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON: " << text;
    return v ? *v : j::Value{};
}

// Everything a hook context refers to, kept alive for one test.
struct Scene {
    ai::AssistantMessage assistant;
    ai::ToolCall         call{"call_1", "read", parse_or_die(R"({"path":"a"})")};
    j::Value             args = parse_or_die(R"({"path":"a"})");
    AgentContext         context;
    ToolResult           result{{ai::TextContent{"original"}}, parse_or_die(R"({"n":1})"), false};

    BeforeToolCallContext before() { return BeforeToolCallContext{assistant, call, args, context}; }
    AfterToolCallContext after() { return AfterToolCallContext{assistant, call, args, result, context}; }
};
}  // namespace

// ===========================================================================
// run_before
// ===========================================================================

TEST(ToolHooksBefore, NoHandlersIsNoBlock) {
    ToolHooks hooks;
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    EXPECT_TRUE(hooks.empty());
    EXPECT_EQ(hooks.run_before(ctx, CancelToken{}), s::nullopt);
}

TEST(ToolHooksBefore, HandlersWithoutOpinionDontBlock) {
    ToolHooks hooks;
    int calls = 0;
    Subscription a = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        ++calls;
        return opt<BeforeToolCallResult>{};
    });
    Subscription b = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        ++calls;
        return opt<BeforeToolCallResult>{BeforeToolCallResult{false, "ignored"}};
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    EXPECT_FALSE(hooks.empty());
    EXPECT_EQ(hooks.run_before(ctx, CancelToken{}), s::nullopt);
    EXPECT_EQ(calls, 2);
}

TEST(ToolHooksBefore, ArgumentMutationIsSeenByLaterHandlersAndTheCaller) {
    ToolHooks hooks;
    str seen;
    Subscription a = hooks.on_before_tool_call([](BeforeToolCallContext& c, CancelToken) {
        c.args.set("path", j::Value("rewritten"));
        return opt<BeforeToolCallResult>{};
    });
    Subscription b = hooks.on_before_tool_call([&](BeforeToolCallContext& c, CancelToken) {
        const j::Value* p = c.args.find("path");
        seen = p and p->as_string() ? str(*p->as_string()) : "<none>";
        return opt<BeforeToolCallResult>{};
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    (void)hooks.run_before(ctx, CancelToken{});
    EXPECT_EQ(seen, "rewritten");
    EXPECT_EQ(sc.args, parse_or_die(R"({"path":"rewritten"})"));
    EXPECT_EQ(sc.call.arguments, parse_or_die(R"({"path":"a"})")) << "the raw tool call is untouched";
}

TEST(ToolHooksBefore, FirstBlockWinsAndStopsTheChain) {
    ToolHooks hooks;
    vec<str> order;
    Subscription a = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        order.push_back("a");
        return opt<BeforeToolCallResult>{};
    });
    Subscription b = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        order.push_back("b");
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, "no reading"}};
    });
    Subscription c = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        order.push_back("c");
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, "too late"}};
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    EXPECT_EQ(hooks.run_before(ctx, CancelToken{}), (opt<BeforeToolCallResult>{BeforeToolCallResult{true, "no reading"}}));
    EXPECT_EQ(order, (vec<str>{"a", "b"}));
}

TEST(ToolHooksBefore, ThrowingHandlerBlocksWithItsMessage) {
    ToolHooks hooks;
    bool later_ran = false;
    Subscription a = hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) -> opt<BeforeToolCallResult> {
        throw s::runtime_error("policy exploded");
    });
    Subscription b = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        later_ran = true;
        return opt<BeforeToolCallResult>{};
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    EXPECT_EQ(hooks.run_before(ctx, CancelToken{}), (opt<BeforeToolCallResult>{BeforeToolCallResult{true, "policy exploded"}}));
    EXPECT_FALSE(later_ran) << "fail closed";
}

TEST(ToolHooksBefore, NonStdExceptionIsUnknownError) {
    ToolHooks hooks;
    Subscription a = hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) -> opt<BeforeToolCallResult> {
        throw 42;
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    EXPECT_EQ(hooks.run_before(ctx, CancelToken{}), (opt<BeforeToolCallResult>{BeforeToolCallResult{true, "unknown error"}}));
}

TEST(ToolHooksBefore, SubscriptionRemovesTheHandler) {
    ToolHooks hooks;
    Subscription block = hooks.on_before_tool_call([](BeforeToolCallContext&, CancelToken) {
        return opt<BeforeToolCallResult>{BeforeToolCallResult{true, ""}};
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    ASSERT_TRUE(hooks.run_before(ctx, CancelToken{}).has_value());
    block.reset();
    EXPECT_EQ(hooks.run_before(ctx, CancelToken{}), s::nullopt);
    EXPECT_TRUE(hooks.empty());
}

TEST(ToolHooksBefore, HandlerGetsTheCancelToken) {
    ToolHooks hooks;
    bool saw_cancelled = false;
    Subscription a = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken cancel) {
        saw_cancelled = cancel.is_cancelled();
        return opt<BeforeToolCallResult>{};
    });
    CancelToken cancel;
    cancel.cancel();
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    (void)hooks.run_before(ctx, cancel);
    EXPECT_TRUE(saw_cancelled);
}

// ===========================================================================
// run_after
// ===========================================================================

TEST(ToolHooksAfter, NoHandlersKeepsTheResult) {
    ToolHooks hooks;
    Scene sc;
    EXPECT_EQ(hooks.run_after(sc.after(), CancelToken{}), sc.result);
}

TEST(ToolHooksAfter, NoOpinionKeepsTheResult) {
    ToolHooks hooks;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        return opt<AfterToolCallResult>{};
    });
    Scene sc;
    EXPECT_EQ(hooks.run_after(sc.after(), CancelToken{}), sc.result);
}

TEST(ToolHooksAfter, ContentOnlyOverride) {
    ToolHooks hooks;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        AfterToolCallResult r;
        r.content = vec<ai::UserContent>{ai::TextContent{"redacted"}};
        return opt<AfterToolCallResult>{r};
    });
    Scene sc;
    ToolResult out = hooks.run_after(sc.after(), CancelToken{});
    EXPECT_EQ(out, (ToolResult{{ai::TextContent{"redacted"}}, sc.result.details, false}));
}

TEST(ToolHooksAfter, DetailsOnlyOverride) {
    ToolHooks hooks;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        AfterToolCallResult r;
        r.details = j::Value("d");
        return opt<AfterToolCallResult>{r};
    });
    Scene sc;
    ToolResult out = hooks.run_after(sc.after(), CancelToken{});
    EXPECT_EQ(out, (ToolResult{sc.result.content, j::Value("d"), false}));
}

TEST(ToolHooksAfter, IsErrorOnlyOverride) {
    ToolHooks hooks;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        AfterToolCallResult r;
        r.is_error = true;
        return opt<AfterToolCallResult>{r};
    });
    Scene sc;
    ToolResult out = hooks.run_after(sc.after(), CancelToken{});
    EXPECT_EQ(out, (ToolResult{sc.result.content, sc.result.details, true}));
}

TEST(ToolHooksAfter, HandlersChainOnTheMergedResult) {
    ToolHooks hooks;
    ToolResult second_saw;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        AfterToolCallResult r;
        r.content = vec<ai::UserContent>{ai::TextContent{"first"}};
        return opt<AfterToolCallResult>{r};
    });
    Subscription b = hooks.on_after_tool_call([&](const AfterToolCallContext& c, CancelToken) {
        second_saw = c.result;
        AfterToolCallResult r;
        r.details = j::Value("second");
        return opt<AfterToolCallResult>{r};
    });
    Scene sc;
    ToolResult out = hooks.run_after(sc.after(), CancelToken{});
    EXPECT_EQ(second_saw, (ToolResult{{ai::TextContent{"first"}}, sc.result.details, false}));
    EXPECT_EQ(out, (ToolResult{{ai::TextContent{"first"}}, j::Value("second"), false}));
}

TEST(ToolHooksAfter, ThrowingHandlerBecomesTheErrorResultAndStops) {
    ToolHooks hooks;
    bool later_ran = false;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) -> opt<AfterToolCallResult> {
        throw s::runtime_error("audit failed");
    });
    Subscription b = hooks.on_after_tool_call([&](const AfterToolCallContext&, CancelToken) {
        later_ran = true;
        return opt<AfterToolCallResult>{};
    });
    Scene sc;
    ToolResult out = hooks.run_after(sc.after(), CancelToken{});
    EXPECT_EQ(out.content, (vec<ai::UserContent>{ai::TextContent{"audit failed"}}));
    EXPECT_TRUE(out.is_error);
    EXPECT_TRUE(out.details.is_object());
    EXPECT_FALSE(later_ran);
}

TEST(ToolHooksAfter, SubscriptionRemovesTheHandler) {
    ToolHooks hooks;
    Subscription a = hooks.on_after_tool_call([](const AfterToolCallContext&, CancelToken) {
        AfterToolCallResult r;
        r.is_error = true;
        return opt<AfterToolCallResult>{r};
    });
    Scene sc;
    EXPECT_TRUE(hooks.run_after(sc.after(), CancelToken{}).is_error);
    a.reset();
    EXPECT_FALSE(hooks.run_after(sc.after(), CancelToken{}).is_error);
    EXPECT_TRUE(hooks.empty());
}

TEST(ToolHooks, HandlerMayRegisterAnotherWithoutDeadlock) {
    ToolHooks hooks;
    vec<Subscription> added;
    int inner_calls = 0;
    Subscription a = hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
        if (added.empty())
            added.push_back(hooks.on_before_tool_call([&](BeforeToolCallContext&, CancelToken) {
                ++inner_calls;
                return opt<BeforeToolCallResult>{};
            }));
        return opt<BeforeToolCallResult>{};
    });
    Scene sc;
    BeforeToolCallContext ctx = sc.before();
    (void)hooks.run_before(ctx, CancelToken{});
    EXPECT_EQ(inner_calls, 0) << "the change applies to the next call";
    (void)hooks.run_before(ctx, CancelToken{});
    EXPECT_EQ(inner_calls, 1);
}
