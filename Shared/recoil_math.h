#pragma once

#include <cmath>
#include <cstdint>

#include "sim_config.h"
#include "sim_math.h"

// Shared by server and client prediction. fireCounter drives the pattern;
// sim::Sin/Cos keeps trig identical across platforms (sqrt/fmin are exact).
namespace RecoilMath {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

// Per-player integration state: punch/shotKick in radians, bloom in degrees.
struct RecoilState {
    float punchPitch    = 0.0f;  // visual punch, decays to zero
    float punchYaw      = 0.0f;  // visual sway, decays to zero
    float shotKickPitch = 0.0f;  // real kick, accumulates, never decays
    float shotKickYaw   = 0.0f;  // real sway, accumulates, never decays
    float bloomDeg      = 0.0f;  // spread growth, decays with punch
    // 255 doubles as "never fired": decay is unconditional past the window.
    uint8_t ticksSinceShot = 255;
    uint8_t pad[3];  // explicit tail padding; the size is a layout contract
};
static_assert(sizeof(RecoilState) == 24,
              "RecoilState is part of PlayerSimState's fixed layout");

// Deterministic u16 -> [0,1): the pattern's only randomness, equal everywhere.
inline float Hash01(uint16_t v) {
    uint32_t x = v * 2654435761u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    return static_cast<float>(x & 0x00FFFFFFu) / 16777216.0f;
}

// Ramp 0.6 -> 1.0 by shot 5 so taps kick less than a sustained burst. The
// envelope follows the pattern index, so it cycles after a full mag.
inline float PunchEnvelope(uint16_t burstIdx) {
    static constexpr float ENV[4] = {0.6f, 0.75f, 0.9f, 1.0f};
    return ENV[burstIdx < 4 ? burstIdx : 3];
}

// Horizontal speed only: a jump must not widen the cone. Clamped because air
// strafe can exceed MAX_RUN_SPEED, and taken from the reconciled velocity so
// the client's crosshair and the server's ray agree on the cone.
inline float MoveFactorFromVelocity(float velX, float velZ) {
    const float speed = std::sqrt(velX * velX + velZ * velZ);
    const float f = speed / PhysicsConfig::MAX_RUN_SPEED;
    if (f < 0.0f) {
        return 0.0f;
    }
    return f > 1.0f ? 1.0f : f;
}

// Movement multiplies the base cone (HIP punished more than ADS); bloom is
// added unscaled so accumulated spray, not movement, dominates the spread.
inline float RecoilSpreadRadians(uint8_t teamId, bool ads, float bloomDeg,
                                 float moveFactor) {
    const RecoilConfig::WeaponSpec& w = RecoilConfig::SpecForTeam(teamId);
    const float base = (ads ? w.spreadBaseDegAds : w.spreadBaseDegHip) * kDegToRad;
    const float moveMult = 1.0f + moveFactor * (ads ? 0.3f : 0.5f);
    const float total = base * moveMult + bloomDeg * kDegToRad;
    const float cap = RecoilConfig::SPREAD_MAX_DEG * kDegToRad;
    return total > cap ? cap : total;
}

// Two independent uniform samples map into the unit disc (sqrt for uniform
// area cover), scaled by the cone half-angle. The outputs are angle offsets
// applied to the raw view, not a renormalized direction.
inline void RecoilConeOffset(float spreadRad, uint16_t fireCounter,
                             float& outDPitch, float& outDYaw) {
    const float r0 = Hash01(fireCounter);
    const float r1 = Hash01(static_cast<uint16_t>(fireCounter + 0x9E37u));
    const float r = std::sqrt(r0) * spreadRad;  // uniform disc radius
    const float ang = r1 * (2.0f * sim::PI);    // uniform angle
    outDYaw = r * sim::Sin(ang);
    outDPitch = r * sim::Cos(ang);
}

// Applies one resolved shot's punch, kick, bloom and caps, and restarts the
// suspend window. fireCounter was already incremented, so idx is this shot's.
inline void RecoilOnShot(RecoilState& rs, uint8_t team, uint16_t fireCounter,
                         bool ads) {
    rs.ticksSinceShot = 0;
    const uint16_t idx =
        static_cast<uint16_t>((fireCounter - 1u) % RecoilConfig::PATTERN_LEN);
    const RecoilConfig::WeaponSpec& w = RecoilConfig::SpecForTeam(team);
    const float env = PunchEnvelope(idx);
    const float adsS = ads ? w.adsPunchScale : 1.0f;
    const float zig = (idx & 1u) ? -1.0f : 1.0f;  // sway alternates each shot
    rs.punchPitch += w.punchPitchDeg * kDegToRad * env * adsS;
    rs.punchYaw += w.punchYawDeg * kDegToRad * env * adsS * zig;
    rs.shotKickPitch += w.realKickPitchDeg * kDegToRad;
    rs.bloomDeg = std::fmin(rs.bloomDeg + w.bloomPerShotDeg, w.bloomMaxDeg);
    rs.punchPitch = std::fmin(rs.punchPitch, RecoilConfig::PUNCH_MAX_DEG * kDegToRad);
    rs.shotKickPitch =
        std::fmin(rs.shotKickPitch, RecoilConfig::SHOTKICK_MAX_DEG * kDegToRad);
}

// Punch and bloom recover only after the trigger has been released for the
// suspend window; shotKick is the real trajectory component and never decays.
inline void RecoilTick(RecoilState& rs, uint8_t team) {
    if (static_cast<uint32_t>(rs.ticksSinceShot) >=
        RecoilConfig::FIRE_SUSPEND_DECAY_TICKS) {
        const float k = RecoilConfig::SpecForTeam(team).decayPerTick;
        rs.punchPitch *= k;
        rs.punchYaw *= k;
        rs.bloomDeg *= k;
    }
    if (rs.ticksSinceShot < 255) {
        ++rs.ticksSinceShot;
    }
}

// WYSIWYG: the server's ray and the client's rendered view add the same
// offsets to the raw yaw/pitch, so bullets follow the punched view.
inline void RecoilTotalOffsets(const RecoilState& rs, float& outDPitch,
                               float& outDYaw) {
    outDPitch = rs.punchPitch + rs.shotKickPitch;
    outDYaw = rs.punchYaw + rs.shotKickYaw;
}

} // namespace RecoilMath
