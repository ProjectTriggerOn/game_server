#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include "../test_util.h"
#include "sim_config.h"
#include "sim_player.h"
#include "sim_raycast.h"
#include "sim_types.h"

namespace {

constexpr uint8_t RED = PlayerTeam::RED;
constexpr uint8_t BLUE = PlayerTeam::BLUE;

const sim::Collider kFloor = {{{-30.0f, -1.0f, -30.0f},
                               {30.0f, 0.0f, 30.0f}},
                              true};

InputCmd Command(uint16_t held, uint16_t pressed) {
  InputCmd cmd{};
  cmd.held = held;
  cmd.pressed = pressed;
  return cmd;
}

struct Sim {
  sim::PlayerSimState state;
  std::vector<sim::Collider> world{kFloor};
  uint8_t team;
  uint32_t tick = 0;

  explicit Sim(uint8_t teamId = RED)
      : state(sim::SpawnState({0.0f, 0.0f, 0.0f}, 0.0f)), team(teamId) {}

  sim::StepEvents Step(const InputCmd& cmd) {
    InputCmd stamped = cmd;
    stamped.tick = tick++;
    return sim::StepPlayer(state, stamped, team, world);
  }
};

} // namespace

TEST(spawn_state_layout_and_defaults) {
  CHECK_EQ(sizeof(sim::PlayerSimState), 72u);
  const sim::PlayerSimState s = sim::SpawnState({1.0f, 2.0f, 3.0f}, 0.25f);
  CHECK_EQ(s.position.x, 1.0f);
  CHECK_EQ(s.position.y, 2.0f);
  CHECK_EQ(s.position.z, 3.0f);
  CHECK_EQ(s.velocity.x, 0.0f);
  CHECK_EQ(s.velocity.y, 0.0f);
  CHECK_EQ(s.velocity.z, 0.0f);
  CHECK_EQ(s.yaw, 0.25f);
  CHECK_EQ(s.pitch, 0.0f);
  CHECK_EQ(s.flags, static_cast<uint32_t>(NetStateFlags::IS_GROUNDED));
  CHECK_EQ(s.fireCooldown, 0.0f);
  CHECK_EQ(static_cast<uint32_t>(s.fireCounter), 0u);
  CHECK_EQ(static_cast<uint32_t>(s.reloadTicksLeft), 0u);
  CHECK_EQ(static_cast<uint32_t>(s.ammo), 30u);
  CHECK_EQ(static_cast<uint32_t>(s.ammoReserve), 90u);
  CHECK_EQ(static_cast<uint32_t>(s.health), 200u);
  CHECK_EQ(static_cast<uint32_t>(s.jumpBufferTicks), 0u);
  CHECK_EQ(static_cast<uint32_t>(s.recoil.ticksSinceShot), 255u);
  CHECK_EQ(s.recoil.punchPitch, 0.0f);
  CHECK_EQ(s.recoil.punchYaw, 0.0f);
  CHECK_EQ(s.recoil.shotKickPitch, 0.0f);
  CHECK_EQ(s.recoil.shotKickYaw, 0.0f);
  CHECK_EQ(s.recoil.bloomDeg, 0.0f);
}

