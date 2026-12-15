#include <cmath>
#include <cstddef>
#include <cstdint>

#include "../test_util.h"
#include "protocol.h"

namespace {

constexpr double kTestTwoPi = 6.28318530717958647692;

double WrapYawForTest(double yaw) {
    double wrapped = std::fmod(yaw, kTestTwoPi);
    if (wrapped < 0.0) {
        wrapped += kTestTwoPi;
    }
    return wrapped;
}

void CheckYawRoundTrip(float yaw) {
    const double expected = WrapYawForTest(static_cast<double>(yaw));
    const double got =
        static_cast<double>(DequantizeYaw16(QuantizeYaw16(yaw)));
    CHECK(got >= 0.0);
    CHECK(got < kTestTwoPi);
    double error = std::fabs(got - expected);
    if (error > kTestTwoPi * 0.5) {
        error = kTestTwoPi - error;
    }
    CHECK(error <= kTestTwoPi / 65536.0 + 1e-12);
}

} // namespace

TEST(wire_sizes) {
    CHECK_EQ(PROTOCOL_VERSION, 2u);
    CHECK_EQ(MAX_PLAYERS, 10);
    CHECK_EQ(INPUT_REDUNDANCY, 4);
    CHECK_EQ(KILL_FEED_SIZE, 8);

    CHECK_EQ(sizeof(InputPacket), 132u);
    CHECK_EQ(sizeof(RemotePlayerState), 48u);
    CHECK_EQ(sizeof(Snapshot), 572u);
    CHECK_EQ(sizeof(MapInfo), 68u);
    CHECK_EQ(sizeof(KillFeedEntry), 4u);
    CHECK(1u + sizeof(Snapshot) <= 1024u);

    // The field order is a wire contract; matching sizes alone would not catch
    // a swap between fields of the same width.
    CHECK_EQ(offsetof(InputPacket, count), 0u);
    CHECK_EQ(offsetof(InputPacket, cmds), 4u);
    CHECK_EQ(offsetof(RemotePlayerState, position), 0u);
    CHECK_EQ(offsetof(RemotePlayerState, velocity), 12u);
    CHECK_EQ(offsetof(RemotePlayerState, yaw), 24u);
    CHECK_EQ(offsetof(RemotePlayerState, pitch), 28u);
    CHECK_EQ(offsetof(RemotePlayerState, flags), 32u);
    CHECK_EQ(offsetof(RemotePlayerState, playerId), 36u);
    CHECK_EQ(offsetof(RemotePlayerState, team), 37u);
    CHECK_EQ(offsetof(RemotePlayerState, health), 38u);
    CHECK_EQ(offsetof(RemotePlayerState, fireCounter), 40u);
    CHECK_EQ(offsetof(RemotePlayerState, kills), 42u);
    CHECK_EQ(offsetof(RemotePlayerState, deaths), 44u);
    CHECK_EQ(offsetof(Snapshot, serverTick), 0u);
    CHECK_EQ(offsetof(Snapshot, inputLead), 4u);
    CHECK_EQ(offsetof(Snapshot, matchTimeRemaining), 8u);
    CHECK_EQ(offsetof(Snapshot, latestKillSeq), 12u);
    CHECK_EQ(offsetof(Snapshot, underruns), 16u);
    CHECK_EQ(offsetof(Snapshot, redScore), 18u);
    CHECK_EQ(offsetof(Snapshot, blueScore), 20u);
    CHECK_EQ(offsetof(Snapshot, localKills), 22u);
    CHECK_EQ(offsetof(Snapshot, localDeaths), 24u);
    CHECK_EQ(offsetof(Snapshot, localPlayerId), 26u);
    CHECK_EQ(offsetof(Snapshot, localTeam), 27u);
    CHECK_EQ(offsetof(Snapshot, matchState), 28u);
    CHECK_EQ(offsetof(Snapshot, winningTeam), 29u);
    CHECK_EQ(offsetof(Snapshot, remoteCount), 30u);
    CHECK_EQ(offsetof(Snapshot, hitByPlayerId), 31u);
    CHECK_EQ(offsetof(Snapshot, lastShotResult), 32u);
    CHECK_EQ(offsetof(Snapshot, lastShotSeqMod), 33u);
    CHECK_EQ(offsetof(Snapshot, localSpawnYawQ), 34u);
    CHECK_EQ(offsetof(Snapshot, recentKills), 36u);
    CHECK_EQ(offsetof(Snapshot, local), 68u);
    CHECK_EQ(offsetof(Snapshot, remotes), 140u);
    CHECK_EQ(offsetof(MapInfo, checksum), 64u);

    CHECK_EQ(static_cast<int>(PacketType::INPUT), 1);
    CHECK_EQ(static_cast<int>(PacketType::SNAPSHOT), 2);
    CHECK_EQ(static_cast<int>(PacketType::MAP_INFO), 3);
    CHECK_EQ(static_cast<int>(PacketType::JOIN_REQUEST), 4);

    CHECK_EQ(static_cast<int>(DisconnectReason::NONE), 0);
    CHECK_EQ(static_cast<int>(DisconnectReason::VERSION_MISMATCH), 1);
    CHECK_EQ(static_cast<int>(DisconnectReason::SERVER_FULL), 2);
    CHECK_EQ(static_cast<int>(DisconnectReason::SHUTDOWN), 3);

    CHECK_EQ(static_cast<int>(MatchState::PLAYING), 0);
    CHECK_EQ(static_cast<int>(MatchState::ENDED), 1);
    CHECK_EQ(static_cast<int>(MatchState::WAITING), 2);
    CHECK_EQ(static_cast<int>(MatchState::COUNTDOWN), 3);
    CHECK_EQ(static_cast<int>(MatchTeam::DRAW), 2);
    CHECK_EQ(static_cast<int>(MatchTeam::NONE), 0xFF);
    CHECK_EQ(static_cast<int>(LastShotResult::MISS), 0);
    CHECK_EQ(static_cast<int>(LastShotResult::HIT_WALL), 1);
    CHECK_EQ(static_cast<int>(LastShotResult::HIT_PLAYER), 2);
    CHECK_EQ(static_cast<int>(LastShotResult::HIT_KILL), 3);
}

