#include <cmath>
#include <cstdint>
#include <limits>
#include <ostream>

#include "../test_util.h"
#include "input_clock.h"
#include "interp_clock.h"

namespace sim {

std::ostream& operator<<(std::ostream& os, InputClock::ResyncAction action) {
    switch (action) {
    case InputClock::ResyncAction::JUMP:
        return os << "JUMP";
    case InputClock::ResyncAction::PAUSE:
        return os << "PAUSE";
    case InputClock::ResyncAction::RENUMBER:
        return os << "RENUMBER";
    }
    return os << "?";
}

} // namespace sim

namespace {

// std::*_distribution algorithms differ between libstdc++ and MSVC, and the
// same tests run on both, so jitter comes from this fixed-seed LCG instead.
class Lcg {
public:
    explicit Lcg(uint32_t seed) : state_(seed) {}
    uint32_t Next() {
        state_ = state_ * 1664525u + 1013904223u;
        return state_;
    }
    double Symmetric(double magnitude) {
        const double unit = static_cast<double>(Next() >> 8) / 16777216.0;
        return (unit * 2.0 - 1.0) * magnitude;
    }

private:
    uint32_t state_;
};

double TickSeconds() { return 1.0 / sim::TICK_RATE; }

// Regular 1/64 s arrivals for 2 s; returns |out - analytic target| at the last
// frame, where offset is simply the constant 0.05 s added to each arrival.
double SettleError(double frameTime) {
    sim::InterpClock clock;
    const double offset = 0.05;
    const double firstArrival = 1000.0 / sim::TICK_RATE + offset;
    const double endTime = firstArrival + 2.0;
    int next = 0;
    uint32_t newestTick = 1000;
    bool haveData = false;
    double out = 0.0;
    double lastNow = 0.0;
    for (double now = firstArrival; now <= endTime; now += frameTime) {
        while (firstArrival + next * TickSeconds() <= now) {
            clock.OnSnapshot(1000u + static_cast<uint32_t>(next),
                             firstArrival + next * TickSeconds());
            newestTick = 1000u + static_cast<uint32_t>(next);
            haveData = true;
            ++next;
        }
        if (!haveData) {
            continue;
        }
        if (!clock.Advance(now, newestTick, out)) {
            return 1e9;
        }
        lastNow = now;
    }
    const double target =
        (lastNow - offset) * sim::TICK_RATE - clock.DelayTicks();
    return std::fabs(out - target);
}

void CheckAdvanceStep(double frameTime, uint32_t seed) {
    sim::InterpClock clock;
    Lcg rng(seed);
    const int snapshots = 192;
    double arrivals[snapshots];
    for (int i = 0; i < snapshots; ++i) {
        arrivals[i] = 0.05 + i * TickSeconds() + rng.Symmetric(0.010);
    }

    const double minStep = 0.9 * sim::TICK_RATE * frameTime;
    const double maxStep = 1.1 * sim::TICK_RATE * frameTime;
    const double endTime = 0.05 + snapshots * TickSeconds();
    int next = 0;
    uint32_t newestTick = 0;
    bool haveTick = false;
    bool havePrev = false;
    double prevOut = 0.0;
    int frames = 0;
    for (double now = 0.0; now < endTime; now += frameTime) {
        while (next < snapshots && arrivals[next] <= now) {
            clock.OnSnapshot(1000u + static_cast<uint32_t>(next),
                             arrivals[next]);
            newestTick = 1000u + static_cast<uint32_t>(next);
            haveTick = true;
            ++next;
        }
        if (!haveTick) {
            continue;
        }
        double out = 0.0;
        CHECK(clock.Advance(now, newestTick, out));
        if (havePrev) {
            const double step = out - prevOut;
            CHECK(step >= minStep);
            CHECK(step <= maxStep);
        }
        prevOut = out;
        havePrev = true;
        ++frames;
    }
    CHECK(static_cast<double>(frames) > 2.0 / frameTime);
}

} // namespace

TEST(time_scale_speeds_up_when_lead_low) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    const double scale = clock.TimeScale();
    CHECK(scale > 1.0);
    CHECK(scale <= 1.03);
}

TEST(time_scale_slows_when_lead_high) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 4.0f, 0, 100);
    const double scale = clock.TimeScale();
    CHECK(scale < 1.0);
    CHECK(scale >= 0.97);
}