TEST(respawn_resets_life_keeps_fire_counter) {
  sim::PlayerSimState s = sim::SpawnState({0.0f, 0.0f, 0.0f}, 0.0f);
  s.fireCounter = 7;
  s.ammo = 3;
  s.ammoReserve = 11;
  s.health = 40;
  s.fireCooldown = 0.05f;
  s.reloadTicksLeft = 50;
  s.jumpBufferTicks = 4;
  s.pitch = 0.2f;
  s.velocity = {1.0f, 2.0f, 3.0f};
  s.flags = NetStateFlags::IS_DEAD | NetStateFlags::IS_FROZEN |
            NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY |
            NetStateFlags::IS_FIRING | NetStateFlags::IS_ADS |
            NetStateFlags::IS_INSPECTING | NetStateFlags::IS_JUMPING;
  s.recoil.punchPitch = 0.1f;
  s.recoil.bloomDeg = 1.0f;
  s.recoil.ticksSinceShot = 3;

  sim::Respawn(s, {4.0f, 5.0f, 6.0f}, 1.5f);

  CHECK_EQ(static_cast<uint32_t>(s.fireCounter), 7u);
  CHECK_EQ(s.position.x, 4.0f);
  CHECK_EQ(s.position.y, 5.0f);
  CHECK_EQ(s.position.z, 6.0f);
  CHECK_EQ(s.yaw, 1.5f);
  CHECK_EQ(s.pitch, 0.2f);
  CHECK_EQ(s.velocity.x, 0.0f);
  CHECK_EQ(s.velocity.y, 0.0f);
  CHECK_EQ(s.velocity.z, 0.0f);
  CHECK_EQ(s.flags,
           static_cast<uint32_t>(NetStateFlags::IS_GROUNDED |
                                 NetStateFlags::IS_FROZEN));
  CHECK_EQ(s.fireCooldown, 0.0f);
  CHECK_EQ(static_cast<uint32_t>(s.reloadTicksLeft), 0u);
  CHECK_EQ(static_cast<uint32_t>(s.ammo), 30u);
  CHECK_EQ(static_cast<uint32_t>(s.ammoReserve), 90u);
  CHECK_EQ(static_cast<uint32_t>(s.health), 200u);
  CHECK_EQ(static_cast<uint32_t>(s.jumpBufferTicks), 0u);
  CHECK_EQ(static_cast<uint32_t>(s.recoil.ticksSinceShot), 255u);
  CHECK_EQ(s.recoil.punchPitch, 0.0f);
  CHECK_EQ(s.recoil.bloomDeg, 0.0f);
}

TEST(single_tap_fires_once) {
  Sim sim;
  const sim::StepEvents ev = sim.Step(Command(0, InputButtons::FIRE));
  CHECK(ev.fired);
  CHECK(!ev.dryFire);
  CHECK_EQ(static_cast<uint32_t>(sim.state.fireCounter), 1u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 29u);
}

TEST(tap_spam_respects_rpm) {
  Sim sim(RED);
  uint32_t fired = 0;
  for (int t = 0; t < 64; ++t) {
    const uint16_t pressed =
        (t % 2 == 0) ? static_cast<uint16_t>(InputButtons::FIRE) : 0;
    if (sim.Step(Command(0, pressed)).fired) {
      ++fired;
    }
  }
  CHECK(fired >= 1u);
  CHECK_EQ(fired, 8u);
  CHECK_EQ(sim.state.fireCounter, static_cast<uint16_t>(fired));
}

TEST(fire_offsets_from_rest) {
  struct Case {
    uint8_t team;
    int offsets[3];
  };
  const Case cases[2] = {{RED, {0, 7, 13}}, {BLUE, {0, 5, 10}}};
  for (const Case& c : cases) {
    Sim sim(c.team);
    int offsets[3] = {-1, -1, -1};
    int count = 0;
    for (int t = 0; t < 40 && count < 3; ++t) {
      if (sim.Step(Command(InputButtons::FIRE, 0)).fired) {
        offsets[count] = t;
        ++count;
      }
    }
    CHECK_EQ(count, 3);
    CHECK_EQ(offsets[0], c.offsets[0]);
    CHECK_EQ(offsets[1], c.offsets[1]);
    CHECK_EQ(offsets[2], c.offsets[2]);
  }
}

