#ifndef UTIL_SUBSCRIPTION_H
#define UTIL_SUBSCRIPTION_H

#include <functional>

#include <util/aliases.h>

namespace pi::util {

// RAII handle for something registered in a registry: a tool, a tool hook,
// later a provider, a slash command or a keybinding (TODO.md §0.2).  Destroying
// it, or calling reset(), runs the unregister callback once.  That is how
// /reload (M17) drops everything an extension added: it destroys the
// extension's subscriptions.
//
// Move-only.  A moved-from or default-constructed Subscription is empty and
// does nothing when destroyed.  Moving into a non-empty Subscription releases
// the old registration first.
//
// The registry must outlive its subscriptions (registries capture `this` in
// the callback).
//
// TODO(M5): every member below is a stub (see subscription.cpp); the contract
// here is what test/util/subscription_test.cpp checks.
struct Subscription {
  Subscription() = default;
  explicit Subscription(s::function<void()> unsubscribe);

  Subscription(Subscription&& other) noexcept;
  Subscription& operator=(Subscription&& other) noexcept;
  Subscription(const Subscription&)            = delete;
  Subscription& operator=(const Subscription&) = delete;

  ~Subscription();

  // Run the unregister callback now (once); the handle becomes empty.
  void reset();

  // True while the handle still holds a registration.
  bool active() const;
  explicit operator bool() const { return active(); }

private:
  s::function<void()> mUnsubscribe;
};

}  // namespace pi::util

#endif  // UTIL_SUBSCRIPTION_H
