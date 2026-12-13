#include <agent/tool_registry.h>

#include <atomic>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <util/aliases.h>
#include <util/subscription.h>

// TODO(M5): every test here fails until the stubs in agent/tool_registry.cpp
// (and util/subscription.cpp) are implemented.  The override stack follows Pi
// v1.5.0's tool-override.ts / dynamic-tools.ts extension examples.

using namespace pi::agent;
using pi::util::Subscription;
namespace ai = pi::ai;
namespace j = pi::json;

namespace {
AgentTool tool(str name, str description = "") {
    AgentTool t;
    t.name = s::move(name);
    t.label = t.name;
    t.description = s::move(description);
    t.execute = [](strv, const j::Value&, pi::util::CancelToken, const ToolUpdateFn&) { return ToolResult{}; };
    return t;
}

vec<str> names(const ToolRegistry& r) {
    vec<str> out;
    for (const sptr<const AgentTool>& t : r.tools()) out.push_back(t ? t->name : "<null>");
    return out;
}

str description_of(const ToolRegistry& r, strv name) {
    sptr<const AgentTool> t = r.find(name);
    return t ? t->description : "<missing>";
}
}  // namespace

TEST(ToolRegistry, EmptyRegistry) {
    ToolRegistry r;
    EXPECT_EQ(r.size(), 0u);
    EXPECT_EQ(r.find("read"), nullptr);
    EXPECT_TRUE(r.tools().empty());
    EXPECT_TRUE(r.definitions().empty());
}

TEST(ToolRegistry, AddAndFind) {
    ToolRegistry r;
    Subscription s1 = r.add(tool("read", "reads"));
    EXPECT_TRUE(s1.active());
    EXPECT_EQ(r.size(), 1u);
    ASSERT_NE(r.find("read"), nullptr);
    EXPECT_EQ(r.find("read")->description, "reads");
    EXPECT_EQ(r.find("ls"), nullptr);
}

TEST(ToolRegistry, ToolsAndDefinitionsInRegistrationOrder) {
    ToolRegistry r;
    Subscription a = r.add(tool("read", "r"));
    Subscription b = r.add(tool("ls", "l"));
    Subscription c = r.add(tool("bash", "b"));
    EXPECT_EQ(names(r), (vec<str>{"read", "ls", "bash"}));
    vec<ai::Tool> defs = r.definitions();
    ASSERT_EQ(defs.size(), 3u);
    EXPECT_EQ(defs[0].name, "read");
    EXPECT_EQ(defs[0].description, "r");
    EXPECT_EQ(defs[1].name, "ls");
    EXPECT_EQ(defs[2].name, "bash");
}

TEST(ToolRegistry, DestroyingTheSubscriptionRemovesTheTool) {
    ToolRegistry r;
    Subscription keep = r.add(tool("read"));
    {
        Subscription gone = r.add(tool("ls"));
        EXPECT_EQ(r.size(), 2u);
    }
    EXPECT_EQ(r.size(), 1u);
    EXPECT_EQ(r.find("ls"), nullptr);
    EXPECT_EQ(names(r), (vec<str>{"read"}));
}

TEST(ToolRegistry, ResetRemovesTheTool) {
    ToolRegistry r;
    Subscription sub = r.add(tool("read"));
    sub.reset();
    EXPECT_FALSE(sub.active());
    EXPECT_EQ(r.find("read"), nullptr);
    EXPECT_EQ(r.size(), 0u);
}

TEST(ToolRegistry, SameNameShadowsAndRestoresWhenTheNewerOneGoes) {
    ToolRegistry r;
    Subscription original = r.add(tool("read", "v1"));
    {
        Subscription override_ = r.add(tool("read", "v2"));
        EXPECT_EQ(r.size(), 1u) << "an override doesn't add a second name";
        EXPECT_EQ(description_of(r, "read"), "v2");
    }
    EXPECT_EQ(description_of(r, "read"), "v1");
    EXPECT_EQ(r.size(), 1u);
}

TEST(ToolRegistry, RemovingAShadowedRegistrationChangesNothingVisible) {
    ToolRegistry r;
    Subscription original = r.add(tool("read", "v1"));
    Subscription override_ = r.add(tool("read", "v2"));
    original.reset();
    EXPECT_EQ(description_of(r, "read"), "v2");
    override_.reset();
    EXPECT_EQ(r.find("read"), nullptr);
    EXPECT_EQ(r.size(), 0u);
}

TEST(ToolRegistry, NameKeepsItsFirstPositionWhenOverridden) {
    ToolRegistry r;
    Subscription a = r.add(tool("read", "v1"));
    Subscription b = r.add(tool("ls"));
    Subscription c = r.add(tool("read", "v2"));
    EXPECT_EQ(names(r), (vec<str>{"read", "ls"}));
    vec<ai::Tool> defs = r.definitions();
    ASSERT_EQ(defs.size(), 2u);
    EXPECT_EQ(defs[0].description, "v2");
}

TEST(ToolRegistry, ReregisteredNameAfterFullRemovalMovesToTheEnd) {
    ToolRegistry r;
    Subscription a = r.add(tool("read"));
    Subscription b = r.add(tool("ls"));
    a.reset();
    Subscription c = r.add(tool("read"));
    EXPECT_EQ(names(r), (vec<str>{"ls", "read"}));
}

TEST(ToolRegistry, FoundPointerSurvivesReplacementAndRemoval) {
    ToolRegistry r;
    Subscription original = r.add(tool("read", "v1"));
    sptr<const AgentTool> held = r.find("read");
    ASSERT_NE(held, nullptr);
    Subscription override_ = r.add(tool("read", "v2"));
    original.reset();
    override_.reset();
    EXPECT_EQ(held->description, "v1") << "a tool replaced mid-call finishes with the version it started with";
}

TEST(ToolRegistry, MovedSubscriptionStillOwnsTheRegistration) {
    ToolRegistry r;
    Subscription moved;
    {
        Subscription sub = r.add(tool("read"));
        moved = s::move(sub);
        EXPECT_FALSE(sub.active());
    }
    EXPECT_NE(r.find("read"), nullptr) << "the moved-from handle must not unregister";
    moved.reset();
    EXPECT_EQ(r.find("read"), nullptr);
}

TEST(ToolRegistry, ConcurrentAddAndFind) {
    ToolRegistry r;
    constexpr int THREADS = 4;
    constexpr int PER_THREAD = 50;
    vec<vec<Subscription>> subs(THREADS);
    s::atomic<int> found{0};
    {
        vec<s::jthread> threads;
        for (int t = 0; t < THREADS; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < PER_THREAD; ++i) {
                    str name = s::format("t{}_{}", t, i);
                    subs[t].push_back(r.add(tool(name)));
                    if (r.find(name) != nullptr) ++found;
                    (void)r.tools();
                }
            });
        }
    }
    EXPECT_EQ(found.load(), THREADS * PER_THREAD);
    EXPECT_EQ(r.size(), static_cast<s::size_t>(THREADS * PER_THREAD));
    subs.clear();
    EXPECT_EQ(r.size(), 0u);
}