TEST(restart_after_idle_uses_full_interval) {
  Sim sim(RED);
  CHECK(sim.Step(Command(0, InputButtons::FIRE)).fired);
  for (int t = 1; t <= 20; ++t) {
    CHECK(!sim.Step(Command(0, 0)).fired);
  }

  int first = -1;
  int second = -1;
  for (int t = 21; t < 60 && second < 0; ++t) {
    if (sim.Step(Command(InputButtons::FIRE, 0)).fired) {
      if (first < 0) {
        first = t;
      } else {
        second = t;
      }
    }
  }
  CHECK_EQ(first, 21);
  CHECK_EQ(second, first + 7);  // 0.1 s at 64 Hz rounds up to 7 ticks
}

TEST(full_auto_rpm_red) {
  Sim sim(RED);
  int first = -1;
  int last = -1;
  int shots = 0;
  for (int t = 0; t < 300 && shots < 30; ++t) {
    if (sim.Step(Command(InputButtons::FIRE, 0)).fired) {
      if (shots == 0) {
        first = t;
      }
      last = t;
      ++shots;
    }
  }
  CHECK_EQ(shots, 30);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 0u);
  const float delta = static_cast<float>(last - first);
  CHECK_NEAR(delta, 29.0f * 6.4f, 1.0f);
}

TEST(full_auto_rpm_blue) {
  Sim sim(BLUE);
  int first = -1;
  int last = -1;
  int shots = 0;
  for (int t = 0; t < 300 && shots < 30; ++t) {
    if (sim.Step(Command(InputButtons::FIRE, 0)).fired) {
      if (shots == 0) {
        first = t;
      }
      last = t;
      ++shots;
    }
  }
  CHECK_EQ(shots, 30);
  const float delta = static_cast<float>(last - first);
  CHECK_NEAR(delta, 29.0f * 4.8f, 1.0f);
}

TEST(auto_reload_after_last_round) {
  Sim sim(RED);
  sim::StepEvents last{};
  int shots = 0;
  for (int t = 0; t < 300 && shots < 30; ++t) {
    last = sim.Step(Command(InputButtons::FIRE, 0));
    if (last.fired) {
      ++shots;
    }
  }
  CHECK_EQ(shots, 30);
  CHECK(last.reloadStarted);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 0u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 173u);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOADING) != 0);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOAD_EMPTY) != 0);
}

TEST(empty_reload_refills_at_173) {
  Sim sim;
  sim.state.ammo = 0;

  const sim::StepEvents start = sim.Step(Command(0, InputButtons::FIRE));
  CHECK(!start.fired);
  CHECK(start.reloadStarted);
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 173u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 0u);

  for (int t = 1; t <= 172; ++t) {
    CHECK(!sim.Step(Command(0, 0)).reloadFinished);
    CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 0u);
  }
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 1u);

  const sim::StepEvents finish = sim.Step(Command(0, 0));
  CHECK(finish.reloadFinished);
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 0u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 30u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammoReserve), 60u);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOADING) == 0);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOAD_EMPTY) == 0);
}

TEST(reload_durations) {
  Sim sim;
  sim.state.ammo = 10;

  const sim::StepEvents start = sim.Step(Command(0, InputButtons::RELOAD));
  CHECK(start.reloadStarted);
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 123u);

  for (int t = 1; t <= 122; ++t) {
    CHECK(!sim.Step(Command(0, 0)).reloadFinished);
    CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 10u);
  }

  const sim::StepEvents finish = sim.Step(Command(0, 0));
  CHECK(finish.reloadFinished);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 30u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammoReserve), 70u);
}

TEST(reload_interrupted_by_fire_press) {
  Sim sim;
  sim.state.ammo = 10;
  sim.Step(Command(0, InputButtons::RELOAD));
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 123u);

  uint32_t fired = 0;
  int firedTick = -1;
  for (int t = 1; t <= 5; ++t) {
    const uint16_t pressed =
        (t == 1) ? static_cast<uint16_t>(InputButtons::FIRE) : 0;
    if (sim.Step(Command(0, pressed)).fired) {
      ++fired;
      firedTick = t;
    }
  }

  CHECK_EQ(fired, 1u);
  CHECK_EQ(firedTick, 1);
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 0u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 9u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammoReserve), 90u);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOADING) == 0);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOAD_EMPTY) == 0);
}