TEST(time_scale_deadband) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 1.6f, 0, 100);
    CHECK_EQ(clock.TimeScale(), 1.0);
}

TEST(time_scale_exact_values) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    CHECK_NEAR(clock.TimeScale(), 1.015, 1e-12);
    clock.OnSnapshot(2, 4.0f, 0, 101);
    CHECK_NEAR(clock.TimeScale(), 0.975, 1e-12);
    // The deadband includes its 0.25-tick edge; just outside it the 0.01 gain
    // applies.
    clock.OnSnapshot(3, 1.25f, 0, 102);
    CHECK_EQ(clock.TimeScale(), 1.0);
    clock.OnSnapshot(4, 1.8f, 0, 103);
    CHECK_NEAR(clock.TimeScale(), 0.997, 1e-6);
}

TEST(time_scale_clamps) {
    sim::InputClock slow;
    slow.OnSnapshot(1, 9.0f, 0, 100);
    CHECK_NEAR(slow.TimeScale(), 0.97, 1e-12);

    sim::InputClock fast;
    fast.OnSnapshot(1, 0.0f, 0, 100);
    uint32_t tick = 1;
    for (uint16_t underruns = 1; underruns <= 5; ++underruns) {
        ++tick;
        fast.OnSnapshot(tick, 0.0f, underruns, 100 + tick);
    }
    CHECK_EQ(fast.TargetLead(), 6.0f);
    fast.OnSnapshot(7, -1.0f, 5, 107);
    CHECK_NEAR(fast.TimeScale(), 1.03, 1e-12);
}

TEST(underruns_raise_target) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    clock.OnSnapshot(2, 0.0f, 3, 101);
    CHECK_EQ(clock.TargetLead(), 2.5f);
}

TEST(underrun_increase_bounds) {
    sim::InputClock raise;
    raise.OnSnapshot(1, 0.0f, 0, 100);
    raise.OnSnapshot(2, 0.0f, 32767, 101);
    CHECK_EQ(raise.TargetLead(), 2.5f);

    sim::InputClock ignore;
    ignore.OnSnapshot(1, 0.0f, 0, 100);
    ignore.OnSnapshot(2, 0.0f, 32768, 101);
    CHECK_EQ(ignore.TargetLead(), 1.5f);
}

TEST(target_lead_cap) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    uint16_t underruns = 0;
    for (uint32_t tick = 2; tick <= 8; ++tick) {
        ++underruns;
        clock.OnSnapshot(tick, 0.0f, underruns, 100 + tick);
    }
    CHECK_EQ(clock.TargetLead(), 6.0f);
}

TEST(target_relaxes_after_quiet_period) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    clock.OnSnapshot(2, 0.0f, 3, 101);
    CHECK_EQ(clock.TargetLead(), 2.5f);
    for (uint32_t tick = 3; tick <= 2 + sim::TICK_RATE * 5; ++tick) {
        clock.OnSnapshot(tick, 0.0f, 3, 100 + tick);
    }
    CHECK_EQ(clock.TargetLead(), 2.25f);
}

TEST(target_relaxes_on_snapshot_time) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    clock.OnSnapshot(2, 0.0f, 1, 101);
    CHECK_EQ(clock.TargetLead(), 2.5f);
    // 159 snapshots two ticks apart: 318 elapsed ticks, still short of 5 s.
    uint32_t tick = 2;
    for (int i = 0; i < 159; ++i) {
        tick += 2;
        clock.OnSnapshot(tick, 0.0f, 1, 100 + tick);
    }
    CHECK_EQ(tick, 320u);
    CHECK_EQ(clock.TargetLead(), 2.5f);
    clock.OnSnapshot(321, 0.0f, 1, 421);
    CHECK_EQ(clock.TargetLead(), 2.5f);
    clock.OnSnapshot(322, 0.0f, 1, 422);
    CHECK_EQ(clock.TargetLead(), 2.25f);
}

TEST(target_lead_floor) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    clock.OnSnapshot(2, 0.0f, 1, 101);
    CHECK_EQ(clock.TargetLead(), 2.5f);
    clock.OnSnapshot(2 + 2000, 0.0f, 1, 500);
    CHECK_EQ(clock.TargetLead(), 1.5f);
    clock.OnSnapshot(2 + 4000, 0.0f, 1, 600);
    CHECK_EQ(clock.TargetLead(), 1.5f);
}

