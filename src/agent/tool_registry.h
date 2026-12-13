#ifndef AGENT_TOOL_REGISTRY_H
#define AGENT_TOOL_REGISTRY_H

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <agent/tool.h>
#include <ai/types.h>
#include <util/aliases.h>
#include <util/subscription.h>

// The tools the agent can execute, by name.  One of the registries M17's
// extensions plug into (TODO.md §0.2); built-in tools register the same way.
//
// Overrides stack (Pi's tool-override.ts example: an extension replaces `read`
// with a logging version):
//  - add() with a name that is already registered *shadows* the current tool;
//    find() returns the newest registration of each name
//  - destroying a registration's Subscription removes just that registration:
//    removing the newest one makes the previous one visible again, removing a
//    shadowed one changes nothing visible.  So unloading an extension restores
//    what it overrode
//  - a name keeps the position where it was first registered (while any
//    registration of it is alive); tools() lists names in that order
//
// Thread-safe: tools can be added or removed while the agent is idle
// (Pi's dynamic-tools.ts), and lookups may come from tool threads (M8).
// find() hands out shared pointers, so a tool replaced mid-call finishes with
// the version it started with.
//
// TODO(M5): every member below is a stub (see tool_registry.cpp); the contract
// here is what test/agent/tool_registry_test.cpp checks.

namespace pi::agent {

struct ToolRegistry {
  ToolRegistry() = default;
  ToolRegistry(const ToolRegistry&)            = delete;
  ToolRegistry& operator=(const ToolRegistry&) = delete;

  // Register `tool`; keep the returned handle alive as long as it should stay.
  [[nodiscard]] util::Subscription add(AgentTool tool);

  // The visible tool named `name`, or nullptr.
  sptr<const AgentTool> find(strv name) const;

  // Every visible tool, in first-registration order of their names.
  vec<sptr<const AgentTool>> tools() const;

  // to_llm_tool of tools(), in the same order: what the model is told it can call.
  vec<ai::Tool> definitions() const;

  // Number of visible tools (names).
  s::size_t size() const;

private:
  struct Registration {
    uint64_t              id = 0;
    sptr<const AgentTool> tool;
  };
  struct Entry {
    str               name;
    vec<Registration> stack;  // back() is visible
  };

  void remove(uint64_t id);

  mutable s::mutex mMutex;
  vec<Entry>       mEntries;
  uint64_t         mNextId = 1;
};

}  // namespace pi::agent

#endif  // AGENT_TOOL_REGISTRY_H
