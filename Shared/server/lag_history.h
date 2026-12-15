#pragma once

#include <cstdint>

#include "../sim_config.h"
#include "../sim_math.h"

// Per-player position ring for lag compensation. The record for tick N is
// written after tick N's physics, so a shooter's viewTick maps back to exactly
// the state the client rendered.
class LagHistory {
public:
    static_assert(LagCompConfig::HISTORY_TICKS >
                      LagCompConfig::MAX_REWIND_TICKS,
                  "lag-comp history must cover the whole rewind window");

    void Clear() {
        for (Entry& entry : entries_) {
            entry = Entry{};
        }
    }

    void Record(uint32_t tick, sim::Vec3 pos, bool alive) {
        Entry& entry = entries_[tick % LagCompConfig::HISTORY_TICKS];
        entry.tick = tick;
        entry.pos = pos;
        entry.alive = alive;
    }

    // Unknown ticks answer true: a player is presumed visible rather than
    // hidden when the history cannot say otherwise. Tick 0 is the empty-slot
    // sentinel and is never recorded.
    bool WasAlive(uint32_t tick) const {
        if (tick == 0) {
            return true;
        }
        const Entry& entry = entries_[tick % LagCompConfig::HISTORY_TICKS];
        return entry.tick != tick || entry.alive;
    }

    sim::Vec3 Rewound(uint32_t viewTick, float viewFrac, uint32_t currentTick,
                      sim::Vec3 live) const {
        // Tick 0 is "no view data"; a future or in-flight tick has no record.
        if (viewTick == 0 || viewTick >= currentTick) {
            return live;
        }
        const Entry& a = entries_[viewTick % LagCompConfig::HISTORY_TICKS];
        if (a.tick != viewTick) {
            return live; // older than the ring or never written
        }
        if (!(viewFrac > 0.0f)) {
            return a.pos;
        }

        // Endpoint B is the live state while viewTick + 1 is still in flight.
        sim::Vec3 posB{};
        bool haveB = false;
        if (viewTick + 1 == currentTick) {
            posB = live;
            haveB = true;
        } else {
            const Entry& b =
                entries_[(viewTick + 1) % LagCompConfig::HISTORY_TICKS];
            if (b.tick == viewTick + 1 && b.alive) {
                posB = b.pos;
                haveB = true;
            }
        }
        if (!haveB) {
            return a.pos;
        }

        // Never lerp across a respawn teleport: the midpoint never existed.
        const float dx = posB.x - a.pos.x;
        const float dy = posB.y - a.pos.y;
        const float dz = posB.z - a.pos.z;
        if (dx * dx + dy * dy + dz * dz >
            LagCompConfig::TELEPORT_GUARD * LagCompConfig::TELEPORT_GUARD) {
            return a.pos;
        }
        return {a.pos.x + dx * viewFrac, a.pos.y + dy * viewFrac,
                a.pos.z + dz * viewFrac};
    }

private:
    struct Entry {
        uint32_t tick = 0;
        sim::Vec3 pos{};
        bool alive = false;
    };

    Entry entries_[LagCompConfig::HISTORY_TICKS]{};
};

// Anti-cheat bound shared by every shooter: a client-reported view tick is
// clamped into the rewind window and never extrapolated forward.
inline void ClampViewTick(uint32_t& viewTick, float& viewFrac,
                          uint32_t currentTick) {
    if (viewTick == 0) {
        return;
    }
    const uint32_t minTick =
        currentTick > LagCompConfig::MAX_REWIND_TICKS
            ? currentTick - LagCompConfig::MAX_REWIND_TICKS
            : 1u;
    if (viewTick < minTick) {
        viewTick = minTick;
    }
    if (viewTick > currentTick) {
        viewTick = currentTick;
        viewFrac = 0.0f;
    }
    if (!(viewFrac >= 0.0f && viewFrac < 1.0f)) {
        viewFrac = 0.0f;
    }
}
