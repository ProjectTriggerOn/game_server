#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../test_util.h"
#include "recoil_math.h"
#include "sim_config.h"
#include "sim_types.h"

using namespace RecoilMath;

namespace {
constexpr uint8_t RED = PlayerTeam::RED;
constexpr uint8_t BLUE = PlayerTeam::BLUE;

uint32_t FloatBits(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// CHECK_EQ prints decimal; a cross-compiler bit diff needs hex.
bool CheckBits(uint32_t actual, uint32_t golden, const char* label,
               const char* file, int line) {
    if (actual == golden) {
        return true;
    }
    char message[128];
    std::snprintf(message, sizeof message,
                  "CHECK_BITS failed: %s = 0x%08X, golden = 0x%08X", label,
                  static_cast<unsigned>(actual), static_cast<unsigned>(golden));
    ::test::RecordFailure(file, line, message);
    return false;
}
} // namespace

#define CHECK_BITS(actual, expected, label)                                  \
    do {                                                                     \
        if (!CheckBits((actual), (expected), (label), __FILE__, __LINE__)) { \
            return;                                                          \
        }                                                                    \
    } while (0)

TEST(decay_constant_matches_exp) {
  CHECK_NEAR(RecoilConfig::RED_SPEC.decayPerTick, std::exp(-4.0f / 64.0f), 1e-7f);
  CHECK_NEAR(RecoilConfig::BLUE_SPEC.decayPerTick, std::exp(-4.0f / 64.0f), 1e-7f);
}

TEST(no_decay_within_suspend_window) {
  RecoilState r{};
  RecoilOnShot(r, RED, 1, false);
  const float p = r.punchPitch;
  for (int i = 0; i < 15; ++i) {
    RecoilTick(r, RED);
  }
  CHECK_EQ(r.punchPitch, p);
  RecoilTick(r, RED);
  RecoilTick(r, RED);
  CHECK(r.punchPitch < p);
}

TEST(decay_applies_exactly_after_window) {
  RecoilState r{};
  RecoilOnShot(r, BLUE, 1, false);
  const float punch = r.punchPitch;
  const float bloom = r.bloomDeg;
  for (uint32_t i = 0; i < RecoilConfig::FIRE_SUSPEND_DECAY_TICKS; ++i) {
    RecoilTick(r, BLUE);
  }
  CHECK_EQ(static_cast<uint32_t>(r.ticksSinceShot),
           RecoilConfig::FIRE_SUSPEND_DECAY_TICKS);
  CHECK_EQ(r.punchPitch, punch);
  CHECK_EQ(r.bloomDeg, bloom);
  RecoilTick(r, BLUE);
  CHECK_EQ(r.punchPitch, punch * RecoilConfig::BLUE_SPEC.decayPerTick);
  CHECK_EQ(r.bloomDeg, bloom * RecoilConfig::BLUE_SPEC.decayPerTick);
}

TEST(ticks_saturate_at_255) {
  RecoilState r{};
  RecoilOnShot(r, RED, 1, false);
  for (int i = 0; i < 300; ++i) {
    RecoilTick(r, RED);
  }
  CHECK_EQ(static_cast<uint32_t>(r.ticksSinceShot), 255u);
  RecoilTick(r, RED);
  CHECK_EQ(static_cast<uint32_t>(r.ticksSinceShot), 255u);
}

TEST(fresh_state_defaults) {
  CHECK_EQ(sizeof(RecoilState), 24u);
  RecoilState r{};
  CHECK_EQ(static_cast<uint32_t>(r.ticksSinceShot), 255u);
  CHECK_EQ(r.punchPitch, 0.0f);
  CHECK_EQ(r.punchYaw, 0.0f);
  CHECK_EQ(r.shotKickPitch, 0.0f);
  CHECK_EQ(r.shotKickYaw, 0.0f);
  CHECK_EQ(r.bloomDeg, 0.0f);
  RecoilTick(r, RED);
  CHECK_EQ(static_cast<uint32_t>(r.ticksSinceShot), 255u);
}

TEST(punch_cap) {
  RecoilState r{};
  for (uint16_t i = 1; i <= 200; ++i) {
    RecoilOnShot(r, RED, i, false);
  }
  CHECK(r.punchPitch <=
        RecoilConfig::PUNCH_MAX_DEG * RecoilMath::kDegToRad + 1e-7f);
  CHECK(r.shotKickPitch <=
        RecoilConfig::SHOTKICK_MAX_DEG * RecoilMath::kDegToRad + 1e-7f);
}

TEST(spread_cap) {
  CHECK(RecoilSpreadRadians(RED, false, 99.0f, 1.0f) <=
        RecoilConfig::SPREAD_MAX_DEG * kDegToRad + 1e-7f);
}

TEST(pattern_deterministic) {
  float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f;
  RecoilConeOffset(0.02f, 7, a, b);
  RecoilConeOffset(0.02f, 7, c, d);
  CHECK_EQ(a, c);
  CHECK_EQ(b, d);
}

TEST(cone_offset_golden_vectors) {
  constexpr float spread = 0.02f;
  struct Golden {
    uint16_t fireCounter;
    uint32_t dPitchBits;
    uint32_t dYawBits;
  };
  // Same bits from g++ 14 (-ffp-contract=off) and MSVC 2022 (/fp:precise);
  // counter 65535 wraps the second hash input through uint16_t.
  constexpr Golden kGolden[] = {
      {0, 0x80000000u, 0x00000000u},
      {1, 0x3C89ABE7u, 0xBBA3ADE2u},
      {7, 0x3C4B5C31u, 0x3BB812FCu},
      {255, 0xBC6ACBE8u, 0x3C0B3822u},
      {256, 0xBADE6348u, 0xBC29A21Bu},
      {65535, 0x3B946EF8u, 0x3BFDE50Fu},
  };
  for (const Golden& g : kGolden) {
    float dPitch = 0.0f;
    float dYaw = 0.0f;
    RecoilConeOffset(spread, g.fireCounter, dPitch, dYaw);
    CHECK_BITS(FloatBits(dPitch), g.dPitchBits, "dPitch");
    CHECK_BITS(FloatBits(dYaw), g.dYawBits, "dYaw");
    // Hash01(0) is exactly 0, so counter 0 is the one legitimate all-zero
    // vector (it pins -0/+0); every other counter must be nonzero.
    if (g.fireCounter != 0) {
      CHECK(dPitch != 0.0f);
      CHECK(dYaw != 0.0f);
    }
  }
}

TEST(cone_offset_inside_spread) {
  constexpr float spread = 0.02f;
  for (uint16_t fireCounter = 1; fireCounter <= 60; ++fireCounter) {
    float dPitch = 0.0f;
    float dYaw = 0.0f;
    RecoilConeOffset(spread, fireCounter, dPitch, dYaw);
    CHECK(dPitch * dPitch + dYaw * dYaw <= spread * spread + 1e-9f);
  }
}

TEST(zigzag_yaw_alternates) {
  RecoilState r{};
  RecoilOnShot(r, RED, 1, false);
  const float y1 = r.punchYaw;
  RecoilOnShot(r, RED, 2, false);
  CHECK(r.punchYaw < y1);
}

TEST(ads_scales_punch_but_not_kick) {
  RecoilState hip{};
  RecoilState ads{};
  RecoilOnShot(hip, RED, 1, false);
  RecoilOnShot(ads, RED, 1, true);
  CHECK_NEAR(ads.punchPitch, hip.punchPitch * RecoilConfig::RED_SPEC.adsPunchScale,
             1e-9f);
  CHECK_NEAR(ads.punchYaw, hip.punchYaw * RecoilConfig::RED_SPEC.adsPunchScale,
             1e-9f);
  CHECK_EQ(ads.shotKickPitch, hip.shotKickPitch);
}

TEST(total_offsets_sum) {
  RecoilState r{};
  RecoilOnShot(r, BLUE, 3, false);
  float dPitch = 0.0f;
  float dYaw = 0.0f;
  RecoilTotalOffsets(r, dPitch, dYaw);
  CHECK_EQ(dPitch, r.punchPitch + r.shotKickPitch);
  CHECK_EQ(dYaw, r.punchYaw + r.shotKickYaw);
}

TEST(move_factor_clamped) {
  CHECK_EQ(MoveFactorFromVelocity(0.0f, 0.0f), 0.0f);
  CHECK_EQ(MoveFactorFromVelocity(8.0f, 0.0f), 1.0f);
  CHECK_EQ(MoveFactorFromVelocity(-8.0f, 0.0f), 1.0f);
  CHECK_EQ(MoveFactorFromVelocity(0.0f, 100.0f), 1.0f);
  CHECK_NEAR(MoveFactorFromVelocity(3.0f, 4.0f), 0.625f, 1e-7f);
}

TEST(recoil_config_matches_v1) {
  CHECK_EQ(static_cast<uint32_t>(RecoilConfig::PATTERN_LEN), 30u);
  CHECK_EQ(RecoilConfig::FIRE_SUSPEND_DECAY_TICKS, 16u);
  CHECK_EQ(RecoilConfig::PUNCH_MAX_DEG, 12.0f);
  CHECK_EQ(RecoilConfig::SPREAD_MAX_DEG, 1.8f);
  CHECK_EQ(RecoilConfig::SHOTKICK_MAX_DEG, 3.0f);

  const RecoilConfig::WeaponSpec& red = RecoilConfig::RED_SPEC;
  CHECK_EQ(red.punchPitchDeg, 1.6f);
  CHECK_EQ(red.punchYawDeg, 0.20f);
  CHECK_EQ(red.realKickPitchDeg, 0.05f);
  CHECK_EQ(red.spreadBaseDegHip, 1.2f);
  CHECK_EQ(red.spreadBaseDegAds, 0.2f);
  CHECK_EQ(red.bloomPerShotDeg, 0.15f);
  CHECK_EQ(red.bloomMaxDeg, 1.5f);
  CHECK_EQ(red.decayHz, 4.0f);
  CHECK_EQ(red.adsPunchScale, 0.8f);

  const RecoilConfig::WeaponSpec& blue = RecoilConfig::BLUE_SPEC;
  CHECK_EQ(blue.punchPitchDeg, 1.1f);
  CHECK_EQ(blue.punchYawDeg, 0.15f);
  CHECK_EQ(blue.realKickPitchDeg, 0.03f);
  CHECK_EQ(blue.spreadBaseDegHip, 1.2f);
  CHECK_EQ(blue.spreadBaseDegAds, 0.2f);
  CHECK_EQ(blue.bloomPerShotDeg, 0.15f);
  CHECK_EQ(blue.bloomMaxDeg, 1.5f);
  CHECK_EQ(blue.decayHz, 4.0f);
  CHECK_EQ(blue.adsPunchScale, 0.8f);
}
