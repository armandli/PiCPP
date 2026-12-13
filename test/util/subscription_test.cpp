// TODO(M5): every test here fails until the stubs in util/subscription.cpp are
// implemented.  No Pi counterpart: PiCPP's registry handle (TODO.md §0.2).

#include <util/subscription.h>

#include <utility>

#include <gtest/gtest.h>

#include <util/aliases.h>

using pi::util::Subscription;

// ===========================================================================
// Lifetime
// ===========================================================================

TEST(Subscription, DefaultIsEmpty) {
    Subscription sub;
    EXPECT_FALSE(sub.active());
    EXPECT_FALSE(static_cast<bool>(sub));
    sub.reset();  // no-op, no crash
}

TEST(Subscription, ActiveWhileHoldingACallback) {
    Subscription sub([] {});
    EXPECT_TRUE(sub.active());
    EXPECT_TRUE(static_cast<bool>(sub));
}

TEST(Subscription, DestructorUnsubscribesOnce) {
    int calls = 0;
    {
        Subscription sub([&] { ++calls; });
        EXPECT_EQ(calls, 0);
    }
    EXPECT_EQ(calls, 1);
}

TEST(Subscription, ResetUnsubscribesOnceAndEmpties) {
    int calls = 0;
    {
        Subscription sub([&] { ++calls; });
        sub.reset();
        EXPECT_EQ(calls, 1);
        EXPECT_FALSE(sub.active());
        sub.reset();
        EXPECT_EQ(calls, 1);
    }
    EXPECT_EQ(calls, 1) << "destructor after reset() must not call again";
}

// ===========================================================================
// Moves
// ===========================================================================

TEST(Subscription, MoveConstructTransfersOwnership) {
    int calls = 0;
    {
        Subscription a([&] { ++calls; });
        Subscription b(s::move(a));
        EXPECT_FALSE(a.active());  // NOLINT(bugprone-use-after-move)
        EXPECT_TRUE(b.active());
        EXPECT_EQ(calls, 0);
    }
    EXPECT_EQ(calls, 1);
}

TEST(Subscription, MoveAssignReleasesTheOldRegistrationFirst) {
    int first = 0, second = 0;
    {
        Subscription a([&] { ++first; });
        Subscription b([&] { ++second; });
        a = s::move(b);
        EXPECT_EQ(first, 1) << "a's own registration is released on assignment";
        EXPECT_EQ(second, 0);
        EXPECT_TRUE(a.active());
        EXPECT_FALSE(b.active());  // NOLINT(bugprone-use-after-move)
    }
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 1);
}

TEST(Subscription, MoveAssignIntoEmpty) {
    int calls = 0;
    Subscription a;
    a = Subscription([&] { ++calls; });
    EXPECT_TRUE(a.active());
    a.reset();
    EXPECT_EQ(calls, 1);
}

TEST(Subscription, MovedFromDestroysQuietly) {
    int calls = 0;
    Subscription keeper;
    {
        Subscription a([&] { ++calls; });
        keeper = s::move(a);
    }
    EXPECT_EQ(calls, 0) << "moved-from handle must not unsubscribe";
    keeper.reset();
    EXPECT_EQ(calls, 1);
}

TEST(Subscription, SelfMoveAssignKeepsTheRegistration) {
    int calls = 0;
    Subscription a([&] { ++calls; });
    Subscription& ref = a;
    a = s::move(ref);
    EXPECT_EQ(calls, 0);
    EXPECT_TRUE(a.active());
}

TEST(Subscription, VectorOfSubscriptionsReleasesAll) {
    int calls = 0;
    {
        vec<Subscription> subs;
        for (int i = 0; i < 5; ++i) subs.emplace_back([&] { ++calls; });
        EXPECT_EQ(calls, 0) << "growing the vector moves, never unsubscribes";
    }
    EXPECT_EQ(calls, 5);
}
