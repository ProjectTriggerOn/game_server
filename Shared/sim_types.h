#pragma once
#include <cstdint>

namespace InputButtons {
constexpr uint16_t JUMP = 1 << 0;
constexpr uint16_t FIRE = 1 << 1;
constexpr uint16_t ADS = 1 << 2;
constexpr uint16_t RELOAD = 1 << 3;
constexpr uint16_t INSPECT = 1 << 4;
constexpr uint16_t SPRINT = 1 << 5;
constexpr uint16_t ALL = 0x3F;
} // namespace InputButtons

namespace NetStateFlags {
// IS_DEAD and IS_FROZEN are server-owned; the simulation never sets them.
constexpr uint32_t IS_JUMPING = 1 << 0;
constexpr uint32_t IS_GROUNDED = 1 << 1;
constexpr uint32_t IS_FIRING = 1 << 2;
constexpr uint32_t IS_ADS = 1 << 3;
constexpr uint32_t IS_RELOADING = 1 << 4;
constexpr uint32_t IS_RELOAD_EMPTY = 1 << 5;
constexpr uint32_t IS_DEAD = 1 << 6;
constexpr uint32_t IS_INSPECTING = 1 << 7;
constexpr uint32_t IS_FROZEN = 1 << 8;
} // namespace NetStateFlags

namespace PlayerTeam {
constexpr uint8_t RED = 0;
constexpr uint8_t BLUE = 1;
} // namespace PlayerTeam

// One command per server tick. pressed carries every button that went down at
// any point during the tick, so a tap shorter than a tick is not lost.
struct InputCmd {
    uint32_t tick;
    float moveX, moveY, yaw, pitch;
    uint16_t held, pressed;
    uint32_t viewTick;
    float viewFrac;
};

static_assert(sizeof(InputCmd) == 32, "InputCmd layout is a wire contract");
