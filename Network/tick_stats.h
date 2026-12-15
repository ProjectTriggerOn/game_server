#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

// Nearest rank for an integer percentage, all in uint64:
// max(1, (n / 100) * p + ((n % 100) * p + 99) / 100), with p clamped to 0..100.
// n == 0 has no rank and returns 0.
inline std::uint64_t NearestRank(std::uint64_t n, std::uint32_t percentile) {
    if (n == 0) {
        return 0;
    }
    if (percentile > 100) {
        percentile = 100;
    }
    const std::uint64_t p = percentile;
    const std::uint64_t rank = (n / 100) * p + ((n % 100) * p + 99) / 100;
    return rank < 1 ? 1 : rank;
}

// The status line's %.2f rendering, kept here so the display rounding boundary
// is unit-tested rather than trusted.
inline std::string FormatMs2(double milliseconds) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", milliseconds);
    return std::string(buffer);
}

// Run-wide RunTick durations in fixed 1 us buckets. Buckets cover [0, 50 ms);
// anything slower lands in the overflow bucket, and a percentile whose rank
// falls there answers with the exact max instead of a lower bound.
class TickStats {
public:
    static constexpr std::uint64_t BUCKET_NANOS = 1000;
    static constexpr std::size_t BUCKET_COUNT = 50000;  // 50 ms / 1 us

    void Add(std::uint64_t nanos) {
        ++count_;
        if (nanos > maxNanos_) {
            maxNanos_ = nanos;
        }
        const std::uint64_t index = nanos / BUCKET_NANOS;
        if (index < BUCKET_COUNT) {
            ++buckets_[index];
        } else {
            ++overflow_;
        }
    }

    void Reset() {
        for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
            buckets_[i] = 0;
        }
        overflow_ = 0;
        count_ = 0;
        maxNanos_ = 0;
    }

    std::size_t Count() const { return static_cast<std::size_t>(count_); }

    double MaxMs() const { return static_cast<double>(maxNanos_) / 1.0e6; }

    // The bucket's lower bound is exact at the printed millisecond precision.
    double PercentileMs(std::uint32_t percentile) const {
        if (count_ == 0) {
            return 0.0;
        }
        const std::uint64_t rank = NearestRank(count_, percentile);
        std::uint64_t cumulative = 0;
        for (std::size_t i = 0; i < BUCKET_COUNT; ++i) {
            cumulative += buckets_[i];
            if (cumulative >= rank) {
                return static_cast<double>(i * BUCKET_NANOS) / 1.0e6;
            }
        }
        return MaxMs();
    }

private:
    std::uint64_t buckets_[BUCKET_COUNT] = {};
    std::uint64_t overflow_ = 0;
    std::uint64_t count_ = 0;
    std::uint64_t maxNanos_ = 0;
};

// The 64-tick console window keeps exact nanoseconds; only the run-wide stats
// are bucketed.
class TickWindow {
public:
    static constexpr std::size_t CAPACITY = 64;

    void Add(std::uint64_t nanos) {
        samples_[next_] = nanos;
        next_ = (next_ + 1) % CAPACITY;
        if (count_ < CAPACITY) {
            ++count_;
        }
        if (nanos > maxNanos_) {
            maxNanos_ = nanos;
        }
    }

    void Reset() {
        count_ = 0;
        next_ = 0;
        maxNanos_ = 0;
    }

    std::size_t Count() const { return count_; }

    double MaxMs() const { return static_cast<double>(maxNanos_) / 1.0e6; }

    double PercentileMs(std::uint32_t percentile) const {
        if (count_ == 0) {
            return 0.0;
        }
        std::array<std::uint64_t, CAPACITY> sorted = samples_;
        std::sort(sorted.begin(),
                  sorted.begin() + static_cast<std::ptrdiff_t>(count_));
        const std::size_t rank =
            static_cast<std::size_t>(NearestRank(count_, percentile));
        return static_cast<double>(sorted[rank - 1]) / 1.0e6;
    }

private:
    std::array<std::uint64_t, CAPACITY> samples_ = {};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
    std::uint64_t maxNanos_ = 0;
};
