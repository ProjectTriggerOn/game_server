#pragma once

#include <chrono>
#include <cstdint>

// Fixed-step schedule on a monotonic clock. A hitch is not allowed to become a
// burst: past MAX_CATCHUP the schedule re-anchors at the resume instant.
class TickClock {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr int MAX_CATCHUP = 4;
    static constexpr std::chrono::nanoseconds PERIOD{15'625'000};

    explicit TickClock(Clock::time_point start) : next_(start + PERIOD) {}

    int TicksDue(Clock::time_point now) {
        if (now < next_) {
            return 0;
        }
        const int64_t overdue =
            std::chrono::duration_cast<std::chrono::nanoseconds>(now - next_)
                .count();
        const int64_t due = overdue / PERIOD.count() + 1;
        if (due > static_cast<int64_t>(MAX_CATCHUP)) {
            next_ = now + PERIOD;
            return MAX_CATCHUP;
        }
        next_ += PERIOD * due;
        return static_cast<int>(due);
    }

    int MillisUntilNext(Clock::time_point now) const {
        if (now >= next_) {
            return 0;
        }
        return static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(next_ - now)
                .count());
    }

private:
    Clock::time_point next_;
};
