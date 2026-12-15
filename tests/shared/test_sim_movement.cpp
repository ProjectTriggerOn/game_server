#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include "../test_util.h"
#include "sim_config.h"
#include "sim_player.h"
#include "sim_types.h"

namespace {

constexpr uint8_t RED = PlayerTeam::RED;

// A flat 60 x 60 m floor at y = 0; every movement test starts and lands there.
sim::Collider FloorCollider() {
  return sim::Collider{{{-30.0f, -1.0f, -30.0f}, {30.0f, 0.0f, 30.0f}}, true};
}

InputCmd Command(float moveX, float moveY, uint16_t held, uint16_t pressed) {
  InputCmd cmd{};
  cmd.moveX = moveX;
  cmd.moveY = moveY;
  cmd.held = held;
  cmd.pressed = pressed;
  return cmd;
}

struct Sim {
  sim::PlayerSimState state;
  std::vector<sim::Collider> world;
  uint32_t tick = 0;

  explicit Sim(sim::Vec3 position = {0.0f, 0.0f, 0.0f}, float yaw = 0.0f)
      : state(sim::SpawnState(position, yaw)), world{FloorCollider()} {}

  sim::StepEvents Step(const InputCmd& cmd) {
    InputCmd stamped = cmd;
    stamped.tick = tick++;
    return sim::StepPlayer(state, stamped, RED, world);
  }

  void Run(int ticks, const InputCmd& cmd) {
    for (int i = 0; i < ticks; ++i) {
      Step(cmd);
    }
  }
};

float HorizontalSpeed(const sim::PlayerSimState& s) {
  return std::sqrt(s.velocity.x * s.velocity.x + s.velocity.z * s.velocity.z);
}

bool AllFinite(const sim::PlayerSimState& s) {
  return std::isfinite(s.position.x) && std::isfinite(s.position.y) &&
         std::isfinite(s.position.z) && std::isfinite(s.velocity.x) &&
         std::isfinite(s.velocity.y) && std::isfinite(s.velocity.z) &&
         std::isfinite(s.yaw) && std::isfinite(s.pitch) &&
         std::isfinite(s.fireCooldown) && std::isfinite(s.recoil.punchPitch) &&
         std::isfinite(s.recoil.punchYaw) &&
         std::isfinite(s.recoil.shotKickPitch) &&
         std::isfinite(s.recoil.shotKickYaw) &&
         std::isfinite(s.recoil.bloomDeg);
}

bool SameBits(const sim::PlayerSimState& a, const sim::PlayerSimState& b) {
  return std::memcmp(&a, &b, sizeof a) == 0;
}

// First tick of the flight whose end state is grounded, for one plain jump.
int LandingTick() {
  Sim sim;
  sim.Step(Command(0.0f, 0.0f, 0, InputButtons::JUMP));
  for (int t = 1; t < 200; ++t) {
    sim.Step(Command(0.0f, 0.0f, 0, 0));
    if ((sim.state.flags & NetStateFlags::IS_GROUNDED) != 0) {
      return t;
    }
  }
  return -1;
}

} // namespace

TEST(walk_reaches_max_speed) {
  Sim sim;
  sim.Run(64, Command(0.0f, 1.0f, 0, 0));
  CHECK_NEAR(sim.state.velocity.z, 5.0f, 1e-4f);
  CHECK_NEAR(sim.state.velocity.x, 0.0f, 1e-4f);
}

TEST(sprint_reaches_run_speed) {
  Sim sim;
  sim.Run(64, Command(0.0f, 1.0f, InputButtons::SPRINT, 0));
  CHECK_NEAR(sim.state.velocity.z, 8.0f, 1e-4f);
}

TEST(jump_apex_and_airtime_match_v1) {
  Sim sim;
  const sim::StepEvents jumpEv =
      sim.Step(Command(0.0f, 0.0f, 0, InputButtons::JUMP));
  CHECK(jumpEv.jumped);

  float apex = sim.state.position.y;
  int landTick = -1;
  for (int t = 1; t < 200; ++t) {
    sim.Step(Command(0.0f, 0.0f, 0, 0));
    if (sim.state.position.y > apex) {
      apex = sim.state.position.y;
    }
    if ((sim.state.flags & NetStateFlags::IS_GROUNDED) != 0) {
      landTick = t;
      break;
    }
  }
  CHECK(landTick > 0);

  // Count the jump tick through the landing tick inclusive.
  const int airTicks = landTick + 1;
  CHECK_EQ(airTicks, 54);
  CHECK_NEAR(apex, 1.7265f, 0.03f * 1.7265f);
  CHECK_NEAR(static_cast<float>(airTicks) * sim::TICK_DT, 0.84375f,
             0.03f * 0.84375f);
}

