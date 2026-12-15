#pragma once

#include <cmath>
#include <cstdint>

#include "protocol.h"
#include "sim_config.h"

namespace sim {

// Client-side lead controller. Snapshot.inputLead reports how many ticks ahead
// of the consuming tick the client's commands arrive; the prediction clock is
// sped up or slowed down to hold that lead near TargetLead.
class InputClock {
public:
    void Reset() { *this = InputClock(); }

    void OnSnapshot(uint32_t serverTick, float inputLead, uint16_t underruns,
                    uint32_t clientTick);

    float TargetLead() const { return targetLead_; }

    double TimeScale() const;

    bool NeedsResync() const { return needsResync_; }

    enum class ResyncAction : uint8_t { JUMP, PAUSE, RENUMBER };

    // Pausing is clean only while the server still holds every predicted
    // command; its input buffer is 32 ticks, so half is the safe bound.
    static constexpr uint32_t MAX_PAUSE_TICKS = 16;

    // p0 = ResyncTick(...); newestTick = the last tick already predicted.
    static ResyncAction ActionFor(uint32_t p0, uint32_t newestTick);

    // Suppress stale feedback from the next tick actually sent, including
    // after a pause where that tick differs from ResyncTick().
    void OnResync(uint32_t newTick);

    uint32_t ResyncTick(uint32_t clientTick, uint32_t serverTick,
                        double rttSeconds) const;

    static uint32_t SeedTick(uint32_t serverTick, double rttSeconds,
                             float targetLead);

private:
    static constexpr uint32_t RELAX_TICKS = TICK_RATE * 5;
    static constexpr uint32_t RESYNC_SUPPRESS_TICKS = 8;

    bool LeadBranch() const {
        return leadResync_ && std::fabs(static_cast<double>(lead_)) < 64.0;
    }

