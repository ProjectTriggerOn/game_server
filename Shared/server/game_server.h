#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "../map_io.h"
#include "../sim_collision.h"
#include "../sim_config.h"
#include "../sim_player.h"
#include "../sim_types.h"
#include "input_buffer.h"
#include "lag_history.h"
#include "server_transport.h"

enum class LogLevel : uint8_t { INFO, WARN };

using LogFn = void (*)(LogLevel level, const char* line);

// The shared server has no output of its own; the host installs a sink.
void SetLogSink(LogFn sink);

struct PlayerSlot {
    bool joined = false;
    uint8_t team = PlayerTeam::RED;
    sim::PlayerSimState state{};
    // The current life's spawn yaw; every snapshot broadcasts it.
    float spawnYaw = 0.0f;
    InputBuffer input;
    LagHistory history;
    uint16_t kills = 0;
    uint16_t deaths = 0;
    uint32_t respawnTicksLeft = 0;
    uint32_t joinedTick = 0;
    uint8_t lastShotResult = LastShotResult::MISS;
    uint8_t lastShotSeqMod = 0;
    uint8_t hitBy = 0xFF;
    bool staleLogged = false;
};

class GameServer {
public:
    void Initialize(IServerTransport* transport, const mapio::MapData& map,
                    uint32_t rngSeed = 1,
                    size_t minPlayers = MatchConfig::MIN_PLAYERS);
    void RunTick();

    uint32_t CurrentTick() const { return tick_; }
    size_t PlayerCount() const;
    uint8_t MatchStateValue() const { return matchState_; }
    const PlayerSlot* Slot(uint8_t id) const;
    PlayerSlot* MutableSlot(uint8_t id);

    bool lagCompLog = false;

private:
    struct SpawnPoint {
        sim::Vec3 position;
        float yaw;
    };

    void HandleConnected(uint8_t id);
    void HandleJoin(uint8_t id);
    void HandleDisconnect(uint8_t id);

    uint8_t AssignTeam() const;
    SpawnPoint GetSpawnPoint(uint8_t team);
    float RandomUnit();

    void UpdateMatchFlow();
    void ResetMatch();
    void BroadcastSnapshots();
    bool IsMatchLive() const { return matchState_ == MatchState::PLAYING; }

    IServerTransport* transport_ = nullptr;
    std::array<PlayerSlot, MAX_PLAYERS> slots_{};
    std::vector<sim::Collider> colliders_;
    std::vector<mapio::MapSpawn> spawns_;
    MapInfo mapInfo_{};
    std::mt19937 rng_{1};
    size_t minPlayers_ = MatchConfig::MIN_PLAYERS;

    uint32_t tick_ = 0;
    uint8_t matchState_ = MatchState::WAITING;
    uint16_t redScore_ = 0;
    uint16_t blueScore_ = 0;
    uint8_t winningTeam_ = MatchTeam::NONE;
    float matchTimeRemaining_ = MatchConfig::MATCH_DURATION;
    float countdownRemaining_ = 0.0f;
    uint32_t killSeq_ = 0;
    KillFeedEntry recentKills_[KILL_FEED_SIZE]{};
};