TEST(held_jump_does_not_rebounce) {
  Sim sim;
  int jumped = 0;
  for (int t = 0; t < 200; ++t) {
    const uint16_t pressed = (t == 0) ? InputButtons::JUMP : 0;
    if (sim.Step(Command(0.0f, 0.0f, InputButtons::JUMP, pressed)).jumped) {
      ++jumped;
    }
  }
  CHECK_EQ(jumped, 1);
  CHECK((sim.state.flags & NetStateFlags::IS_GROUNDED) != 0);
  CHECK_NEAR(sim.state.position.y, 0.0f, 1e-3f);
}

TEST(jump_buffer_accepts_late_press) {
  const int landTick = LandingTick();
  CHECK(landTick > 10);

  Sim sim;
  int lateJumpTick = -1;
  for (int t = 0; t <= landTick + 5; ++t) {
    uint16_t pressed = 0;
    if (t == 0 || t == landTick - 3) {
      pressed = InputButtons::JUMP;
    }
    const sim::StepEvents ev = sim.Step(Command(0.0f, 0.0f, 0, pressed));
    if (ev.jumped && t != 0) {
      lateJumpTick = t;
    }
  }
  CHECK_EQ(lateJumpTick, landTick + 1);
}

TEST(jump_buffer_expires) {
  const int landTick = LandingTick();
  CHECK(landTick > 10);

  Sim sim;
  int extraJumps = 0;
  for (int t = 0; t <= landTick + 10; ++t) {
    uint16_t pressed = 0;
    if (t == 0 || t == landTick - 10) {
      pressed = InputButtons::JUMP;
    }
    const sim::StepEvents ev = sim.Step(Command(0.0f, 0.0f, 0, pressed));
    if (ev.jumped && t != 0) {
      ++extraJumps;
    }
  }
  CHECK_EQ(extraJumps, 0);
}

TEST(frozen_keeps_look_and_gravity) {
  Sim sim({0.0f, 1.0f, 0.0f}, 0.0f);
  sim.state.flags = NetStateFlags::IS_FROZEN;

  InputCmd cmd = Command(0.0f, 1.0f, 0, 0);
  cmd.yaw = 1.0f;
  sim.Run(60, cmd);

  CHECK_EQ(sim.state.yaw, 1.0f);
  CHECK_EQ(sim.state.position.x, 0.0f);
  CHECK_EQ(sim.state.position.z, 0.0f);
  CHECK_EQ(sim.state.velocity.x, 0.0f);
  CHECK_EQ(sim.state.velocity.z, 0.0f);
  CHECK((sim.state.flags & NetStateFlags::IS_FROZEN) != 0);
  CHECK((sim.state.flags & NetStateFlags::IS_GROUNDED) != 0);
  CHECK_NEAR(sim.state.position.y, 0.0f, 1e-3f);
}

TEST(dead_only_turns) {
  Sim sim({1.0f, 2.0f, 3.0f}, 0.0f);
  sim.state.flags |= NetStateFlags::IS_DEAD;
  sim.state.velocity = {1.0f, 2.0f, 3.0f};
  const sim::Vec3 position = sim.state.position;
  const sim::Vec3 velocity = sim.state.velocity;
  const uint32_t flags = sim.state.flags;

  InputCmd cmd =
      Command(1.0f, -1.0f, InputButtons::FIRE, InputButtons::FIRE);
  cmd.yaw = 2.5f;
  cmd.pitch = 0.3f;
  sim.Step(cmd);

  CHECK_EQ(sim.state.position.x, position.x);
  CHECK_EQ(sim.state.position.y, position.y);
  CHECK_EQ(sim.state.position.z, position.z);
  CHECK_EQ(sim.state.velocity.x, velocity.x);
  CHECK_EQ(sim.state.velocity.y, velocity.y);
  CHECK_EQ(sim.state.velocity.z, velocity.z);
  CHECK_EQ(sim.state.flags, flags);
  CHECK_EQ(sim.state.yaw, 2.5f);
  CHECK_EQ(sim.state.pitch, 0.3f);
}

TEST(move_axis_normalised) {
  Sim sim;
  sim.Run(64, Command(5.0f, 5.0f, 0, 0));
  CHECK(HorizontalSpeed(sim.state) <= 5.0f + 1e-4f);
  CHECK(HorizontalSpeed(sim.state) > 4.9f);
}

TEST(move_axis_overflow_stays_finite) {
  const InputCmd overflow = Command(3e38f, 3e38f, 0, 0);
  Sim sim;
  sim.Run(64, overflow);

  CHECK(AllFinite(sim.state));
  CHECK(HorizontalSpeed(sim.state) <= 5.0f + 1e-4f);

  const sim::ShotRay ray = sim::ComputeShotRay(sim.state, RED);
  CHECK(std::isfinite(ray.origin.x) && std::isfinite(ray.origin.y) &&
        std::isfinite(ray.origin.z));
  CHECK(std::isfinite(ray.dir.x) && std::isfinite(ray.dir.y) &&
        std::isfinite(ray.dir.z));

  Sim replay;
  replay.Run(64, overflow);
  CHECK(SameBits(sim.state, replay.state));
}

