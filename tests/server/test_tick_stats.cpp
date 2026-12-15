#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

#include "../test_util.h"
#include "tick_stats.h"

namespace {

constexpr std::uint64_t kMs = 1'000'000;

} // namespace

TEST(nearest_rank_uses_integer_arithmetic) {
    CHECK_EQ(NearestRank(0, 50), 0u);
    CHECK_EQ(NearestRank(1, 0), 1u);
    CHECK_EQ(NearestRank(1, 50), 1u);
    CHECK_EQ(NearestRank(1, 99), 1u);
    CHECK_EQ(NearestRank(1, 100), 1u);
    CHECK_EQ(NearestRank(100, 7), 7u);
    CHECK_EQ(NearestRank(100, 99), 99u);
    CHECK_EQ(NearestRank(100, 100), 100u);
    CHECK_EQ(NearestRank(100, 150), 100u);  // clamped to 100

    const std::uint64_t max = std::numeric_limits<std::uint64_t>::max();
    CHECK_EQ(NearestRank(max, 100), max);
    // ceil(0.50 * max) and ceil(0.99 * max), derived by hand in uint64.
    CHECK_EQ(NearestRank(max, 50), 9223372036854775808ULL);
    CHECK_EQ(NearestRank(max, 99), 18262276632972456099ULL);
}

TEST(tick_window_exact_nanoseconds_at_display_boundary) {
    // 15 900 ns is 0.0159 ms: both values must render as 0.02 at %.2f. A
    // 1 us-floored histogram would answer 0.015 for p99 and print 0.01.
    TickWindow window;
    for (std::size_t i = 0; i < TickWindow::CAPACITY; ++i) {
        window.Add(15'900);
    }
    CHECK_EQ(window.Count(), TickWindow::CAPACITY);
    CHECK_NEAR(window.PercentileMs(99), 0.0159, 1e-12);
    CHECK_NEAR(window.MaxMs(), 0.0159, 1e-12);
    CHECK(FormatMs2(window.PercentileMs(99)) == "0.02");
    CHECK(FormatMs2(window.MaxMs()) == "0.02");
}

TEST(tick_stats_empty) {
    TickStats stats;
    CHECK_EQ(stats.Count(), 0u);
    CHECK_NEAR(stats.PercentileMs(50), 0.0, 1e-9);
    CHECK_NEAR(stats.PercentileMs(99), 0.0, 1e-9);
    CHECK_NEAR(stats.MaxMs(), 0.0, 1e-9);
}

TEST(tick_stats_single_sample) {
    TickStats stats;
    stats.Add(1'234'567);
    CHECK_EQ(stats.Count(), 1u);
    CHECK_NEAR(stats.PercentileMs(50), 1.234, 1e-9);  // 1 us bucket floor
    CHECK_NEAR(stats.PercentileMs(99), 1.234, 1e-9);
    CHECK_NEAR(stats.MaxMs(), 1.234567, 1e-9);
}

TEST(tick_stats_nearest_rank) {
    // Keep every sample inside the 50 ms in-range buckets so rank selection,
    // not the overflow rule, decides each answer.
    TickStats stats;
    for (std::uint64_t ms = 1; ms <= 40; ++ms) {
        stats.Add(ms * kMs);
    }
    CHECK_EQ(stats.Count(), 40u);
    CHECK_NEAR(stats.PercentileMs(0), 1.0, 1e-9);
    CHECK_NEAR(stats.PercentileMs(50), 20.0, 1e-9);
    CHECK_NEAR(stats.PercentileMs(99), 40.0, 1e-9);
    CHECK_NEAR(stats.PercentileMs(100), 40.0, 1e-9);
    CHECK_NEAR(stats.MaxMs(), 40.0, 1e-9);
}

TEST(tick_stats_p99_ignores_a_single_outlier) {
    TickStats stats;
    for (int i = 0; i < 99; ++i) {
        stats.Add(2 * kMs);
    }
    stats.Add(500 * kMs);
    CHECK_NEAR(stats.PercentileMs(99), 2.0, 1e-9);
    CHECK_NEAR(stats.MaxMs(), 500.0, 1e-9);
}

TEST(tick_stats_bucket_edges_floor_to_microseconds) {
    TickStats below;
    below.Add(999);
    CHECK_NEAR(below.PercentileMs(99), 0.000, 1e-9);
    TickStats exact;
    exact.Add(1000);
    CHECK_NEAR(exact.PercentileMs(99), 0.001, 1e-9);
    TickStats above;
    above.Add(1001);
    CHECK_NEAR(above.PercentileMs(99), 0.001, 1e-9);
}

TEST(tick_stats_late_distribution_moves_p99) {
    TickStats stats;
    for (int i = 0; i < 10000; ++i) {
        stats.Add(1 * kMs);
    }
    for (int i = 0; i < 10000; ++i) {
        stats.Add(10 * kMs);
    }
    CHECK_EQ(stats.Count(), 20000u);
    CHECK_NEAR(stats.PercentileMs(50), 1.0, 1e-9);
    CHECK_NEAR(stats.PercentileMs(99), 10.0, 1e-9);
    CHECK_NEAR(stats.MaxMs(), 10.0, 1e-9);
}

TEST(tick_stats_overflow_answers_with_exact_max) {
    TickStats stats;
    for (int i = 0; i < 98; ++i) {
        stats.Add(1 * kMs);
    }
    stats.Add(60 * kMs);
    stats.Add(70 * kMs);
    CHECK_NEAR(stats.PercentileMs(50), 1.0, 1e-9);
    // The p99 rank lands past every in-range bucket: report the exact max,
    // which a coarse bucket answer could not show.
    CHECK_NEAR(stats.PercentileMs(99), 70.0, 1e-9);
    CHECK_NEAR(stats.MaxMs(), 70.0, 1e-9);
}

TEST(tick_stats_reset_clears_the_window) {
    TickStats stats;
    stats.Add(3 * kMs);
    stats.Reset();
    CHECK_EQ(stats.Count(), 0u);
    CHECK_NEAR(stats.MaxMs(), 0.0, 1e-9);
    CHECK_NEAR(stats.PercentileMs(99), 0.0, 1e-9);
    stats.Add(7 * kMs);
    CHECK_EQ(stats.Count(), 1u);
    CHECK_NEAR(stats.PercentileMs(99), 7.0, 1e-9);
}
