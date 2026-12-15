#include <chrono>
#include <cstdint>

#include "../test_util.h"
#include "tick_clock.h"

namespace {

using Ns = std::chrono::nanoseconds;

constexpr int64_t kPeriodNs = 15'625'000;

TickClock::Clock::time_point At(int64_t ns) {
    return TickClock::Clock::time_point{} + Ns(ns);
}

} // namespace

TEST(ticks_due_follow_period) {
    TickClock clock(At(0));
    CHECK_EQ(clock.TicksDue(At(0)), 0);
    CHECK_EQ(clock.TicksDue(At(kPeriodNs)), 1);
    // 46.875 ms is the third deadline: two more ticks since the first call.
    CHECK_EQ(clock.TicksDue(At(3 * kPeriodNs)), 2);
    CHECK_EQ(clock.TicksDue(At(4 * kPeriodNs)), 1);
    CHECK_EQ(clock.TicksDue(At(4 * kPeriodNs + 1)), 0);
}

TEST(hitch_caps_catchup) {
    TickClock clock(At(0));
    CHECK_EQ(clock.TicksDue(At(1'000'000'000)), TickClock::MAX_CATCHUP);
    // The schedule re-anchored at the resume instant, not at the missed ticks.
    CHECK_EQ(clock.TicksDue(At(1'000'000'000 + kPeriodNs)), 1);
    CHECK_EQ(clock.TicksDue(At(1'000'000'000 + 2 * kPeriodNs)), 1);
}

TEST(catchup_at_limit_is_not_reanchored) {
    TickClock clock(At(0));
    CHECK_EQ(clock.TicksDue(At(TickClock::MAX_CATCHUP * kPeriodNs)),
             TickClock::MAX_CATCHUP);
    CHECK_EQ(clock.TicksDue(At((TickClock::MAX_CATCHUP + 1) * kPeriodNs)), 1);
}

TEST(millis_until_next) {
    TickClock clock(At(0));
    CHECK_EQ(clock.MillisUntilNext(At(0)), 15);          // a full period ahead
    CHECK_EQ(clock.MillisUntilNext(At(kPeriodNs)), 0);   // due right now
    CHECK_EQ(clock.TicksDue(At(kPeriodNs)), 1);
    CHECK_EQ(clock.MillisUntilNext(At(kPeriodNs)), 15);  // just after a tick
    CHECK_EQ(clock.MillisUntilNext(At(kPeriodNs + 1'000'000)), 14);
    CHECK_EQ(clock.MillisUntilNext(At(2 * kPeriodNs)), 0);
}
