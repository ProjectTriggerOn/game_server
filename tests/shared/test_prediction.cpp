#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../test_util.h"
#include "prediction.h"
#include "sim_config.h"
#include "sim_player.h"
#include "sim_types.h"

namespace {

constexpr uint8_t RED = PlayerTeam::RED;

sim::Collider FloorCollider() {
  return sim::Collider{{{-30.0f, -1.0f, -30.0f}, {30.0f, 0.0f, 30.0f}}, true};
}

// Varies the input per tick, so a replay that reuses one command for the whole
// chain cannot pass the bitwise comparison.
InputCmd CmdForTick(uint32_t tick) {
  InputCmd cmd{};
  cmd.tick = tick;
  cmd.moveX = (tick % 4 == 0) ? 1.0f : ((tick % 4 == 1) ? -1.0f : 0.0f);
  cmd.moveY = (tick % 4 == 2) ? 1.0f : 0.0f;
  cmd.held = (tick % 5 == 0) ? InputButtons::FIRE : 0;
  if (tick % 7 == 0) {
    cmd.held |= InputButtons::SPRINT;
  }
  return cmd;
}

bool SameBits(const sim::PlayerSimState& a, const sim::PlayerSimState& b) {
  return std::memcmp(&a, &b, sizeof a) == 0;
}

struct Sim {
  sim::PlayerSimState state;
  std::vector<sim::Collider> world{FloorCollider()};
  sim::PredictionBuffer buffer;

  Sim() : state(sim::SpawnState({0.0f, 0.0f, 0.0f}, 0.0f)) {}

  void StepTo(uint32_t tick) {
    const InputCmd cmd = CmdForTick(tick);
    sim::StepPlayer(state, cmd, RED, world);
    buffer.Record(cmd, state);
  }

  void RecordRange(uint32_t first, uint32_t last) {
    for (uint32_t tick = first; tick <= last; ++tick) {
      StepTo(tick);
    }
  }

  sim::PlayerSimState Predicted(uint32_t tick) const {
    const sim::PredictedTick* entry = buffer.Find(tick);
    return entry != nullptr ? entry->state : sim::PlayerSimState{};
  }
};

// Records a newest prediction with a chosen fire counter, then reconciles a
// server state that differs only in its own counter.
sim::ReconcileResult ReconcileFireCounters(uint16_t predictedCounter,
                                           uint16_t serverCounter) {
  Sim sim;
  sim.RecordRange(1, 20);
  sim::PlayerSimState fabricated = sim.Predicted(20);
  fabricated.fireCounter = predictedCounter;
  const InputCmd cmd = CmdForTick(21);
  sim.buffer.Record(cmd, fabricated);

  sim::PlayerSimState current = fabricated;
  sim::PlayerSimState server = fabricated;
  server.fireCounter = serverCounter;
  return sim.buffer.Reconcile(21, server, RED, sim.world, current);
}

} // namespace

TEST(reconcile_identical_no_correction) {
  Sim sim;
  sim.RecordRange(1, 20);
  CHECK(sim.buffer.Find(10) != nullptr);

  sim::PlayerSimState current = sim.state;
  const sim::PlayerSimState before = current;
  const sim::PlayerSimState server = sim.Predicted(10);

  const sim::ReconcileResult result =
      sim.buffer.Reconcile(10, server, RED, sim.world, current);

  CHECK(!result.ignored);
  CHECK(!result.corrected);
  CHECK(!result.fireRollback);
  CHECK(!result.needsResync);
  CHECK(SameBits(current, before));
}

TEST(reconcile_replays_to_server_path) {
  Sim sim;
  sim.RecordRange(1, 20);

  const sim::PredictedTick* at10 = sim.buffer.Find(10);
  CHECK(at10 != nullptr);
  sim::PlayerSimState current = sim.state;
  sim::PlayerSimState server = at10->state;
  server.position.x += 0.5f;

  const sim::ReconcileResult result =
      sim.buffer.Reconcile(10, server, RED, sim.world, current);

  CHECK(!result.ignored);
  CHECK(result.corrected);
  CHECK(!result.fireRollback);
  CHECK(!result.needsResync);
  CHECK_NEAR(result.positionError, 0.5, 1e-5);

  sim::PlayerSimState expected = server;
  for (uint32_t tick = 11; tick <= 20; ++tick) {
    const InputCmd cmd = CmdForTick(tick);
    sim::StepPlayer(expected, cmd, RED, sim.world);
    const sim::PredictedTick* entry = sim.buffer.Find(tick);
    CHECK(entry != nullptr);
    CHECK(SameBits(entry->state, expected));
  }
  CHECK(SameBits(current, expected));

  const sim::PredictedTick* stored = sim.buffer.Find(10);
  CHECK(stored != nullptr);
  CHECK(SameBits(stored->state, server));
}

