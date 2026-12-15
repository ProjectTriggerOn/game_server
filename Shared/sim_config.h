#pragma once
#include <cstddef>
#include <cstdint>

#include "sim_types.h"

namespace sim {
constexpr int TICK_RATE = 64;
constexpr float TICK_DT = 1.0f / 64;

// Durations live in seconds; ticks are always rounded to nearest.
constexpr uint32_t SecondsToTicks(double seconds) {
    return static_cast<uint32_t>(seconds * TICK_RATE + 0.5);
}
} // namespace sim

namespace PhysicsConfig {
constexpr float MAX_WALK_SPEED = 5.0f;
constexpr float MAX_RUN_SPEED = 8.0f;
constexpr float GROUND_ACCEL = 50.0f;
constexpr float AIR_ACCEL = 2.0f;
constexpr float GRAVITY = 20.0f;
constexpr float AIR_STRAFE_SPEED_MULT = 1.2f;
constexpr float GROUND_NORMAL_THRESHOLD = 0.7f;
// Tuned so the 64 Hz apex keeps the jump height v1 had at 32 Hz.
constexpr float JUMP_VELOCITY = 8.155f;
constexpr float EYE_HEIGHT = 1.5f;
constexpr float PLAYER_HEIGHT = 1.6f;
constexpr float CAPSULE_RADIUS = 0.3f;
constexpr uint32_t JUMP_BUFFER_TICKS = sim::SecondsToTicks(0.1);
} // namespace PhysicsConfig

namespace WeaponConfig {
constexpr uint8_t MAG_SIZE = 30;
constexpr uint8_t MAX_RESERVE = 90;
// Reload durations come from the arm animation lengths (1.9197 s / 2.7 s).
constexpr uint32_t RELOAD_TICKS = sim::SecondsToTicks(1.9197);
constexpr uint32_t RELOAD_EMPTY_TICKS = sim::SecondsToTicks(2.7);
constexpr float RED_RPM = 600.0f;
constexpr float BLUE_RPM = 800.0f;
constexpr uint8_t RED_DAMAGE = 34;
constexpr uint8_t BLUE_DAMAGE = 25;

constexpr float FireInterval(uint8_t team) {
    return 60.0f / (team == PlayerTeam::BLUE ? BLUE_RPM : RED_RPM);
}
} // namespace WeaponConfig

namespace RecoilConfig {
constexpr uint16_t PATTERN_LEN = 30;  // one mag: idx = (fireCounter - 1) % 30

// Punch and bloom do not decay while shots land closer than this, so a burst
// accumulates; recovery starts only after the trigger has been released this long.
constexpr uint32_t FIRE_SUSPEND_DECAY_TICKS = sim::SecondsToTicks(0.25);
// Hard cap on visual punch: a full-mag dump must not point the camera at the sky.
constexpr float PUNCH_MAX_DEG = 12.0f;
// Caps base × moveMult + bloom; a dump must spread but stay controllable.
constexpr float SPREAD_MAX_DEG = 1.8f;
// shotKick never decays, so it needs its own bound; 3° is 60 RED rounds.
constexpr float SHOTKICK_MAX_DEG = 3.0f;

struct WeaponSpec {
    float punchPitchDeg;     // per-shot punch rise at full envelope (deg)
    float punchYawDeg;       // per-shot yaw sway amplitude (deg), zigzag sign
    float realKickPitchDeg;  // real (non-decaying) kick per shot (deg)
    float spreadBaseDegHip;  // starting cone half-angle HIP (deg)
    float spreadBaseDegAds;  // starting cone half-angle ADS (deg)
    float bloomPerShotDeg;   // spread growth per shot (deg)
    float bloomMaxDeg;       // spread growth cap (deg)
    float decayHz;           // punch/bloom exponential decay rate (1/s)
    float adsPunchScale;     // punch scale while ADS (0.8 = steadier)
    // exp(-decayHz * sim::TICK_DT) at 64 Hz: the same decay per tick.
    float decayPerTick;
};

// inline so SpecForTeam's returned reference names one object in every TU.
// RED: heavy rifle, 600 RPM (matches RED_RPM/RED_DAMAGE).
inline constexpr WeaponSpec RED_SPEC{
    /*punchPitchDeg    */ 1.6f,
    /*punchYawDeg      */ 0.20f,
    /*realKickPitchDeg */ 0.05f,
    /*spreadBaseDegHip */ 1.2f,
    /*spreadBaseDegAds */ 0.2f,
    /*bloomPerShotDeg  */ 0.15f,
    /*bloomMaxDeg      */ 1.5f,
    /*decayHz          */ 4.0f,
    /*adsPunchScale    */ 0.8f,
    /*decayPerTick     */ 0.93941306f,
};
// BLUE: light rifle, 800 RPM (matches BLUE_RPM/BLUE_DAMAGE).
inline constexpr WeaponSpec BLUE_SPEC{
    /*punchPitchDeg    */ 1.1f,
    /*punchYawDeg      */ 0.15f,
    /*realKickPitchDeg */ 0.03f,
    /*spreadBaseDegHip */ 1.2f,
    /*spreadBaseDegAds */ 0.2f,
    /*bloomPerShotDeg  */ 0.15f,
    /*bloomMaxDeg      */ 1.5f,
    /*decayHz          */ 4.0f,
    /*adsPunchScale    */ 0.8f,
    /*decayPerTick     */ 0.93941306f,
};

constexpr const WeaponSpec& SpecForTeam(uint8_t teamId) {
    return (teamId == PlayerTeam::RED) ? RED_SPEC : BLUE_SPEC;
}
} // namespace RecoilConfig

namespace MatchConfig {
constexpr uint16_t SCORE_LIMIT = 10;
constexpr float MATCH_DURATION = 60.0f;
constexpr std::size_t MIN_PLAYERS = 2;
constexpr float COUNTDOWN_DURATION = 5.0f;
constexpr uint8_t MAX_HEALTH = 200;
constexpr uint32_t RESPAWN_TICKS = sim::SecondsToTicks(2.0);
} // namespace MatchConfig

namespace LagCompConfig {
constexpr uint32_t HISTORY_TICKS = 128;
constexpr uint32_t MAX_REWIND_TICKS = sim::SecondsToTicks(0.5);
constexpr float TELEPORT_GUARD = 2.0f;
constexpr uint32_t STALE_INPUT_TICKS = sim::SecondsToTicks(0.25);
} // namespace LagCompConfig