TEST(yaw_wrap_steps_identically) {
  const float rawYaw = 1000.3f;
  float wrapped = std::fmin(std::fmax(rawYaw, -1000.0f), 1000.0f);
  wrapped =
      wrapped - sim::TWO_PI * std::floor((wrapped + sim::PI) / sim::TWO_PI);
  wrapped = std::fmin(std::fmax(wrapped, -sim::PI), sim::PI);
  CHECK(wrapped >= -sim::PI);
  CHECK(wrapped <= sim::PI);

  Sim raw;
  Sim alreadyWrapped;
  for (int t = 0; t < 16; ++t) {
    InputCmd a = Command(0.3f, 0.7f, 0, 0);
    InputCmd b = a;
    a.yaw = (t == 0) ? rawYaw : 0.7f;
    b.yaw = (t == 0) ? wrapped : 0.7f;
    raw.Step(a);
    alreadyWrapped.Step(b);
  }
  CHECK(SameBits(raw.state, alreadyWrapped.state));
}

TEST(walk_distance_matches_v1) {
  Sim sim;
  sim.Run(64, Command(0.0f, 1.0f, 0, 0));
  const float distance =
      std::sqrt(sim.state.position.x * sim.state.position.x +
                sim.state.position.z * sim.state.position.z);
  CHECK_NEAR(distance, 4.8242f, 0.03f * 4.8242f);
  CHECK_NEAR(distance, 4.7876f, 1e-3f);
}

TEST(sprint_distance_matches_v1) {
  Sim sim;
  sim.Run(64, Command(0.0f, 1.0f, InputButtons::SPRINT, 0));
  const float distance =
      std::sqrt(sim.state.position.x * sim.state.position.x +
                sim.state.position.z * sim.state.position.z);
  CHECK_NEAR(distance, 7.482421875f, 0.03f * 7.482421875f);
  CHECK_NEAR(distance, 7.42138671875f, 1e-3f);
}

TEST(yaw_extremes_stay_bounded) {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float huge = std::numeric_limits<float>::max();
  struct Case {
    float yaw;
    float pitch;
  };
  const Case cases[4] = {
      {huge, 0.0f}, {-huge, 0.0f}, {1e9f, 0.0f}, {nan, nan}};
  for (const Case& c : cases) {
    Sim sim;
    InputCmd cmd = Command(0.0f, 0.0f, 0, 0);
    cmd.yaw = c.yaw;
    cmd.pitch = c.pitch;
    sim.Step(cmd);

    CHECK(sim.state.yaw >= -sim::PI);
    CHECK(sim.state.yaw <= sim::PI);
    CHECK(sim.state.pitch >= -sim::PI * 0.5f);
    CHECK(sim.state.pitch <= sim::PI * 0.5f);
    CHECK(AllFinite(sim.state));

    const sim::ShotRay ray = sim::ComputeShotRay(sim.state, RED);
    CHECK(std::isfinite(ray.origin.x) && std::isfinite(ray.origin.y) &&
          std::isfinite(ray.origin.z));
    CHECK(std::isfinite(ray.dir.x) && std::isfinite(ray.dir.y) &&
          std::isfinite(ray.dir.z));
  }
}

TEST(frozen_drops_buffered_jump) {
  const int landTick = LandingTick();
  CHECK(landTick > 10);

  Sim sim;
  sim.Step(Command(0.0f, 0.0f, 0, InputButtons::JUMP));
  for (int t = 1; t < landTick - 3; ++t) {
    sim.Step(Command(0.0f, 0.0f, 0, 0));
  }
  // Arm the buffer in mid-air, then freeze before the landing.
  sim.Step(Command(0.0f, 0.0f, 0, InputButtons::JUMP));
  sim.state.flags |= NetStateFlags::IS_FROZEN;

  int frozenJumps = 0;
  for (int t = 0; t < 60; ++t) {
    const sim::StepEvents ev =
        sim.Step(Command(0.0f, 0.0f, InputButtons::JUMP, InputButtons::JUMP));
    if (ev.jumped) {
      ++frozenJumps;
    }
  }
  CHECK_EQ(frozenJumps, 0);
  CHECK((sim.state.flags & NetStateFlags::IS_FROZEN) != 0);
  CHECK((sim.state.flags & NetStateFlags::IS_GROUNDED) != 0);
  CHECK_NEAR(sim.state.position.y, 0.0f, 1e-3f);
}

TEST(empty_world_fallback_lands_on_floor) {
  Sim sim({0.0f, 0.5f, 0.0f}, 0.0f);
  sim.world.clear();
  sim.state.flags &= ~NetStateFlags::IS_GROUNDED;
  sim.state.velocity.y = -100.0f;

  const sim::StepEvents ev = sim.Step(Command(0.0f, 0.0f, 0, 0));
  CHECK(ev.landed);
  CHECK_EQ(sim.state.position.y, 0.0f);
  CHECK_EQ(sim.state.velocity.y, 0.0f);
  CHECK_EQ(sim.state.position.x, 0.0f);
  CHECK_EQ(sim.state.position.z, 0.0f);
  CHECK((sim.state.flags & NetStateFlags::IS_GROUNDED) != 0);
}