    bool hasSnapshot_ = false;
    uint32_t serverTick_ = 0;
    // No snapshot yet: report the initial target so TimeScale is exactly 1.
    float lead_ = 1.5f;
    uint16_t underruns_ = 0;
    uint32_t olderClientTick_ = 0;
    uint32_t previousClientTick_ = 0;
    uint32_t quietTicks_ = 0;
    float targetLead_ = 1.5f;
    bool needsResync_ = false;
    bool leadResync_ = false;
    bool hasResync_ = false;
    uint32_t resyncTick_ = 0;
};

inline void InputClock::OnSnapshot(uint32_t serverTick, float inputLead,
                                   uint16_t underruns, uint32_t clientTick) {
    if (hasSnapshot_ && !TickNewer(serverTick, serverTick_)) {
        return;
    }
    const bool first = !hasSnapshot_;
    const uint32_t elapsed = first ? 0 : serverTick - serverTick_;

    hasSnapshot_ = true;
    serverTick_ = serverTick;
    lead_ = inputLead;

    if (!first) {
        const uint16_t increase =
            static_cast<uint16_t>(underruns - underruns_);
        if (increase != 0 && increase <= 32767) {
            targetLead_ += 1.0f;
            if (targetLead_ > 6.0f) {
                targetLead_ = 6.0f;
            }
            quietTicks_ = 0;
        } else {
            quietTicks_ += elapsed;
            uint32_t steps = quietTicks_ / RELAX_TICKS;
            quietTicks_ %= RELAX_TICKS;
            // More than 18 steps cannot lower the cap (6.0) any further, and a
            // huge tick jump must stay O(1).
            if (steps > 18) {
                steps = 18;
            }
            targetLead_ -= 0.25f * static_cast<float>(steps);
            if (targetLead_ < 1.5f) {
                targetLead_ = 1.5f;
            }
        }
    }
    // Frame quantization alone can move arrivals one tick apart
    // from nominal. Two extra ticks put the last two copies at risk on
    // similarly jittery uplinks. Reuse the normal quiet-time decay.
    const uint32_t advance = clientTick - previousClientTick_;
    const uint32_t pairAdvance = clientTick - olderClientTick_;
    const bool late = previousClientTick_ && advance >= 3 && advance <= 4;
    const bool drift = olderClientTick_ && pairAdvance >= 4 && pairAdvance <= 5;
    if (elapsed == 1 && (late || drift) && targetLead_ <= 3.5f) {
        targetLead_ = 3.5f;
        quietTicks_ = 0;
    }
    olderClientTick_ = elapsed == 1 ? previousClientTick_ : 0;
    previousClientTick_ = clientTick;
    underruns_ = underruns;

    const bool suppressed =
        hasResync_ && serverTick < resyncTick_ + RESYNC_SUPPRESS_TICKS;
    const bool leadTrigger =
        !suppressed && (lead_ < -1.0f || lead_ > targetLead_ + 8.0f);
    const bool behind = clientTick <= serverTick;
    needsResync_ = leadTrigger || behind;
    // A behind client must reseed even when the lead also looks wrong.
    leadResync_ = leadTrigger && !behind;
}

inline double InputClock::TimeScale() const {
    // In-flight snapshots still carry the pre-jump lead; steering on it would
    // push the clock the wrong way.
    if (hasResync_ && serverTick_ < resyncTick_ + RESYNC_SUPPRESS_TICKS) {
        return 1.0;
    }
    const double difference =
        static_cast<double>(targetLead_) - static_cast<double>(lead_);
    if (std::fabs(difference) <= 0.25) {
        return 1.0;
    }
    double adjustment = difference * 0.01;
    if (adjustment > 0.03) {
        adjustment = 0.03;
    }
    if (adjustment < -0.03) {
        adjustment = -0.03;
    }
    return 1.0 + adjustment;
}

inline void InputClock::OnResync(uint32_t newTick) {
    previousClientTick_ = olderClientTick_ = 0;
    hasResync_ = true;
    resyncTick_ = newTick;
    needsResync_ = false;
}

inline uint32_t InputClock::ResyncTick(uint32_t clientTick, uint32_t serverTick,
                                       double rttSeconds) const {
    // The result is P0, the next tick to predict, in both branches.
    if (LeadBranch()) {
        const long delta = std::lround(static_cast<double>(targetLead_) -
                                       static_cast<double>(lead_));
        return clientTick + 1u +
               static_cast<uint32_t>(static_cast<int32_t>(delta));
    }
    return SeedTick(serverTick, rttSeconds, targetLead_);
}

inline InputClock::ResyncAction InputClock::ActionFor(uint32_t p0,
                                                      uint32_t newestTick) {
    if (TickNewer(p0, newestTick)) {
        return ResyncAction::JUMP;
    }
    const uint32_t distance = newestTick + 1u - p0;
    return distance <= MAX_PAUSE_TICKS ? ResyncAction::PAUSE
                                       : ResyncAction::RENUMBER;
}

inline uint32_t InputClock::SeedTick(uint32_t serverTick, double rttSeconds,
                                     float targetLead) {
    double rtt = std::isfinite(rttSeconds) && rttSeconds > 0.0
                     ? rttSeconds
                     : 0.0;
    if (rtt > 2.0) {
        rtt = 2.0;
    }
    const double rttTicks = std::ceil(rtt * TICK_RATE);
    const double leadTicks = std::ceil(static_cast<double>(targetLead));
    // P0 is the next tick; lead is measured against serverTick + 1.
    // The handshake RTT can undershoot the first input trip. Reserve one
    // extra copy per three RTT ticks, capped at all four copies. A raised
    // target already supplies that margin.
    const uint32_t trip = static_cast<uint32_t>(rttTicks);
    const uint32_t reserve = trip >= 6 ? 4u : 2u + trip / 3u;
    const uint32_t lead = static_cast<uint32_t>(leadTicks);
    return serverTick + 1u + trip + (lead < reserve ? reserve : lead);
}

} // namespace sim
