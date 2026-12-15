#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#include "sim_math.h"
#include "sim_player.h"
#include "sim_types.h"

// Wire format v2, shared byte-for-byte by the server and the client.
constexpr uint32_t PROTOCOL_VERSION = 2;
constexpr uint8_t MAX_PLAYERS = 10;
constexpr uint8_t INPUT_REDUNDANCY = 4;
constexpr uint8_t KILL_FEED_SIZE = 8;

enum class PacketType : uint8_t {
    INPUT = 1,
    SNAPSHOT = 2,
    MAP_INFO = 3,
    JOIN_REQUEST = 4,
};

// A connect attempt carries PROTOCOL_VERSION in ENet's 32-bit connect data; a
// mismatch is answered with a disconnect carrying this code.
namespace DisconnectReason {
constexpr uint32_t NONE = 0;
constexpr uint32_t VERSION_MISMATCH = 1;
constexpr uint32_t SERVER_FULL = 2;
constexpr uint32_t SHUTDOWN = 3;
} // namespace DisconnectReason

// Wrap-aware "a is newer than b". Ticks are uint32_t and wrap after 776 days
// at 64 Hz, but the server restarts long before that; tick 0 is never used.
inline bool TickNewer(uint32_t a, uint32_t b) {
    const uint32_t delta = a - b;
    return delta != 0 && delta < 0x80000000u;
}

// cmds[0, count) are consecutive ticks, oldest first. One packet per client
// tick; a lost packet is covered by the next packet's redundancy.
struct InputPacket {
    uint8_t count;
    uint8_t pad[3];
    InputCmd cmds[INPUT_REDUNDANCY];
};
static_assert(sizeof(InputPacket) == 132,
              "InputPacket layout is a wire contract");

// Snapshot.matchState values; PLAYING == 0 so a zero-initialized snapshot is a
// safe default. Snapshot.matchTimeRemaining doubles as the COUNTDOWN clock.
namespace MatchState {
constexpr uint8_t PLAYING = 0;
constexpr uint8_t ENDED = 1;
constexpr uint8_t WAITING = 2;   // too few players: warm-up, clock frozen
constexpr uint8_t COUNTDOWN = 3; // enough players: pre-match freeze at spawn
} // namespace MatchState

// Snapshot.winningTeam values beyond PlayerTeam::RED/BLUE.
namespace MatchTeam {
constexpr uint8_t DRAW = 2;
constexpr uint8_t NONE = 0xFF; // undecided (while PLAYING)
} // namespace MatchTeam

// Snapshot.lastShotResult values.
namespace LastShotResult {
constexpr uint8_t MISS = 0;
constexpr uint8_t HIT_WALL = 1;
constexpr uint8_t HIT_PLAYER = 2;
constexpr uint8_t HIT_KILL = 3;
} // namespace LastShotResult

// One kill event in Snapshot.recentKills; the client replays the ring by seq.
struct KillFeedEntry {
    uint8_t killerId;
    uint8_t victimId;
    uint8_t killerTeam;
    uint8_t victimTeam;
};
static_assert(sizeof(KillFeedEntry) == 4, "KillFeedEntry must stay 4 bytes");

// Sent once on connect so the client can verify it loaded the map the server
// simulates (collision-section FNV-1a checksum).
struct MapInfo {
    char name[64];
    uint32_t checksum;
};
static_assert(sizeof(MapInfo) == 68, "MapInfo layout");

// yaw is wrapped to [-pi, pi), so interpolation must take the shortest arc.
struct RemotePlayerState {
    sim::Vec3 position, velocity;
    float yaw, pitch;
    uint32_t flags;
    uint8_t playerId, team, health, pad;
    uint16_t fireCounter, kills, deaths, pad2;
};
static_assert(sizeof(RemotePlayerState) == 48,
              "RemotePlayerState layout is a wire contract");

// 16-bit wire yaw for Snapshot.localSpawnYawQ: one full turn over the range.
inline uint16_t QuantizeYaw16(float yaw) {
    constexpr double kTwoPi = 6.28318530717958647692;
    double wrapped = std::fmod(static_cast<double>(yaw), kTwoPi);
    if (wrapped < 0.0) {
        wrapped += kTwoPi;
    }
    return static_cast<uint16_t>(
        std::lround(wrapped / kTwoPi * 65536.0) & 0xFFFF);
}

inline float DequantizeYaw16(uint16_t q) {
    constexpr double kTwoPi = 6.28318530717958647692;
    return static_cast<float>(static_cast<double>(q) * kTwoPi / 65536.0);
}

struct Snapshot {
    uint32_t serverTick;
    // Signed smoothed lead of the newest command in a received packet minus the
    // next tick, clamped to +-64.
    float inputLead;
    // Seconds left in the match; reused as the COUNTDOWN clock.
    float matchTimeRemaining;
    uint32_t latestKillSeq;
    // Cumulative and wrapping: an increase is (uint16_t)(new - old) in
    // 1..32767, anything else is not an increase.
    uint16_t underruns, redScore, blueScore, localKills, localDeaths;
    uint8_t localPlayerId, localTeam, matchState, winningTeam, remoteCount,
        hitByPlayerId, // 0xFF when nobody hit the recipient this tick
        lastShotResult, lastShotSeqMod;
    // Spawn yaw of the recipient's current life; survives a lost respawn
    // snapshot.
    uint16_t localSpawnYawQ;
    KillFeedEntry recentKills[KILL_FEED_SIZE];
    // The recipient's own state after serverTick; reconcile against it.
    sim::PlayerSimState local;
    RemotePlayerState remotes[MAX_PLAYERS - 1];
};
static_assert(sizeof(Snapshot) == 572, "Snapshot layout is a wire contract");
static_assert(offsetof(Snapshot, localSpawnYawQ) == 34,
              "localSpawnYawQ must occupy the old padding bytes");
static_assert(1u + sizeof(Snapshot) <= 1024u,
              "Snapshot must fit one packet with its type byte");
