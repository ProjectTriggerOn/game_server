#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "protocol.h"
#include "sim_collision.h"
#include "sim_player.h"
#include "sim_types.h"

namespace sim {

// One predicted command and the state after stepping it.
struct PredictedTick {
    InputCmd cmd;
    PlayerSimState state;
};

struct ReconcileResult {
    bool corrected;
    // Distance between the stored prediction and the server at serverTick,
    // measured before any replay.
    float positionError;
    bool fireRollback;
    bool ignored;
    bool needsResync;
};

class PredictionBuffer {
public:
    // Two seconds at 64 Hz: the span a snapshot can still be replayed from.
    static constexpr uint32_t SIZE = 128;

    // Drops the recorded history but keeps lastAccepted, so in-flight snapshots
    // older than an adopted one cannot pull the client back after a resync.
    void Clear() {
        for (PredictedTick& entry : entries_) {
            entry = PredictedTick{};
        }
        firstTick_ = 0;
        newest_ = 0;
    }

    // Full reset for a new session; the server restarts tick numbering.
    void Reset() {
        Clear();
        lastAccepted_ = 0;
    }

    void Record(const InputCmd& cmd, const PlayerSimState& after) {
        if (cmd.tick == 0) {
            return; // tick 0 is the empty-buffer sentinel
        }
        if (newest_ != 0 && cmd.tick != newest_ + 1) {
            Clear();
        }
        if (newest_ == 0) {
            firstTick_ = cmd.tick;
        }
        PredictedTick& entry = entries_[cmd.tick % SIZE];
        entry.cmd = cmd;
        entry.state = after;
        newest_ = cmd.tick;
    }

    const PredictedTick* Find(uint32_t tick) const {
        if (tick == 0) {
            return nullptr;
        }
        const PredictedTick& entry = entries_[tick % SIZE];
        return entry.cmd.tick == tick ? &entry : nullptr;
    }

    uint32_t NewestTick() const { return newest_; }

    ReconcileResult Reconcile(uint32_t serverTick, const PlayerSimState& server,
                              uint8_t team, const std::vector<Collider>& world,
                              PlayerSimState& current) {
        ReconcileResult result{};
        if (!TickNewer(serverTick, lastAccepted_)) {
            result.ignored = true;
            return result;
        }
        lastAccepted_ = serverTick;

        // Empty buffer and a client behind the server take the same path: the
        // first snapshot starts the prediction, so both ask for a resync fill.
        if (newest_ == 0 || TickNewer(serverTick, newest_)) {
            current = server;
            Clear();
            result.needsResync = true;
            return result;
        }
        if (TickNewer(firstTick_, serverTick)) {
            result.ignored = true;
            return result;
        }
        PredictedTick* predicted = FindMutable(serverTick);
        if (predicted == nullptr) {
            result.ignored = true; // recorded, then overwritten in the ring
            return result;
        }

        const Vec3 delta = predicted->state.position - server.position;
        result.positionError =
            std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
        const uint16_t fireDelta = static_cast<uint16_t>(
            server.fireCounter - predicted->state.fireCounter);
        result.fireRollback = fireDelta >= 0x8000u;

        if (StatesMatch(predicted->state, server)) {
            // Otherwise the next replay would resurrect the pre-damage health.
            CopyHealth(serverTick, newest_, server.health);
            current.health = server.health;
            return result;
        }

        PlayerSimState replayed = server;
        predicted->state = server;
        for (uint32_t tick = serverTick + 1;; ++tick) {
            PredictedTick* entry = FindMutable(tick);
            if (entry == nullptr) {
                break;
            }
            entry->state = replayed;
            StepPlayer(entry->state, entry->cmd, team, world);
            replayed = entry->state;
            if (tick == newest_) {
                break;
            }
        }
        current = replayed;
        result.corrected = true;
        return result;
    }

private:
    PredictedTick* FindMutable(uint32_t tick) {
        return const_cast<PredictedTick*>(Find(tick));
    }

    void CopyHealth(uint32_t from, uint32_t to, uint8_t health) {
        for (uint32_t tick = from;; ++tick) {
            PredictedTick* entry = FindMutable(tick);
            if (entry != nullptr) {
                entry->state.health = health;
            }
            if (tick == to) {
                break;
            }
        }
    }

    PredictedTick entries_[SIZE]{};
    uint32_t firstTick_ = 0;
    uint32_t newest_ = 0;
    uint32_t lastAccepted_ = 0;
};

} // namespace sim
