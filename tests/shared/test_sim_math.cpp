#include <cmath>
#include <limits>

#include "../test_util.h"
#include "sim_config.h"
#include "sim_math.h"
#include "sim_types.h"

TEST(sin_cos_accuracy) {            // over [-4pi, 4pi], step 0.001
  for (float x = -4*sim::PI; x <= 4*sim::PI; x += 0.001f) {
    CHECK_NEAR(sim::Sin(x), std::sin(x), 2e-6f);
    CHECK_NEAR(sim::Cos(x), std::cos(x), 2e-6f);
  }
}
TEST(sin_cos_accuracy_wide) {       // over [-100, 100], step 0.0007
  for (float x = -100.0f; x <= 100.0f; x += 0.0007f) {
    CHECK_NEAR(sim::Sin(x), std::sin(x), 2e-6f);
    CHECK_NEAR(sim::Cos(x), std::cos(x), 2e-6f);
  }
}
TEST(sin_cos_quadrant_boundaries) {
  for (int k = -16; k <= 16; ++k) {
    const float boundary = static_cast<float>(k) * (sim::PI * 0.25f);
    const float probes[3] = {
        std::nextafter(boundary, -std::numeric_limits<float>::infinity()),
        boundary,
        std::nextafter(boundary, std::numeric_limits<float>::infinity()),
    };
    for (float x : probes) {
      CHECK_NEAR(sim::Sin(x), std::sin(x), 2e-6f);
      CHECK_NEAR(sim::Cos(x), std::cos(x), 2e-6f);
    }
  }
}
TEST(sin_cos_exact_at_zero) { CHECK_EQ(sim::Sin(0.0f), 0.0f); CHECK_EQ(sim::Cos(0.0f), 1.0f); }
TEST(tick_conversions) {
  CHECK_EQ(sim::SecondsToTicks(1.9197), 123u); CHECK_EQ(sim::SecondsToTicks(2.7), 173u);
  CHECK_EQ(sim::SecondsToTicks(0.25), 16u);    CHECK_EQ(sim::SecondsToTicks(0.5), 32u);
  CHECK_EQ(sim::SecondsToTicks(0.1), 6u);      CHECK_EQ(sim::SecondsToTicks(2.0), 128u);
}
TEST(input_cmd_layout) { CHECK_EQ(sizeof(InputCmd), 32u); }
TEST(config_values) {
  CHECK_EQ(sim::TICK_RATE, 64);
  CHECK_EQ(sim::TICK_DT, 1.0f / 64);
  CHECK_EQ(WeaponConfig::RELOAD_TICKS, 123u);
  CHECK_EQ(WeaponConfig::RELOAD_EMPTY_TICKS, 173u);
  CHECK_EQ(PhysicsConfig::JUMP_BUFFER_TICKS, 6u);
  CHECK_EQ(MatchConfig::RESPAWN_TICKS, 128u);
  CHECK_EQ(LagCompConfig::STALE_INPUT_TICKS, 16u);
  CHECK_EQ(LagCompConfig::HISTORY_TICKS, 128u);
  CHECK_EQ(LagCompConfig::MAX_REWIND_TICKS, 32u);
  CHECK_EQ(PhysicsConfig::JUMP_VELOCITY, 8.155f);
}