TEST(reconcile_detects_fire_rollback) {
  Sim sim;
  sim.RecordRange(1, 20);

  const sim::PredictedTick* at10 = sim.buffer.Find(10);
  CHECK(at10 != nullptr);
  CHECK(at10->state.fireCounter > 0);
  sim::PlayerSimState current = sim.state;
  sim::PlayerSimState server = at10->state;
  server.fireCounter = static_cast<uint16_t>(server.fireCounter - 1);

  const sim::ReconcileResult result =
      sim.buffer.Reconcile(10, server, RED, sim.world, current);

  CHECK(!result.ignored);
  CHECK(result.corrected);
  CHECK(result.fireRollback);

  // Server one ahead is not a rollback.
  const sim::ReconcileResult ahead = ReconcileFireCounters(7, 8);
  CHECK(!ahead.ignored);
  CHECK(!ahead.fireRollback);

  // Only the 16-bit wrap direction that puts the server behind counts.
  const sim::ReconcileResult wrappedBehind =
      ReconcileFireCounters(0x0000, 0xFFFF);
  CHECK(!wrappedBehind.ignored);
  CHECK(wrappedBehind.fireRollback);
  const sim::ReconcileResult wrappedAhead =
      ReconcileFireCounters(0xFFFF, 0x0000);
  CHECK(!wrappedAhead.ignored);
  CHECK(!wrappedAhead.fireRollback);
}

TEST(before_first_record_is_ignored) {
  Sim sim;
  sim.RecordRange(100, 110);
  CHECK(sim.buffer.Find(100) != nullptr);

  sim::PlayerSimState current = sim.state;
  const sim::PlayerSimState before = current;
  const sim::PlayerSimState server = sim.Predicted(100);

  const sim::ReconcileResult result =
      sim.buffer.Reconcile(99, server, RED, sim.world, current);

  CHECK(result.ignored);
  CHECK(!result.corrected);
  CHECK(!result.needsResync);
  CHECK(SameBits(current, before));
  CHECK(sim.buffer.Find(100) != nullptr);
  CHECK_EQ(sim.buffer.NewestTick(), 110u);
}

TEST(after_clear_converges) {
  Sim sim;
  sim.RecordRange(90, 99);
  sim::PlayerSimState current = sim.state;
  {
    const sim::ReconcileResult accepted =
        sim.buffer.Reconcile(94, sim.Predicted(94), RED, sim.world, current);
    CHECK(!accepted.ignored);
    CHECK(!accepted.corrected);
  }

  sim.buffer.Clear();
  CHECK_EQ(sim.buffer.NewestTick(), 0u);
  sim.RecordRange(100, 110);
  current = sim.state;
  const sim::PlayerSimState before = current;

  for (uint32_t tick = 95; tick <= 99; ++tick) {
    const sim::ReconcileResult result =
        sim.buffer.Reconcile(tick, sim.Predicted(100), RED, sim.world, current);
    CHECK(result.ignored);
    CHECK(!result.corrected);
  }
  CHECK(SameBits(current, before));

  const sim::ReconcileResult result =
      sim.buffer.Reconcile(100, sim.Predicted(100), RED, sim.world, current);
  CHECK(!result.ignored);
  CHECK(!result.corrected);
  CHECK_EQ(sim.buffer.NewestTick(), 110u);
}