TEST(reload_interrupted_by_ads_press) {
  Sim sim;
  sim.state.ammo = 10;
  sim.Step(Command(0, InputButtons::RELOAD));

  sim.Step(Command(0, InputButtons::ADS));
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 0u);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOADING) == 0);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOAD_EMPTY) == 0);

  for (int t = 0; t < 200; ++t) {
    sim.Step(Command(0, 0));
  }
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 10u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammoReserve), 90u);
}

TEST(reload_cancelled_same_tick_reports_no_start) {
  Sim sim;
  sim.state.ammo = 10;
  const sim::StepEvents ev =
      sim.Step(Command(0, InputButtons::RELOAD | InputButtons::FIRE));
  CHECK(!ev.reloadStarted);
  CHECK(ev.fired);
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 0u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 9u);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOADING) == 0);
}

TEST(held_fire_does_not_interrupt_reload) {
  Sim sim;
  sim.state.ammo = 10;
  sim.Step(Command(0, InputButtons::RELOAD));

  for (int t = 0; t < 10; ++t) {
    CHECK(!sim.Step(Command(InputButtons::FIRE, 0)).fired);
  }
  CHECK_EQ(static_cast<uint32_t>(sim.state.reloadTicksLeft), 113u);
  CHECK((sim.state.flags & NetStateFlags::IS_RELOADING) != 0);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 10u);

  for (int t = 0; t < 113; ++t) {
    sim.Step(Command(0, 0));
  }
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 30u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammoReserve), 70u);
}

TEST(no_fire_while_reloading_or_inspecting) {
  {
    Sim sim;
    sim.state.ammo = 10;
    sim.Step(Command(0, InputButtons::RELOAD));
    for (int t = 0; t < 20; ++t) {
      CHECK(!sim.Step(Command(InputButtons::FIRE, 0)).fired);
    }
    CHECK_EQ(static_cast<uint32_t>(sim.state.fireCounter), 0u);
  }
  {
    // On the tick INSPECT is pressed the flag wins over the FIRE press.
    Sim sim;
    sim.state.flags |= NetStateFlags::IS_INSPECTING;
    const sim::StepEvents ev =
        sim.Step(Command(0, InputButtons::INSPECT | InputButtons::FIRE));
    CHECK(!ev.fired);
    CHECK((sim.state.flags & NetStateFlags::IS_INSPECTING) != 0);
    CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 30u);
  }
}

TEST(inspect_cleared_by_move) {
  Sim sim;
  sim.state.flags |= NetStateFlags::IS_INSPECTING;
  InputCmd cmd = Command(0, 0);
  cmd.moveX = 0.5f;
  sim.Step(cmd);
  CHECK((sim.state.flags & NetStateFlags::IS_INSPECTING) == 0);
}

TEST(inspect_cleared_by_held_and_pressed) {
  {
    Sim sim;
    sim.state.flags |= NetStateFlags::IS_INSPECTING;
    sim.Step(Command(InputButtons::FIRE, 0));
    CHECK((sim.state.flags & NetStateFlags::IS_INSPECTING) == 0);
  }
  {
    Sim sim;
    sim.state.flags |= NetStateFlags::IS_INSPECTING;
    sim.Step(Command(0, InputButtons::SPRINT));
    CHECK((sim.state.flags & NetStateFlags::IS_INSPECTING) == 0);
  }
}

TEST(frozen_blocks_fire) {
  Sim sim;
  sim.state.flags |= NetStateFlags::IS_FROZEN;
  const sim::StepEvents ev =
      sim.Step(Command(InputButtons::FIRE, InputButtons::FIRE));
  CHECK(!ev.fired);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 30u);
  CHECK((sim.state.flags & NetStateFlags::IS_FIRING) == 0);
  CHECK((sim.state.flags & NetStateFlags::IS_FROZEN) != 0);
}