TEST(relax_handles_huge_tick_jump) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    clock.OnSnapshot(2, 0.0f, 1, 101);
    CHECK_EQ(clock.TargetLead(), 2.5f);
    // A 2^30-tick forward jump is accepted by TickNewer; relax must not loop
    // over it one 320-tick window at a time.
    clock.OnSnapshot(2u + (1u << 30), 0.0f, 1, 500);
    CHECK_EQ(clock.TargetLead(), 1.5f);
}

TEST(underrun_wrap_not_an_increase) {
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 0, 100);
    // A backwards wrap is a modular delta of 65535, above the +32767 limit.
    clock.OnSnapshot(2, 0.0f, 65535, 101);
    CHECK_EQ(clock.TargetLead(), 1.5f);
    clock.OnSnapshot(3, 0.0f, 65535, 102);
    CHECK_EQ(clock.TargetLead(), 1.5f);
    clock.OnSnapshot(4, 0.0f, 40000, 103);
    CHECK_EQ(clock.TargetLead(), 1.5f);
}

TEST(underrun_forward_wrap_is_increase) {
    // 65535 -> 0 is a modular delta of +1, so it is an increase (protocol.h
    // documents the same rule for the counter).
    sim::InputClock clock;
    clock.OnSnapshot(1, 0.0f, 65535, 100);
    clock.OnSnapshot(2, 0.0f, 0, 101);
    CHECK_EQ(clock.TargetLead(), 2.5f);
}

TEST(resync_on_large_error) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 12.0f, 0, 500);
    CHECK(clock.NeedsResync());
}

TEST(resync_below_minus_one) {
    sim::InputClock clock;
    clock.OnSnapshot(100, -2.0f, 0, 500);
    CHECK(clock.NeedsResync());
}

TEST(resync_when_client_not_ahead) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 1.5f, 0, 100);
    CHECK(clock.NeedsResync());
}

TEST(resync_suppressed_after_resync) {
    sim::InputClock clock;
    clock.OnSnapshot(110, 12.0f, 0, 500);
    CHECK(clock.NeedsResync());
    clock.OnResync(110);
    clock.OnSnapshot(111, 12.0f, 0, 501);
    CHECK(!clock.NeedsResync());
    clock.OnSnapshot(117, 12.0f, 0, 507);
    CHECK(!clock.NeedsResync());
    clock.OnSnapshot(118, 12.0f, 0, 508);
    CHECK(clock.NeedsResync());
}

TEST(resync_when_client_not_ahead_during_suppression) {
    sim::InputClock clock;
    clock.OnSnapshot(110, 12.0f, 0, 500);
    clock.OnResync(110);
    clock.OnSnapshot(111, 12.0f, 0, 111);
    CHECK(clock.NeedsResync());
}

TEST(time_scale_held_during_resync_suppression) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 0.0f, 0, 500);
    clock.OnResync(110);
    clock.OnSnapshot(105, -3.0f, 0, 505);
    CHECK_EQ(clock.TimeScale(), 1.0);
    clock.OnSnapshot(117, -3.0f, 0, 517);
    CHECK_EQ(clock.TimeScale(), 1.0);
    clock.OnSnapshot(118, -3.0f, 0, 518);
    CHECK_NEAR(clock.TimeScale(), 1.03, 1e-12);
}

TEST(resync_tick_lead_based) {
    sim::InputClock clock;
    clock.OnSnapshot(100, -2.4f, 0, 500);
    CHECK(clock.NeedsResync());
    // P0 is the next tick to predict: 500 + 1 + lround(1.5 - (-2.4)).
    CHECK_EQ(clock.ResyncTick(500, 100, 0.1), 505u);
}

TEST(resync_tick_saturated_lead_falls_back) {
    sim::InputClock clock;
    clock.OnSnapshot(100, -64.0f, 0, 500);
    CHECK(clock.NeedsResync());
    CHECK_EQ(clock.ResyncTick(500, 100, 0.1), 112u);
    CHECK_EQ(clock.ResyncTick(500, 100, 0.1),
             sim::InputClock::SeedTick(100, 0.1, 1.5f));
}

TEST(resync_tick_jump_back) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 12.0f, 0, 500);
    CHECK(clock.NeedsResync());
    // lround(1.5 - 12) = -11; +1 because the result is the next tick.
    CHECK_EQ(clock.ResyncTick(500, 100, 0.1), 490u);
}