TEST(clear_keeps_last_accepted) {
  Sim sim;
  sim.RecordRange(90, 99);
  sim::PlayerSimState current = sim.state;
  const sim::ReconcileResult accepted =
      sim.buffer.Reconcile(94, sim.Predicted(94), RED, sim.world, current);
  CHECK(!accepted.ignored);
  CHECK(!accepted.corrected);

  sim.buffer.Clear();
  CHECK_EQ(sim.buffer.NewestTick(), 0u);
  const sim::PlayerSimState before = current;
  const sim::PlayerSimState oldServer =
      sim::SpawnState({4.0f, 0.0f, 4.0f}, 0.0f);

  // Clear() kept the accepted tick even with no recorded history: a stale
  // snapshot must be ignored, not adopted, and must not ask for a resync.
  const sim::ReconcileResult result =
      sim.buffer.Reconcile(93, oldServer, RED, sim.world, current);
  CHECK(result.ignored);
  CHECK(!result.corrected);
  CHECK(!result.needsResync);
  CHECK(SameBits(current, before));
  CHECK_EQ(sim.buffer.NewestTick(), 0u);
}

TEST(client_behind_adopts) {
  Sim sim;
  sim.RecordRange(1, 10);
  sim::PlayerSimState current = sim.state;

  sim::PlayerSimState server = sim::SpawnState({5.0f, 0.0f, -3.0f}, 0.5f);
  server.health = 120;
  const sim::ReconcileResult result =
      sim.buffer.Reconcile(12, server, RED, sim.world, current);

  CHECK(result.needsResync);
  CHECK(!result.ignored);
  CHECK(!result.corrected);
  CHECK(SameBits(current, server));
  CHECK_EQ(sim.buffer.NewestTick(), 0u);
  CHECK(sim.buffer.Find(10) == nullptr);

  // Clear() kept lastAccepted, so an in-flight snapshot older than the adopted
  // one cannot pull the client back.
  const sim::PlayerSimState late = sim::SpawnState({0.0f, 0.0f, 0.0f}, 0.0f);
  const sim::ReconcileResult lateResult =
      sim.buffer.Reconcile(11, late, RED, sim.world, current);
  CHECK(lateResult.ignored);
  CHECK(SameBits(current, server));
}

TEST(late_older_snapshot_ignored) {
  Sim sim;
  sim.RecordRange(95, 110);
  sim::PlayerSimState current = sim.state;

  const sim::ReconcileResult first =
      sim.buffer.Reconcile(102, sim.Predicted(102), RED, sim.world, current);
  CHECK(!first.ignored);
  CHECK(!first.corrected);

  const sim::PlayerSimState before = current;
  const sim::ReconcileResult late =
      sim.buffer.Reconcile(101, sim.Predicted(101), RED, sim.world, current);
  CHECK(late.ignored);
  CHECK(!late.corrected);
  CHECK(SameBits(current, before));
  CHECK_EQ(sim.buffer.NewestTick(), 110u);
}

TEST(overwritten_tick_is_ignored) {
  Sim sim;
  sim.RecordRange(1, 140); // more than SIZE, so the low ticks are overwritten
  sim::PlayerSimState current = sim.state;
  const sim::PlayerSimState before = current;
  sim::PlayerSimState server = sim::SpawnState({2.0f, 0.0f, -1.0f}, 0.0f);

  const sim::ReconcileResult result =
      sim.buffer.Reconcile(5, server, RED, sim.world, current);

  CHECK(result.ignored);
  CHECK(!result.corrected);
  CHECK(!result.needsResync);
  CHECK(SameBits(current, before));
  CHECK_EQ(sim.buffer.NewestTick(), 140u);
}

TEST(correction_stores_server_state) {
  Sim sim;
  sim.RecordRange(100, 110);
  sim::PlayerSimState current = sim.state;

  sim::PlayerSimState server = sim.Predicted(100);
  server.position.x += 0.5f;
  const sim::ReconcileResult first =
      sim.buffer.Reconcile(100, server, RED, sim.world, current);
  CHECK(first.corrected);

  const sim::PredictedTick* stored = sim.buffer.Find(100);
  CHECK(stored != nullptr);
  CHECK(SameBits(stored->state, server));

  // The same snapshot is not newer than lastAccepted, so it cannot correct.
  const sim::ReconcileResult again =
      sim.buffer.Reconcile(100, server, RED, sim.world, current);
  CHECK(again.ignored);
  CHECK(!again.corrected);

  // A later snapshot that agrees with the replayed chain is not a correction.
  const sim::PredictedTick* at110 = sim.buffer.Find(110);
  CHECK(at110 != nullptr);
  const sim::ReconcileResult later =
      sim.buffer.Reconcile(110, at110->state, RED, sim.world, current);
  CHECK(!later.ignored);
  CHECK(!later.corrected);
}

