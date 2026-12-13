#include <util/subscription.h>

namespace pi::util {

// TODO(M5): implement (see header).

Subscription::Subscription(s::function<void()> unsubscribe)
  : mUnsubscribe(s::move(unsubscribe)) {}

Subscription::Subscription(Subscription&& other) noexcept {
  (void)other;
}

Subscription& Subscription::operator=(Subscription&& other) noexcept {
  (void)other;
  return *this;
}

Subscription::~Subscription() {}

void Subscription::reset() {}

bool Subscription::active() const {
  return false;
}

}  // namespace pi::util