TEST(tick_newer_wraps) {
    CHECK(TickNewer(5, 3));
    CHECK(TickNewer(0, 0xFFFFFFFFu));
    CHECK(!TickNewer(3, 5));
    CHECK(!TickNewer(3, 3));
    CHECK(TickNewer(1, 0));
    CHECK(!TickNewer(0, 1));

    // Half-range boundary: the two ticks are equidistant and neither is newer.
    CHECK(TickNewer(0x7FFFFFFFu, 0));
    CHECK(!TickNewer(0x80000000u, 0));
    CHECK(!TickNewer(0, 0x80000000u));
}

TEST(yaw16_round_trip) {
    CheckYawRoundTrip(0.0f);
    CheckYawRoundTrip(sim::PI * 0.5f);
    CheckYawRoundTrip(sim::PI);
    CheckYawRoundTrip(-sim::PI * 0.5f); // wraps to 3pi/2
    CheckYawRoundTrip(2.0f * sim::PI);
    CheckYawRoundTrip(-1e-6f);
    CheckYawRoundTrip(sim::TWO_PI - 1e-5f); // just below one full turn
    // 2pi wraps to zero, not to 65536.
    CHECK_EQ(QuantizeYaw16(2.0f * sim::PI), 0u);
}

TEST(yaw16_dequantizes_inside_turn) {
    for (uint32_t q = 0; q <= 0xFFFFu; ++q) {
        const float yaw = DequantizeYaw16(static_cast<uint16_t>(q));
        CHECK(yaw >= 0.0f);
        CHECK(yaw < sim::TWO_PI);
    }
}