TEST(health_copied_on_accepted_snapshot) {
  Sim sim;
  sim.RecordRange(100, 110);
  sim::PlayerSimState current = sim.state;

  sim::PlayerSimState server = sim.Predicted(105);
  server.health = 166;
  const sim::ReconcileResult result =
      sim.buffer.Reconcile(105, server, RED, sim.world, current);

  CHECK(!result.ignored);
  CHECK(!result.corrected);
  CHECK_EQ(static_cast<int>(current.health), 166);
  const sim::PredictedTick* at104 = sim.buffer.Find(104);
  CHECK(at104 != nullptr);
  CHECK_EQ(static_cast<int>(at104->state.health), 200);
  for (uint32_t tick = 105; tick <= 110; ++tick) {
    const sim::PredictedTick* entry = sim.buffer.Find(tick);
    CHECK(entry != nullptr);
    CHECK_EQ(static_cast<int>(entry->state.health), 166);
  }

  // A later correction before the next damage keeps the copied health.
  const sim::PredictedTick* at107 = sim.buffer.Find(107);
  CHECK(at107 != nullptr);
  sim::PlayerSimState moved = at107->state;
  moved.position.x += 0.25f;
  const sim::ReconcileResult corrected =
      sim.buffer.Reconcile(107, moved, RED, sim.world, current);
  CHECK(corrected.corrected);
  CHECK_EQ(static_cast<int>(current.health), 166);
  const sim::PredictedTick* at108 = sim.buffer.Find(108);
  CHECK(at108 != nullptr);
  CHECK_EQ(static_cast<int>(at108->state.health), 166);
  const sim::PredictedTick* at106 = sim.buffer.Find(106);
  CHECK(at106 != nullptr);
  CHECK_EQ(static_cast<int>(at106->state.health), 166);
}

TEST(record_gap_clears) {
  Sim sim;
  sim.StepTo(5);
  sim.StepTo(6);
  CHECK(sim.buffer.Find(5) != nullptr);
  CHECK(sim.buffer.Find(6) != nullptr);

  sim.StepTo(9);
  CHECK(sim.buffer.Find(5) == nullptr);
  CHECK(sim.buffer.Find(6) == nullptr);
  CHECK(sim.buffer.Find(9) != nullptr);
  CHECK_EQ(sim.buffer.NewestTick(), 9u);
}

TEST(empty_buffer_adopts_and_resyncs) {
  sim::PredictionBuffer buffer;
  CHECK_EQ(buffer.NewestTick(), 0u);

  std::vector<sim::Collider> world{FloorCollider()};
  sim::PlayerSimState current = sim::SpawnState({0.0f, 0.0f, 0.0f}, 0.0f);
  const sim::PlayerSimState server = sim::SpawnState({3.0f, 0.0f, -2.0f}, 1.0f);

  const sim::ReconcileResult result =
      buffer.Reconcile(50, server, RED, world, current);
  CHECK(result.needsResync);
  CHECK(!result.ignored);
  CHECK(!result.corrected);
  CHECK(SameBits(current, server));
  CHECK_EQ(buffer.NewestTick(), 0u);
  CHECK(buffer.Find(50) == nullptr);

  const sim::PlayerSimState late = sim::SpawnState({0.0f, 0.0f, 0.0f}, 0.0f);
  CHECK(buffer.Reconcile(49, late, RED, world, current).ignored);
  CHECK(SameBits(current, server));
}

TEST(reset_accepts_lower_tick_after_restart) {
  Sim sim;
  sim.RecordRange(400, 500);
  sim::PlayerSimState current = sim.state;

  const sim::ReconcileResult accepted =
      sim.buffer.Reconcile(500, sim.Predicted(500), RED, sim.world, current);
  CHECK(!accepted.ignored);
  CHECK(!accepted.corrected);

  sim.buffer.Reset();
  CHECK_EQ(sim.buffer.NewestTick(), 0u);
  CHECK(sim.buffer.Find(500) == nullptr);

  const sim::PlayerSimState restarted = sim::SpawnState({1.0f, 0.0f, 1.0f}, 0.0f);
  const sim::ReconcileResult result =
      sim.buffer.Reconcile(10, restarted, RED, sim.world, current);
  CHECK(!result.ignored);
  CHECK(result.needsResync);
  CHECK(!result.corrected);
  CHECK(SameBits(current, restarted));
}