TEST(resync_tick_lead_rounds_half_away) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 10.0f, 0, 500);
    CHECK(clock.NeedsResync());
    // 500 + 1 + lround(1.5 - 10) = 501 - 9; lround(-8.5) is half away from 0.
    CHECK_EQ(clock.ResyncTick(500, 100, 0.1), 492u);
}

TEST(resync_behind_uses_seed_tick) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 1.5f, 0, 100);
    CHECK(clock.NeedsResync());
    // The lead looks fine, so only the behind trigger can explain a resync;
    // the lead-based formula would return clientTick + 1 (101).
    CHECK_EQ(clock.ResyncTick(100, 100, 0.1), 112u);
}

TEST(resync_behind_wins_over_lead_trigger) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 12.0f, 0, 100);
    CHECK(clock.NeedsResync());
    // Both triggers fire; the lead formula would send the client to 90,
    // further behind, so the seed must win.
    CHECK_EQ(clock.ResyncTick(100, 100, 0.1), 112u);
}

TEST(resync_action_table) {
    using Action = sim::InputClock::ResyncAction;
    struct Case {
        uint32_t p0;
        uint32_t newestTick;
        Action expected;
    };
    const Case cases[] = {
        {1002, 1000, Action::JUMP},                  // N+2: fill one tick
        {1001, 1000, Action::JUMP},                  // N+1: nothing to fill
        {1000, 1000, Action::PAUSE},                 // d = 1
        {985, 1000, Action::PAUSE},                  // d = 16
        {984, 1000, Action::RENUMBER},               // d = 17
        {0xFFFFFFF5u, 0xFFFFFFF0u, Action::JUMP},    // wrapped N+5
        {0xFFFFFFFEu, 3u, Action::PAUSE},            // d = 6
    };
    for (const Case& testCase : cases) {
        CHECK_EQ(sim::InputClock::ActionFor(testCase.p0, testCase.newestTick),
                 testCase.expected);
    }
}

TEST(stale_snapshot_changes_nothing) {
    sim::InputClock clock;
    clock.OnSnapshot(100, 0.0f, 0, 500);
    const double scale = clock.TimeScale();
    clock.OnSnapshot(99, -2.4f, 5000, 400);
    CHECK_EQ(clock.TargetLead(), 1.5f);
    CHECK_EQ(clock.TimeScale(), scale);
    CHECK(!clock.NeedsResync());
}

TEST(seed_tick) {
    CHECK_EQ(sim::InputClock::SeedTick(1000, 0.100, 1.5f), 1012u);
    // Lead is measured against serverTick + 1: at zero RTT the seed still
    // lands 1 + ceil(target) ticks ahead, never on the consuming tick.
    CHECK_EQ(sim::InputClock::SeedTick(100, 0.0, 1.5f), 103u);
}

TEST(seed_tick_reconnect_with_a_low_first_rtt_sample) {
    // 104 ms measured at connect, then a 9-tick trip. Leave at least
    // two ticks for redundancy before the lead feedback can respond.
    CHECK(sim::InputClock::SeedTick(3070, 0.104, 1.5f) >= 3071 + 9 + 2);
    CHECK_EQ(sim::InputClock::SeedTick(100, 0.004, 1.5f), 104u);
}

TEST(seed_tick_guards_rtt) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(sim::InputClock::SeedTick(1000, nan, 1.5f), 1003u);
    CHECK_EQ(sim::InputClock::SeedTick(1000, -1.0, 1.5f), 1003u);
    // 1e9 s is clamped to 2 s before the ceil, so the RTT leg is 128 ticks.
    CHECK_EQ(sim::InputClock::SeedTick(1000, 1e9, 1.5f), 1133u);
}

TEST(interp_regular_arrivals) {
    sim::InterpClock clock;
    for (uint32_t i = 0; i < 640; ++i) {
        clock.OnSnapshot(1000 + i, 10.0 + i * TickSeconds());
    }
    CHECK(clock.HasData());
    const double delay = clock.DelayTicks();
    CHECK(delay >= 2.0);
    CHECK(delay <= 2.25);
}

TEST(interp_first_advance_starts_at_target) {
    sim::InterpClock clock;
    clock.OnSnapshot(1000, 1000.0 / sim::TICK_RATE);
    clock.OnSnapshot(1001, 1001.0 / sim::TICK_RATE + 0.05);
    const double delay = clock.DelayTicks();
    CHECK_NEAR(delay, 2.32, 1e-12);
    double out = 0.0;
    const double now = 1001.0 / sim::TICK_RATE + 0.05;
    CHECK(clock.Advance(now, 1001, out));
    // After two samples the offset is 0.05 * 0.05, not the raw sample.
    const double target = (now - 0.0025) * sim::TICK_RATE - delay;
    CHECK_NEAR(out, target, 1e-9);
}

