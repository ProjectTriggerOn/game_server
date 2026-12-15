#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "protocol.h"
#include "sim_types.h"

// Decodes one INPUT payload (the type byte excluded). Every check runs on an
// aligned local copy first, so a rejected packet cannot leave a partly fixed
// packet in the caller's queue.
inline bool DecodeInputPacket(const uint8_t* payload, size_t len,
                              InputPacket& out) {
    if (payload == nullptr || len != sizeof(InputPacket)) {
        return false;
    }
    InputPacket decoded{};
    std::memcpy(&decoded, payload, sizeof(InputPacket));

    const uint8_t count = decoded.count;
    if (count < 1 || count > INPUT_REDUNDANCY) {
        return false;
    }
    for (uint8_t i = 0; i < count; ++i) {
        const InputCmd& cmd = decoded.cmds[i];
        if (cmd.tick != decoded.cmds[0].tick + i) {
            return false;
        }
        if (!std::isfinite(cmd.moveX) || !std::isfinite(cmd.moveY) ||
            !std::isfinite(cmd.yaw) || !std::isfinite(cmd.pitch) ||
            !std::isfinite(cmd.viewFrac)) {
            return false;
        }
        if (std::fabs(cmd.yaw) > 1.0e4f || std::fabs(cmd.pitch) > 1.0e4f ||
            std::fabs(cmd.moveX) > 2.0f || std::fabs(cmd.moveY) > 2.0f) {
            return false;
        }
    }

    for (uint8_t i = 0; i < count; ++i) {
        InputCmd& cmd = decoded.cmds[i];
        // NaN is already rejected above; this also turns -1 and 1.5 into 0,
        // the only value Rewound treats as "no interpolation".
        if (!(cmd.viewFrac >= 0.0f && cmd.viewFrac < 1.0f)) {
            cmd.viewFrac = 0.0f;
        }
        cmd.held &= InputButtons::ALL;
        cmd.pressed &= InputButtons::ALL;
    }
    // Inactive commands are not validated wire bytes; zero them so no future
    // consumer iterating INPUT_REDUNDANCY can read them.
    for (uint8_t i = count; i < INPUT_REDUNDANCY; ++i) {
        decoded.cmds[i] = InputCmd{};
    }

    out = decoded;
    return true;
}