TEST(shot_ray_uses_recoil) {
  Sim sim(RED);
  int shots = 0;
  for (int t = 0; t < 40 && shots < 5; ++t) {
    if (sim.Step(Command(InputButtons::FIRE, 0)).fired) {
      ++shots;
    }
  }
  CHECK_EQ(shots, 5);

  const sim::ShotRay ray = sim::ComputeShotRay(sim.state, RED);
  const sim::Vec3 plain =
      sim::DirectionFromYawPitch(sim.state.yaw, sim.state.pitch);
  CHECK(ray.dir.x != plain.x || ray.dir.y != plain.y ||
        ray.dir.z != plain.z);
  CHECK_NEAR(ray.origin.y,
             sim.state.position.y + PhysicsConfig::EYE_HEIGHT, 1e-6f);
}

TEST(states_match_tolerances) {
  const sim::PlayerSimState base = sim::SpawnState({1.0f, 0.0f, 2.0f}, 0.5f);
  CHECK(sim::StatesMatch(base, base));

  sim::PlayerSimState p = base;
  p.position.x += 5e-4f;
  CHECK(sim::StatesMatch(p, base));
  p.position.x = base.position.x + 2e-3f;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.velocity.z += 5e-4f;
  CHECK(sim::StatesMatch(p, base));
  p.velocity.z = base.velocity.z + 2e-3f;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.fireCooldown += 5e-5f;
  CHECK(sim::StatesMatch(p, base));
  p.fireCooldown = base.fireCooldown + 2e-4f;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.recoil.punchPitch += 5e-6f;
  CHECK(sim::StatesMatch(p, base));
  p.recoil.punchPitch = base.recoil.punchPitch + 2e-5f;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.fireCounter += 1;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.flags |= NetStateFlags::IS_FIRING;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.recoil.ticksSinceShot = 0;
  CHECK(!sim::StatesMatch(p, base));

  p = base;
  p.position.x = std::numeric_limits<float>::quiet_NaN();
  CHECK(!sim::StatesMatch(p, base));

  // health, yaw and pitch are client-owned and not reconciled.
  p = base;
  p.health = 1;
  p.yaw += 1.0f;
  p.pitch += 1.0f;
  CHECK(sim::StatesMatch(p, base));
}

TEST(underrun_neutral_with_facing) {
  const InputCmd cmd = sim::UnderrunCommand(nullptr, 42, 0, 0.75f, -0.25f);
  CHECK_EQ(cmd.tick, 42u);
  CHECK_EQ(cmd.moveX, 0.0f);
  CHECK_EQ(cmd.moveY, 0.0f);
  CHECK_EQ(cmd.held, static_cast<uint16_t>(0));
  CHECK_EQ(cmd.pressed, static_cast<uint16_t>(0));
  CHECK_EQ(cmd.yaw, 0.75f);
  CHECK_EQ(cmd.pitch, -0.25f);
  CHECK_EQ(cmd.viewTick, 0u);
  CHECK_EQ(cmd.viewFrac, 0.0f);
}

TEST(underrun_repeat_pressed_cleared) {
  InputCmd last{};
  last.moveX = 0.4f;
  last.moveY = -0.5f;
  last.yaw = 0.2f;
  last.pitch = 0.1f;
  last.held = InputButtons::FIRE | InputButtons::SPRINT;
  last.pressed = InputButtons::JUMP;
  last.viewTick = 100;
  last.viewFrac = 0.5f;

  const InputCmd cmd = sim::UnderrunCommand(&last, 77, 1, 9.0f, 9.0f);
  CHECK_EQ(cmd.tick, 77u);
  CHECK_EQ(cmd.held, static_cast<uint16_t>(InputButtons::FIRE |
                                           InputButtons::SPRINT));
  CHECK_EQ(cmd.pressed, static_cast<uint16_t>(0));
  CHECK_EQ(cmd.moveX, 0.4f);
  CHECK_EQ(cmd.moveY, -0.5f);
  CHECK_EQ(cmd.yaw, 0.2f);
  CHECK_EQ(cmd.pitch, 0.1f);
  CHECK_EQ(cmd.viewTick, 100u);
  CHECK_EQ(cmd.viewFrac, 0.5f);
}