TEST(interp_advance_snap_boundary) {
    sim::InterpClock clock;
    const double start = 1000.0 / sim::TICK_RATE + 0.05;
    clock.OnSnapshot(1000, start);
    double out = 0.0;
    CHECK(clock.Advance(start, 1000, out));
    CHECK_NEAR(out, 998.0, 1e-9);
    // Exactly 4 ticks low: slew, and a zero frame leaves the render tick put.
    CHECK(clock.Advance(start - 4.0 / 64.0, 1000, out));
    CHECK_NEAR(out, 998.0, 1e-9);
    // 5 ticks low: hard snap to the target.
    CHECK(clock.Advance(start - 5.0 / 64.0, 1000, out));
    CHECK_NEAR(out, 993.0, 1e-6);
}

TEST(interp_extrapolation_cap) {
    sim::InterpClock clock;
    const double start = 1000.0 / sim::TICK_RATE + 0.05;
    clock.OnSnapshot(1000, start);
    double out = 0.0;
    CHECK(clock.Advance(start, 1000, out));
    CHECK_NEAR(out, 998.0, 1e-9);
    CHECK(clock.Advance(start + 1.0, 1000, out));
    CHECK_NEAR(out, 1006.4, 1e-9);
    CHECK(clock.Advance(start + 2.0, 1000, out));
    CHECK_NEAR(out, 1006.4, 1e-9);
}

TEST(interp_tick_floor) {
    sim::InterpClock clock;
    clock.OnSnapshot(1, 0.0);
    double out = 0.0;
    CHECK(clock.Advance(0.0, 1, out));
    CHECK_EQ(out, 1.0);
}

TEST(interp_deviation_uses_pre_update_offset) {
    sim::InterpClock clock;
    clock.OnSnapshot(1, 1.0 / sim::TICK_RATE);
    clock.OnSnapshot(2, 2.0 / sim::TICK_RATE + 0.05);
    // Pre-update deviation 0.05 gives jitter 0.0025 and delay 2.32; the
    // post-update offset would give 0.95x of that.
    CHECK_NEAR(clock.DelayTicks(), 2.32, 1e-12);
}

TEST(interp_delay_upper_clamp) {
    sim::InterpClock clock;
    clock.OnSnapshot(1, 1.0 / sim::TICK_RATE);
    clock.OnSnapshot(2, 2.0 / sim::TICK_RATE + 1.25);
    CHECK_EQ(clock.DelayTicks(), 6.0);
}

TEST(interp_jitter_bounded) {
    sim::InterpClock clock;
    Lcg rng(0x51F7u);
    const int snapshots = 640;
    double maxDelay = 0.0;
    for (int i = 0; i < snapshots; ++i) {
        const double arrival = 0.5 + i * TickSeconds() + rng.Symmetric(0.010);
        clock.OnSnapshot(1000u + static_cast<uint32_t>(i), arrival);
        if (i >= snapshots - 320) {
            const double delay = clock.DelayTicks();
            if (delay > maxDelay) {
                maxDelay = delay;
            }
        }
    }
    CHECK(maxDelay * 15.625 <= 50.0);
}

TEST(interp_advance_bounded) {
    CheckAdvanceStep(0.001, 0xAD10u);
    CheckAdvanceStep(1.0 / 60.0, 0xAD11u);
}

TEST(interp_settles_on_target_at_frame_rates) {
    CHECK(SettleError(1.0 / 30.0) < 0.1);
    CHECK(SettleError(1.0 / 60.0) < 0.1);
}

