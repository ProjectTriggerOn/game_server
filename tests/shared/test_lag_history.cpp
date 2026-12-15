#include <cmath>
#include <cstdint>

#include "../test_util.h"
#include "server/lag_history.h"
#include "sim_config.h"
#include "sim_math.h"

namespace {

sim::Vec3 Pos(float x) { return {x, 0.0f, 0.0f}; }

void RecordRange(LagHistory& history, uint32_t first, uint32_t last, bool alive) {
    for (uint32_t tick = first; tick <= last; ++tick) {
        history.Record(tick, Pos(static_cast<float>(tick)), alive);
    }
}

} // namespace

TEST(rewind_exact_tick) {
    LagHistory history;
    RecordRange(history, 1, 20, true);
    const sim::Vec3 rewound = history.Rewound(10, 0.0f, 21, Pos(999.0f));
    CHECK_EQ(rewound.x, 10.0f);
    CHECK_EQ(rewound.y, 0.0f);
    CHECK_EQ(rewound.z, 0.0f);
}

TEST(rewind_lerps_fraction) {
    LagHistory history;
    RecordRange(history, 1, 20, true);
    CHECK_NEAR(history.Rewound(10, 0.25f, 21, Pos(999.0f)).x, 10.25, 1e-6);
}

TEST(rewind_refuses_teleport_lerp) {
    LagHistory history;
    RecordRange(history, 1, 20, true);
    history.Record(11, Pos(16.0f), true); // a respawn jump of 6 m
    CHECK_EQ(history.Rewound(10, 0.5f, 21, Pos(999.0f)).x, 10.0f);

    // The guard is exclusive: exactly TELEPORT_GUARD metres still lerps.
    LagHistory edge;
    edge.Record(10, Pos(0.0f), true);
    edge.Record(11, Pos(LagCompConfig::TELEPORT_GUARD), true);
    CHECK_NEAR(edge.Rewound(10, 0.5f, 21, Pos(999.0f)).x,
               static_cast<double>(LagCompConfig::TELEPORT_GUARD) * 0.5, 1e-6);
}

TEST(rewind_falls_back_to_live) {
    LagHistory history;
    RecordRange(history, 1, 130, true);

    // Tick 0 is the "no view data" sentinel.
    CHECK_EQ(history.Rewound(0, 0.5f, 131, Pos(42.0f)).x, 42.0f);
    // Overwritten by tick 129 in the 128-slot ring.
    CHECK_EQ(history.Rewound(1, 0.5f, 131, Pos(42.0f)).x, 42.0f);
    // Never recorded.
    CHECK_EQ(history.Rewound(500, 0.5f, 131, Pos(42.0f)).x, 42.0f);
    // The in-flight current tick has no history entry yet.
    CHECK_EQ(history.Rewound(131, 0.5f, 131, Pos(42.0f)).x, 42.0f);
}

TEST(rewind_endpoint_b_rules) {
    // B missing -> A.
    LagHistory missing;
    missing.Record(10, Pos(10.0f), true);
    CHECK_EQ(missing.Rewound(10, 0.5f, 21, Pos(999.0f)).x, 10.0f);

    // B dead -> A.
    LagHistory dead;
    dead.Record(10, Pos(10.0f), true);
    dead.Record(11, Pos(11.0f), false);
    CHECK_EQ(dead.Rewound(10, 0.5f, 21, Pos(999.0f)).x, 10.0f);

    // viewTick + 1 == currentTick lerps toward the live state (a small move,
    // so the teleport guard does not apply).
    LagHistory live;
    live.Record(10, Pos(10.0f), true);
    CHECK_NEAR(live.Rewound(10, 0.5f, 11, Pos(10.5f)).x, 10.25, 1e-6);
}

TEST(was_alive_unknown_is_true) {
    LagHistory history;
    history.Record(10, Pos(0.0f), false);
    history.Record(11, Pos(0.0f), true);
    CHECK(!history.WasAlive(10));
    CHECK(history.WasAlive(11));
    CHECK(history.WasAlive(12)); // unknown tick: assume visible rather than hidden
    CHECK(history.WasAlive(0));
}

TEST(clamp_view_tick) {
    uint32_t viewTick = 50;
    float viewFrac = 0.5f;
    ClampViewTick(viewTick, viewFrac, 100);
    CHECK_EQ(viewTick, 68u);
    CHECK_EQ(viewFrac, 0.5f);

    viewTick = 120;
    viewFrac = 0.75f;
    ClampViewTick(viewTick, viewFrac, 100);
    CHECK_EQ(viewTick, 100u);
    CHECK_EQ(viewFrac, 0.0f);

    viewTick = 100;
    viewFrac = std::nanf("");
    ClampViewTick(viewTick, viewFrac, 100);
    CHECK_EQ(viewTick, 100u);
    CHECK_EQ(viewFrac, 0.0f);

    // A fractional tick outside [0,1) is zeroed, including negative values.
    viewTick = 100;
    viewFrac = -0.5f;
    ClampViewTick(viewTick, viewFrac, 100);
    CHECK_EQ(viewFrac, 0.0f);

    // 0 means "no view data" and is left alone.
    viewTick = 0;
    viewFrac = 0.9f;
    ClampViewTick(viewTick, viewFrac, 100);
    CHECK_EQ(viewTick, 0u);
    CHECK_EQ(viewFrac, 0.9f);
}