TEST(underrun_stale_keeps_facing) {
  InputCmd last{};
  last.moveX = 0.4f;
  last.moveY = -0.5f;
  last.yaw = 0.2f;
  last.pitch = 0.1f;
  last.held = InputButtons::FIRE | InputButtons::SPRINT;
  last.pressed = InputButtons::JUMP;

  const InputCmd cmd =
      sim::UnderrunCommand(&last, 80, LagCompConfig::STALE_INPUT_TICKS + 1,
                           9.0f, 9.0f);
  CHECK_EQ(cmd.tick, 80u);
  CHECK_EQ(cmd.moveX, 0.0f);
  CHECK_EQ(cmd.moveY, 0.0f);
  CHECK_EQ(cmd.held, static_cast<uint16_t>(0));
  CHECK_EQ(cmd.pressed, static_cast<uint16_t>(0));
  CHECK_EQ(cmd.yaw, 0.2f);
  CHECK_EQ(cmd.pitch, 0.1f);
}

TEST(dry_fire_on_empty_mag_and_reserve) {
  Sim sim;
  sim.state.ammo = 0;
  sim.state.ammoReserve = 0;

  const sim::StepEvents ev = sim.Step(Command(0, InputButtons::FIRE));
  CHECK(ev.dryFire);
  CHECK(!ev.fired);
  CHECK(!ev.reloadStarted);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 0u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.ammoReserve), 0u);
  CHECK_EQ(static_cast<uint32_t>(sim.state.fireCounter), 0u);
}

TEST(dry_fire_not_when_blocked_or_cooling) {
  {
    // A FIRE press during a live reload interrupts it in step 7 and fires that
    // tick, so the reachable "reloading" case is the empty mag with rounds in
    // reserve: the press starts the empty reload, never a dry click.
    Sim sim;
    sim.state.ammo = 0;  // reserve stays at 90
    const sim::StepEvents ev = sim.Step(Command(0, InputButtons::FIRE));
    CHECK(ev.reloadStarted);
    CHECK(!ev.dryFire);
    CHECK(!ev.fired);
    CHECK_EQ(static_cast<uint32_t>(sim.state.ammo), 0u);
  }
  {
    // INSPECT pressed on the same tick keeps the flag and blocks the trigger.
    Sim sim;
    sim.state.ammo = 0;
    sim.state.ammoReserve = 0;
    sim.state.flags |= NetStateFlags::IS_INSPECTING;
    const sim::StepEvents ev =
        sim.Step(Command(0, InputButtons::INSPECT | InputButtons::FIRE));
    CHECK(!ev.dryFire);
  }
  {
    Sim sim;
    sim.state.ammo = 0;
    sim.state.ammoReserve = 0;
    sim.state.flags |= NetStateFlags::IS_FROZEN;
    const sim::StepEvents ev =
        sim.Step(Command(InputButtons::FIRE, InputButtons::FIRE));
    CHECK(!ev.dryFire);
  }
  {
    Sim sim;
    sim.state.ammo = 0;
    sim.state.ammoReserve = 0;
    sim.state.fireCooldown = 0.05f;
    const sim::StepEvents ev = sim.Step(Command(0, InputButtons::FIRE));
    CHECK(!ev.dryFire);
    CHECK(sim.state.fireCooldown > 0.0f);
  }
  {
    Sim sim;
    sim.state.ammo = 0;
    sim.state.ammoReserve = 0;
    const sim::StepEvents ev = sim.Step(Command(InputButtons::FIRE, 0));
    CHECK(!ev.dryFire);
    CHECK(!ev.fired);
  }
}