TEST(interp_long_frame_does_not_snap) {
    sim::InterpClock clock;
    const double offset = 0.05;
    const double firstArrival = 1000.0 / sim::TICK_RATE + offset;
    const double frameTime = 1.0 / 60.0;
    int next = 0;
    uint32_t newestTick = 1000;
    bool haveData = false;
    double out = 0.0;
    double prevOut = 0.0;
    double lastNow = firstArrival;
    for (int frame = 0; frame < 60; ++frame) {
        const double now = firstArrival + frame * frameTime;
        while (firstArrival + next * TickSeconds() <= now) {
            clock.OnSnapshot(1000u + static_cast<uint32_t>(next),
                             firstArrival + next * TickSeconds());
            newestTick = 1000u + static_cast<uint32_t>(next);
            haveData = true;
            ++next;
        }
        if (!haveData) {
            continue;
        }
        CHECK(clock.Advance(now, newestTick, out));
        prevOut = out;
        lastNow = now;
    }

    const double longNow = lastNow + 0.1;
    while (firstArrival + next * TickSeconds() <= longNow) {
        clock.OnSnapshot(1000u + static_cast<uint32_t>(next),
                         firstArrival + next * TickSeconds());
        newestTick = 1000u + static_cast<uint32_t>(next);
        ++next;
    }
    CHECK(clock.Advance(longNow, newestTick, out));
    const double target =
        (longNow - offset) * sim::TICK_RATE - clock.DelayTicks();
    const double step = out - prevOut;
    CHECK(step >= 0.95 * sim::TICK_RATE * 0.1 - 1e-9);
    CHECK(step <= 1.05 * sim::TICK_RATE * 0.1 + 1e-9);
    CHECK_NEAR(out, target, 0.1);
}

TEST(interp_delay_increase_no_stall) {
    sim::InterpClock clock;
    Lcg rng(0xD311u);
    const int snapshots = 256;
    double arrivals[snapshots];
    for (int i = 0; i < snapshots; ++i) {
        const double jitter = i < 64 ? 0.0 : rng.Symmetric(0.025);
        arrivals[i] = 0.05 + i * TickSeconds() + jitter;
    }

    const double frameTime = 0.001;
    const double endTime = 0.05 + snapshots * TickSeconds();
    int next = 0;
    uint32_t newestTick = 0;
    bool haveTick = false;
    bool havePrev = false;
    double prevOut = 0.0;
    double prevDelay = 0.0;
    bool haveDelay = false;
    double delayAfterRegular = 0.0;
    int frames = 0;
    int delayIncreaseFrames = 0;
    for (double now = 0.0; now < endTime; now += frameTime) {
        while (next < snapshots && arrivals[next] <= now) {
            clock.OnSnapshot(1000u + static_cast<uint32_t>(next),
                             arrivals[next]);
            newestTick = 1000u + static_cast<uint32_t>(next);
            haveTick = true;
            ++next;
            if (next == 64) {
                delayAfterRegular = clock.DelayTicks();
            }
        }
        if (!haveTick) {
            continue;
        }
        double out = 0.0;
        CHECK(clock.Advance(now, newestTick, out));
        const double delay = clock.DelayTicks();
        if (haveDelay && delay > prevDelay) {
            ++delayIncreaseFrames;
        }
        prevDelay = delay;
        haveDelay = true;
        if (havePrev) {
            // The minimum slew is 0.95x, so a backwards or frozen tick means
            // a DelayTicks increase snapped the render clock.
            CHECK(out > prevOut);
        }
        prevOut = out;
        havePrev = true;
        ++frames;
    }
    CHECK(frames > 1000);
    CHECK(delayIncreaseFrames > 0);
    CHECK(clock.DelayTicks() > delayAfterRegular + 0.25);
}

TEST(input_clock_jitter_keeps_four_copies_in_play) {
    sim::InputClock clock;
    // Consecutive snapshots arriving three client ticks apart leave the
    // third and fourth redundant copies too late at a 1.5-tick lead.
    for (uint32_t t = 1; t <= 128; ++t) {
        clock.OnSnapshot(t, 1.5f, 0, t + 10 + (t % 8 == 0 ? 2 : t % 8 == 1 ? 1 : 0));
    }
    CHECK(clock.TargetLead() >= 3.5f);
    for (uint32_t t = 129; t < 4000; ++t) {
        clock.OnSnapshot(t, 1.5f, 0, t + 10);
    }
    CHECK_EQ(clock.TargetLead(), 1.5f);
}

TEST(input_clock_gradual_arrival_jitter) {
    sim::InputClock clock;
    // The same two ticks of drift can accumulate over two intervals.
    for (uint32_t t = 1; t <= 12; ++t)
        clock.OnSnapshot(t, 1.5f, 0, t + 10 + (t % 4 == 2 ? 2 : t % 2));
    CHECK_EQ(clock.TargetLead(), 3.5f);
}
