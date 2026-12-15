#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "recoil_math.h"
#include "sim_collision.h"
#include "sim_config.h"
#include "sim_math.h"
#include "sim_raycast.h"
#include "sim_types.h"

// The one deterministic player step. Client prediction and the server run
// exactly this code, so the field layout and the rule order below are the
// reconciliation contract; keep them bit-stable across compilers.
namespace sim {

struct PlayerSimState {
    Vec3 position;
    Vec3 velocity;
    float yaw, pitch;
    uint32_t flags;
    float fireCooldown;
    uint16_t fireCounter, reloadTicksLeft;
    uint8_t ammo, ammoReserve, health, jumpBufferTicks;
    RecoilMath::RecoilState recoil;
};
static_assert(sizeof(PlayerSimState) == 72,
              "PlayerSimState layout is a wire contract");

struct StepEvents {
    bool fired = false;
    bool reloadStarted = false;
    bool reloadFinished = false;
    bool jumped = false;
    bool landed = false;
    bool dryFire = false;
};

inline PlayerSimState SpawnState(Vec3 position, float yaw) {
    PlayerSimState s{};
    s.position = position;
    s.yaw = yaw;
    s.flags = NetStateFlags::IS_GROUNDED;
    s.ammo = WeaponConfig::MAG_SIZE;
    s.ammoReserve = WeaponConfig::MAX_RESERVE;
    s.health = MatchConfig::MAX_HEALTH;
    s.recoil.ticksSinceShot = 255;
    return s;
}

// A new life keeps the fire counter (the recoil pattern continues across
// respawns), the phase-owned freeze and the client-owned pitch.
inline void Respawn(PlayerSimState& s, Vec3 position, float yaw) {
    s.position = position;
    s.yaw = yaw;
    s.velocity = {0.0f, 0.0f, 0.0f};
    // IS_DEAD clears with the respawn; IS_FROZEN belongs to the match phase,
    // so it survives until the phase changes.
    s.flags = NetStateFlags::IS_GROUNDED | (s.flags & NetStateFlags::IS_FROZEN);
    s.fireCooldown = 0.0f;
    s.reloadTicksLeft = 0;
    s.ammo = WeaponConfig::MAG_SIZE;
    s.ammoReserve = WeaponConfig::MAX_RESERVE;
    s.health = MatchConfig::MAX_HEALTH;
    s.jumpBufferTicks = 0;
    s.recoil = RecoilMath::RecoilState{};
}

struct ShotRay {
    Vec3 origin;
    Vec3 dir;
};

namespace detail {

inline void StartReload(PlayerSimState& s, bool empty) {
    if (empty) {
        s.reloadTicksLeft = static_cast<uint16_t>(WeaponConfig::RELOAD_EMPTY_TICKS);
        s.flags |= NetStateFlags::IS_RELOAD_EMPTY;
    } else {
        s.reloadTicksLeft = static_cast<uint16_t>(WeaponConfig::RELOAD_TICKS);
    }
    s.flags |= NetStateFlags::IS_RELOADING;
}

} // namespace detail

// Rule order is binding; both prediction and the server rely on it.
inline StepEvents StepPlayer(PlayerSimState& s, const InputCmd& command,
                             uint8_t team, const std::vector<Collider>& world) {
    StepEvents ev;
    bool reloadBegan = false;

    // 1. Sanitise before anything reads the command. Yaw is bounded to
    // +/-1000 rad (inside Sin/Cos's exact range) before wrapping, so a huge
    // finite value cannot reach the polynomials; fmin/fmax turn a NaN into a
    // bound for every field.
    InputCmd cmd = command;
    cmd.moveX = std::fmin(std::fmax(cmd.moveX, -1.0f), 1.0f);
    cmd.moveY = std::fmin(std::fmax(cmd.moveY, -1.0f), 1.0f);
    cmd.yaw = std::fmin(std::fmax(cmd.yaw, -1000.0f), 1000.0f);
    cmd.yaw = cmd.yaw - TWO_PI * std::floor((cmd.yaw + PI) / TWO_PI);
    // The float product can land an ulp outside the half-open range.
    cmd.yaw = std::fmin(std::fmax(cmd.yaw, -PI), PI);
    cmd.pitch = std::fmin(std::fmax(cmd.pitch, -PI * 0.5f), PI * 0.5f);
    s.yaw = cmd.yaw;
    s.pitch = cmd.pitch;

    // 2. A dead player's command only turns the camera.
    if ((s.flags & NetStateFlags::IS_DEAD) != 0) {
        return ev;
    }

    // 3. Reload countdown. A reload started below is not decremented until the
    // next tick, so it lasts exactly RELOAD_TICKS steps.
    if (s.reloadTicksLeft > 0) {
        --s.reloadTicksLeft;
        if (s.reloadTicksLeft == 0) {
            const uint16_t needed =
                static_cast<uint16_t>(WeaponConfig::MAG_SIZE - s.ammo);
            const uint16_t refill =
                needed < s.ammoReserve ? needed : s.ammoReserve;
            s.ammo = static_cast<uint8_t>(s.ammo + refill);
            s.ammoReserve = static_cast<uint8_t>(s.ammoReserve - refill);
            s.flags &= ~(NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY);
            ev.reloadFinished = true;
        }
    }

    // 4. Frozen phases drop the command but keep gravity and collision on the
    // same code path as a live tick.
    const bool frozen = (s.flags & NetStateFlags::IS_FROZEN) != 0;
    if (frozen) {
        cmd.moveX = 0.0f;
        cmd.moveY = 0.0f;
        cmd.held = 0;
        cmd.pressed = 0;
        s.velocity.x = 0.0f;
        s.velocity.z = 0.0f;
        s.jumpBufferTicks = 0;
    }

    // 5. Intent flags come from this tick's command, not the previous one.
    if (((cmd.held | cmd.pressed) & InputButtons::FIRE) != 0) {
        s.flags |= NetStateFlags::IS_FIRING;
    } else {
        s.flags &= ~NetStateFlags::IS_FIRING;
    }
    if ((cmd.held & InputButtons::ADS) != 0) {
        s.flags |= NetStateFlags::IS_ADS;
    } else {
        s.flags &= ~NetStateFlags::IS_ADS;
    }

    // 6. Manual reload.
    if ((cmd.pressed & InputButtons::RELOAD) != 0 && s.reloadTicksLeft == 0 &&
        s.ammo < WeaponConfig::MAG_SIZE && s.ammoReserve > 0) {
        detail::StartReload(s, s.ammo == 0);
        reloadBegan = true;
    }

    // 7. Trigger edges cancel a reload with no refill; a held trigger does not.
    constexpr uint16_t kReloadInterruptMask =
        InputButtons::FIRE | InputButtons::ADS | InputButtons::SPRINT |
        InputButtons::JUMP;
    if (s.reloadTicksLeft > 0 && (cmd.pressed & kReloadInterruptMask) != 0) {
        s.reloadTicksLeft = 0;
        s.flags &= ~(NetStateFlags::IS_RELOADING | NetStateFlags::IS_RELOAD_EMPTY);
    }

    // 8. Inspect.
    constexpr uint16_t kActionMask =
        InputButtons::FIRE | InputButtons::ADS | InputButtons::RELOAD |
        InputButtons::JUMP | InputButtons::SPRINT;
    if ((cmd.pressed & InputButtons::INSPECT) != 0) {
        s.flags |= NetStateFlags::IS_INSPECTING;
    } else if ((s.flags & NetStateFlags::IS_INSPECTING) != 0 &&
               (((cmd.held | cmd.pressed) & kActionMask) != 0 ||
                std::fabs(cmd.moveX) > 0.01f ||
                std::fabs(cmd.moveY) > 0.01f)) {
        s.flags &= ~NetStateFlags::IS_INSPECTING;
    }

    // 9. Movement, ported from v1 SimulatePlayerPhysics. Only a press arms the
    // jump buffer, so a held jump never re-jumps.
    const bool wasGrounded = (s.flags & NetStateFlags::IS_GROUNDED) != 0;
    bool grounded = wasGrounded;

    if ((cmd.pressed & InputButtons::JUMP) != 0) {
        s.jumpBufferTicks = static_cast<uint8_t>(PhysicsConfig::JUMP_BUFFER_TICKS);
    }

    const float frontX = Sin(s.yaw);
    const float frontZ = Cos(s.yaw);
    const float rightX = frontZ;
    const float rightZ = -frontX;

    float moveX = cmd.moveX * rightX + cmd.moveY * frontX;
    float moveZ = cmd.moveX * rightZ + cmd.moveY * frontZ;

    float moveMag = std::sqrt(moveX * moveX + moveZ * moveZ);
    if (moveMag > 1.0f) {
        moveX /= moveMag;
        moveZ /= moveMag;
        moveMag = 1.0f;
    }

    const float maxSpeed = (cmd.held & InputButtons::SPRINT) != 0
                               ? PhysicsConfig::MAX_RUN_SPEED
                               : PhysicsConfig::MAX_WALK_SPEED;
    const float targetVelX = moveX * maxSpeed;
    const float targetVelZ = moveZ * maxSpeed;

    if (grounded) {
        const float accelStep = PhysicsConfig::GROUND_ACCEL * TICK_DT;
        const float diffX = targetVelX - s.velocity.x;
        if (std::fabs(diffX) <= accelStep) {
            s.velocity.x = targetVelX;
        } else {
            s.velocity.x += (diffX > 0.0f) ? accelStep : -accelStep;
        }
        const float diffZ = targetVelZ - s.velocity.z;
        if (std::fabs(diffZ) <= accelStep) {
            s.velocity.z = targetVelZ;
        } else {
            s.velocity.z += (diffZ > 0.0f) ? accelStep : -accelStep;
        }

        if (s.jumpBufferTicks > 0) {
            s.velocity.y = PhysicsConfig::JUMP_VELOCITY;
            s.flags &= ~NetStateFlags::IS_GROUNDED;
            s.flags |= NetStateFlags::IS_JUMPING;
            grounded = false;
            s.jumpBufferTicks = 0;
            ev.jumped = true;
        }
    } else {
        const float airStep = PhysicsConfig::AIR_ACCEL * TICK_DT;
        if (moveMag > 0.01f) {
            s.velocity.x += moveX * airStep;
            s.velocity.z += moveZ * airStep;

            const float horizSpeed = std::sqrt(s.velocity.x * s.velocity.x +
                                               s.velocity.z * s.velocity.z);
            const float airCap = maxSpeed * PhysicsConfig::AIR_STRAFE_SPEED_MULT;
            if (horizSpeed > airCap) {
                const float scale = airCap / horizSpeed;
                s.velocity.x *= scale;
                s.velocity.z *= scale;
            }
        }
    }

    if (!wasGrounded) {
        s.velocity.y -= PhysicsConfig::GRAVITY * TICK_DT;
    }

    s.position.x += s.velocity.x * TICK_DT;
    s.position.z += s.velocity.z * TICK_DT;
    s.position.y += s.velocity.y * TICK_DT;

    if (world.empty()) {
        // v1 fallback for a map with no colliders: a floor at y = 0.
        if (s.position.y <= 0.0f) {
            s.position.y = 0.0f;
            s.velocity.y = 0.0f;
            s.flags |= NetStateFlags::IS_GROUNDED;
            s.flags &= ~NetStateFlags::IS_JUMPING;
            if (!wasGrounded) {
                ev.landed = true;
            }
        }
    } else {
        const CapsuleResult result =
            ResolveCapsule(world, s.position, PhysicsConfig::PLAYER_HEIGHT,
                           PhysicsConfig::CAPSULE_RADIUS, s.velocity);
        s.position = result.position;
        s.velocity = result.velocity;
        if (result.grounded) {
            s.flags |= NetStateFlags::IS_GROUNDED;
            s.flags &= ~NetStateFlags::IS_JUMPING;
            if (!wasGrounded) {
                ev.landed = true;
            }
        } else {
            s.flags &= ~NetStateFlags::IS_GROUNDED;
        }
    }

    // A buffer that expires mid-air must not fire on a later landing.
    if ((s.flags & NetStateFlags::IS_GROUNDED) == 0 && s.jumpBufferTicks > 0) {
        --s.jumpBufferTicks;
    }

    // 10. Fire: the cooldown is decremented every tick so tap-spam cannot beat
    // the RPM, and the leftover overshoot is carried into the next interval.
    const bool wasCooling = s.fireCooldown > 0.0f;
    if (wasCooling) {
        s.fireCooldown -= TICK_DT;
    }

    const bool blocked =
        (s.flags & (NetStateFlags::IS_RELOADING | NetStateFlags::IS_INSPECTING)) != 0 ||
        frozen;
    if (blocked || (s.flags & NetStateFlags::IS_FIRING) == 0) {
        if (s.fireCooldown < 0.0f) {
            s.fireCooldown = 0.0f;
        }
    } else if (s.fireCooldown <= 0.0f) {
        if (s.ammo == 0) {
            if (s.ammoReserve > 0) {
                detail::StartReload(s, true);
                reloadBegan = true;
            } else if ((cmd.pressed & InputButtons::FIRE) != 0) {
                ev.dryFire = true;
            }
        } else {
            --s.ammo;
            ++s.fireCounter;
            s.fireCooldown = wasCooling
                                 ? s.fireCooldown + WeaponConfig::FireInterval(team)
                                 : WeaponConfig::FireInterval(team);
            RecoilMath::RecoilOnShot(s.recoil, team, s.fireCounter,
                                     (s.flags & NetStateFlags::IS_ADS) != 0);
            ev.fired = true;
            if (s.ammo == 0 && s.ammoReserve > 0) {
                detail::StartReload(s, true);
                reloadBegan = true;
            }
        }
    }

    // A reload that was started and cancelled on the same tick never runs, so
    // it is not reported.
    ev.reloadStarted = reloadBegan && s.reloadTicksLeft > 0;

    // 11. Recoil recovery runs after a shot so a firing tick decays once.
    RecoilMath::RecoilTick(s.recoil, team);
    return ev;
}

// Valid right after the step that fired: post-step eye and tick recoil, so
// the client's rendered ray and the server's hitscan agree.
inline ShotRay ComputeShotRay(const PlayerSimState& s, uint8_t team) {
    ShotRay ray;
    ray.origin = {s.position.x, s.position.y + PhysicsConfig::EYE_HEIGHT,
                  s.position.z};

    float dPitch = 0.0f;
    float dYaw = 0.0f;
    RecoilMath::RecoilTotalOffsets(s.recoil, dPitch, dYaw);

    const float moveFactor =
        RecoilMath::MoveFactorFromVelocity(s.velocity.x, s.velocity.z);
    const float spread =
        RecoilMath::RecoilSpreadRadians(team,
                                        (s.flags & NetStateFlags::IS_ADS) != 0,
                                        s.recoil.bloomDeg, moveFactor);
    float conePitch = 0.0f;
    float coneYaw = 0.0f;
    RecoilMath::RecoilConeOffset(spread, s.fireCounter, conePitch, coneYaw);

    ray.dir = DirectionFromYawPitch(s.yaw + dYaw + coneYaw,
                                    s.pitch + dPitch + conePitch);
    return ray;
}

// Reconciliation keeps the discrete life state exact and tolerates only the
// float drift a replay cannot avoid. Every float test is written as
// `!(diff <= tol)` so a NaN counts as a mismatch. The look angles are
// client-owned.
inline bool StatesMatch(const PlayerSimState& predicted,
                        const PlayerSimState& server) {
    const float posTolerance = 1e-3f;
    if (!(std::fabs(predicted.position.x - server.position.x) <= posTolerance) ||
        !(std::fabs(predicted.position.y - server.position.y) <= posTolerance) ||
        !(std::fabs(predicted.position.z - server.position.z) <= posTolerance)) {
        return false;
    }
    if (!(std::fabs(predicted.velocity.x - server.velocity.x) <= posTolerance) ||
        !(std::fabs(predicted.velocity.y - server.velocity.y) <= posTolerance) ||
        !(std::fabs(predicted.velocity.z - server.velocity.z) <= posTolerance)) {
        return false;
    }
    if (predicted.flags != server.flags ||
        predicted.ammo != server.ammo ||
        predicted.ammoReserve != server.ammoReserve ||
        predicted.fireCounter != server.fireCounter ||
        predicted.reloadTicksLeft != server.reloadTicksLeft ||
        predicted.jumpBufferTicks != server.jumpBufferTicks ||
        predicted.recoil.ticksSinceShot != server.recoil.ticksSinceShot) {
        return false;
    }
    const float cooldownTolerance = 1e-4f;
    if (!(std::fabs(predicted.fireCooldown - server.fireCooldown) <=
          cooldownTolerance)) {
        return false;
    }
    const float recoilTolerance = 1e-5f;
    if (!(std::fabs(predicted.recoil.punchPitch -
                    server.recoil.punchPitch) <= recoilTolerance) ||
        !(std::fabs(predicted.recoil.punchYaw -
                    server.recoil.punchYaw) <= recoilTolerance) ||
        !(std::fabs(predicted.recoil.shotKickPitch -
                    server.recoil.shotKickPitch) <= recoilTolerance) ||
        !(std::fabs(predicted.recoil.shotKickYaw -
                    server.recoil.shotKickYaw) <= recoilTolerance) ||
        !(std::fabs(predicted.recoil.bloomDeg -
                    server.recoil.bloomDeg) <= recoilTolerance)) {
        return false;
    }
    return true;
}

// One underrun rule shared by the server input buffer and the client's
// startup/resync fill. The facing arguments only apply before the first real
// command; afterwards the last real command's look is kept.
inline InputCmd UnderrunCommand(const InputCmd* lastReal, uint32_t tick,
                                uint32_t ticksSinceReal, float facingYaw,
                                float facingPitch) {
    InputCmd cmd{};
    if (lastReal == nullptr) {
        cmd.yaw = facingYaw;
        cmd.pitch = facingPitch;
    } else {
        cmd = *lastReal;
        if (ticksSinceReal > LagCompConfig::STALE_INPUT_TICKS) {
            cmd.moveX = 0.0f;
            cmd.moveY = 0.0f;
            cmd.held = 0;
        }
    }
    cmd.tick = tick;
    cmd.pressed = 0;
    return cmd;
}

} // namespace sim
