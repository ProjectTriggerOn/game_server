#pragma once

#include <cmath>
#include <cstdint>

#include "protocol.h"
#include "sim_config.h"

namespace sim {

// Client-side remote-interpolation timeline. The offset between local time and
// server tick time is filtered from snapshot arrivals; a separate render tick
// follows the estimated server time minus DelayTicks with bounded slew.
class InterpClock {
public:
    void Reset() { *this = InterpClock(); }

    void OnSnapshot(uint32_t serverTick, double localTime);

    bool HasData() const { return hasSnapshot_; }

    double DelayTicks() const;

    // False until the first snapshot. outTick is both the render time and the
    // reported view time, so the two can never disagree; it is capped 100 ms
    // past the newest snapshot and never below tick 1.
    bool Advance(double localTime, uint32_t newestTick, double& outTick);

private:
    static constexpr double EMA_ALPHA = 0.05;
    static constexpr double MAX_SLEW = 0.05;
    static constexpr double SNAP_TICKS = 4.0;
    static constexpr double MAX_EXTRAPOLATION_TICKS = 6.4;

    bool hasSnapshot_ = false;
    uint32_t serverTick_ = 0;
    double offset_ = 0.0;
    double jitter_ = 0.0;
    bool hasRender_ = false;
    double renderTick_ = 0.0;
    double lastLocalTime_ = 0.0;
};

inline void InterpClock::OnSnapshot(uint32_t serverTick, double localTime) {
    if (hasSnapshot_ && !TickNewer(serverTick, serverTick_)) {
        return;
    }
    const double sample =
        localTime - static_cast<double>(serverTick) / TICK_RATE;
    if (hasSnapshot_) {
        const double deviation = std::fabs(sample - offset_);
        offset_ += EMA_ALPHA * (sample - offset_);
        jitter_ += EMA_ALPHA * (deviation - jitter_);
    } else {
        offset_ = sample;
        jitter_ = 0.0;
    }
    hasSnapshot_ = true;
    serverTick_ = serverTick;
}

inline double InterpClock::DelayTicks() const {
    double delay = 2.0 + 2.0 * jitter_ * TICK_RATE;
    if (delay < 2.0) {
        delay = 2.0;
    }
    if (delay > 6.0) {
        delay = 6.0;
    }
    return delay;
}

inline bool InterpClock::Advance(double localTime, uint32_t newestTick,
                                 double& outTick) {
    if (!hasSnapshot_) {
        return false;
    }
    const double target = (localTime - offset_) * TICK_RATE - DelayTicks();
    if (!hasRender_) {
        renderTick_ = target;
        hasRender_ = true;
    } else {
        double frameTime = localTime - lastLocalTime_;
        if (frameTime < 0.0) {
            frameTime = 0.0;
        }
        // Advance at the nominal rate before measuring: a long frame is not an
        // error, and the steady state is exactly target, not one frame ahead.
        const double nominal = renderTick_ + TICK_RATE * frameTime;
        const double error = target - nominal;
        if (std::fabs(error) > SNAP_TICKS) {
            renderTick_ = target;
        } else {
            double rate = 1.0 + MAX_SLEW * error;
            if (rate < 1.0 - MAX_SLEW) {
                rate = 1.0 - MAX_SLEW;
            }
            if (rate > 1.0 + MAX_SLEW) {
                rate = 1.0 + MAX_SLEW;
            }
            renderTick_ = nominal + TICK_RATE * (rate - 1.0) * frameTime;
        }
    }
    lastLocalTime_ = localTime;

    double tick = renderTick_;
    const double cap =
        static_cast<double>(newestTick) + MAX_EXTRAPOLATION_TICKS;
    if (tick > cap) {
        tick = cap;
    }
    if (tick < 1.0) {
        tick = 1.0;
    }
    outTick = tick;
    return true;
}

} // namespace sim
