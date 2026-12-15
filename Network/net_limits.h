#pragma once

#include <cstdint>
#include <cstddef>

#include "protocol.h"
#include "sim_config.h"

namespace NetLimits
{

    // Four packets per tick allow catch-up bursts. Depth 32 covers eight bursts.
    constexpr float INPUT_BUCKET_REFILL_PER_SECOND = 256.0f;
    constexpr float INPUT_BUCKET_REFILL_PER_TICK =
        INPUT_BUCKET_REFILL_PER_SECOND / static_cast<float>(sim::TICK_RATE);
    constexpr float INPUT_BUCKET_DEPTH = 32.0f;

    // Bound receive work per poll. Excess events stay queued for a later poll.
    constexpr int MAX_EVENTS_PER_POLL = 4096;

    // ENet applies this cap in both directions. Keep snapshots below the MTU.
    constexpr size_t MAX_PACKET_BYTES = 1024;

    static_assert(MAX_PACKET_BYTES >= 1 + sizeof(Snapshot),
                  "MAX_PACKET_BYTES too small for Snapshot");
}
