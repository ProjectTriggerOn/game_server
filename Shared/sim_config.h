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
