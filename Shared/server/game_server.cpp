#include "game_server.h"

#include <cfloat>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "../sim_raycast.h"

namespace {

LogFn gLogSink = nullptr;

void LogLine(LogLevel level, const char* format, ...) {
    if (gLogSink == nullptr) {
        return;
    }
    char line[256];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    gLogSink(level, line);
}

} // namespace

void SetLogSink(LogFn sink) { gLogSink = sink; }

void GameServer::Initialize(IServerTransport* transport,
                            const mapio::MapData& map, uint32_t rngSeed,
                            size_t minPlayers) {
    transport_ = transport;
    colliders_ = sim::CollidersFromMap(map);
    spawns_.assign(map.spawns.begin(), map.spawns.end());
    std::memcpy(mapInfo_.name, map.name, sizeof(mapInfo_.name));
    mapInfo_.name[sizeof(mapInfo_.name) - 1] = 0;
    mapInfo_.checksum = mapio::CollisionChecksum(map);
    rng_.seed(rngSeed);
    minPlayers_ = minPlayers;

    tick_ = 0;
    matchState_ = MatchState::WAITING;
    redScore_ = 0;
    blueScore_ = 0;
    winningTeam_ = MatchTeam::NONE;
    matchTimeRemaining_ = MatchConfig::MATCH_DURATION;
    countdownRemaining_ = 0.0f;
    killSeq_ = 0;
    for (KillFeedEntry& entry : recentKills_) {
        entry = KillFeedEntry{};
    }
    for (PlayerSlot& slot : slots_) {
        slot = PlayerSlot{};
    }

    LogLine(LogLevel::INFO, "Loaded map '%s': %u colliders, %u spawns, checksum=%08x",
            mapInfo_.name, static_cast<unsigned>(colliders_.size()),
            static_cast<unsigned>(spawns_.size()), mapInfo_.checksum);
}

size_t GameServer::PlayerCount() const {
    size_t count = 0;
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        if (slots_[id].joined) {
            ++count;
        }
    }
    return count;
}

const PlayerSlot* GameServer::Slot(uint8_t id) const {
    return id < MAX_PLAYERS ? &slots_[id] : nullptr;
}

PlayerSlot* GameServer::MutableSlot(uint8_t id) {
    return id < MAX_PLAYERS ? &slots_[id] : nullptr;
}

void GameServer::RunTick() {
    if (transport_ == nullptr) {
        return;
    }
    const uint32_t currentTick = ++tick_;

    // 1. Drain the ordered queue. Slots mutate as events arrive, so a command
    // queued before a join or after a disconnect is judged against a slot that
    // may no longer be the peer that sent it.
    TransportItem item{};
    while (transport_->Pop(item)) {
        if (item.isEvent) {
            if (item.event.playerId >= MAX_PLAYERS) {
                continue;
            }
            switch (item.event.type) {
            case PlayerEventType::CONNECTED:
                HandleConnected(item.event.playerId);
                break;
            case PlayerEventType::JOINED:
                HandleJoin(item.event.playerId);
                break;
            case PlayerEventType::DISCONNECTED:
                HandleDisconnect(item.event.playerId);
                break;
            }
        } else if (item.input.playerId < MAX_PLAYERS) {
            PlayerSlot& slot = slots_[item.input.playerId];
            if (slot.joined) {
                slot.input.AddPacket(item.input.packet, currentTick);
            }
        }
    }

    // 2. Freeze the tick-start pose: every shot below resolves against it.
    struct StartState {
        sim::Vec3 position;
        bool alive;
    };
    std::array<StartState, MAX_PLAYERS> start{};
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        if (!slots_[id].joined) {
            continue;
        }
        start[id].position = slots_[id].state.position;
        start[id].alive =
            (slots_[id].state.flags & NetStateFlags::IS_DEAD) == 0;
    }

    // 3. Step every joined slot; every shot fires from its post-step eye.
    struct PendingShot {
        uint8_t shooter;
        sim::ShotRay ray;
        uint32_t viewTick;
        float viewFrac;
        uint8_t target;
        float distance;
    };
    std::array<PendingShot, MAX_PLAYERS> shots{};
    size_t shotCount = 0;
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        PlayerSlot& slot = slots_[id];
        if (!slot.joined) {
            continue;
        }
        const InputBuffer::Taken taken =
            slot.input.Take(currentTick, slot.state.yaw, slot.state.pitch);
        if (taken.stale) {
            if (!slot.staleLogged) {
                LogLine(LogLevel::WARN, "Player %u: no input for over %u ticks, holding them "
                        "still",
                        static_cast<unsigned>(id),
                        static_cast<unsigned>(LagCompConfig::STALE_INPUT_TICKS));
                slot.staleLogged = true;
            }
        } else {
            slot.staleLogged = false;
        }
        const sim::StepEvents events =
            sim::StepPlayer(slot.state, taken.cmd, slot.team, colliders_);
        if (!events.fired) {
            continue;
        }
        PendingShot& shot = shots[shotCount];
        shot.shooter = id;
        shot.ray = sim::ComputeShotRay(slot.state, slot.team);
        shot.viewTick = taken.cmd.viewTick;
        shot.viewFrac = taken.cmd.viewFrac;
        ClampViewTick(shot.viewTick, shot.viewFrac, currentTick);
        ++shotCount;
    }

    // 4a. Resolve every ray against the immutable tick-start data.
    for (size_t i = 0; i < shotCount; ++i) {
        PendingShot& shot = shots[i];
        float closest = FLT_MAX;
        uint8_t hitId = 0xFF;
        for (uint8_t target = 0; target < MAX_PLAYERS; ++target) {
            const PlayerSlot& victim = slots_[target];
            if (!victim.joined || target == shot.shooter) {
                continue;
            }
            if (victim.team == slots_[shot.shooter].team) {
                continue;
            }
            if (!start[target].alive || !victim.history.WasAlive(shot.viewTick)) {
                continue;
            }
            // A slot reused by a new peer has no past: a view from before the
            // new joinedTick must not hit the new life.
            if (shot.viewTick != 0 && victim.joinedTick > shot.viewTick) {
                continue;
            }
            const sim::Vec3 pose =
                victim.history.Rewound(shot.viewTick, shot.viewFrac, currentTick,
                                       start[target].position);
            float distance = 0.0f;
            if (sim::RayCapsule(shot.ray.origin, shot.ray.dir, pose,
                                PhysicsConfig::PLAYER_HEIGHT,
                                PhysicsConfig::CAPSULE_RADIUS, distance) &&
                distance < closest) {
                closest = distance;
                hitId = target;
            }
        }
        const float worldDistance = sim::RaycastWorld(
            colliders_, shot.ray.origin, shot.ray.dir);
        shot.target =
            (hitId != 0xFF && closest < worldDistance) ? hitId : 0xFF;
        shot.distance = closest;
    }

    // 4b. Reset the per-tick feedback before damage writes it.
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        if (slots_[id].joined) {
            slots_[id].hitBy = 0xFF;
        }
    }
    for (size_t i = 0; i < shotCount; ++i) {
        slots_[shots[i].shooter].lastShotResult = LastShotResult::MISS;
    }

    // 4c. Apply damage in slot order. Shooters already fired, so a same-tick
    // trade kills both.
    for (size_t i = 0; i < shotCount; ++i) {
        const PendingShot& shot = shots[i];
        PlayerSlot& shooter = slots_[shot.shooter];
        const uint8_t damage = shooter.team == PlayerTeam::RED
                                   ? WeaponConfig::RED_DAMAGE
                                   : WeaponConfig::BLUE_DAMAGE;
        if (shot.target != 0xFF) {
            PlayerSlot& victim = slots_[shot.target];
            victim.hitBy = shot.shooter;
            if ((victim.state.flags & NetStateFlags::IS_DEAD) != 0) {
                // Killed earlier in this resolution: the body still takes the
                // hit marker, but no further damage.
                shooter.lastShotResult = LastShotResult::HIT_PLAYER;
            } else if (victim.state.health > damage) {
                victim.state.health =
                    static_cast<uint8_t>(victim.state.health - damage);
                shooter.lastShotResult = LastShotResult::HIT_PLAYER;
            } else {
                victim.state.health = 0;
                victim.state.flags |= NetStateFlags::IS_DEAD;
                victim.state.velocity = {0.0f, 0.0f, 0.0f};
                victim.respawnTicksLeft = MatchConfig::RESPAWN_TICKS;
                ++shooter.kills;
                ++victim.deaths;
                if (IsMatchLive()) {
                    if (shooter.team == PlayerTeam::RED) {
                        ++redScore_;
                    } else {
                        ++blueScore_;
                    }
                }
                KillFeedEntry& entry =
                    recentKills_[killSeq_ % KILL_FEED_SIZE];
                entry.killerId = shot.shooter;
                entry.victimId = shot.target;
                entry.killerTeam = shooter.team;
                entry.victimTeam = victim.team;
                ++killSeq_;
                shooter.lastShotResult = LastShotResult::HIT_KILL;
                LogLine(LogLevel::INFO, "Player %u killed Player %u",
                        static_cast<unsigned>(shot.shooter),
                        static_cast<unsigned>(shot.target));
            }
        }
        shooter.lastShotSeqMod =
            static_cast<uint8_t>(shooter.state.fireCounter & 0xFFu);
        if (lagCompLog && shot.viewTick != 0) {
            const float rewindTicks =
                static_cast<float>(currentTick - shot.viewTick) - shot.viewFrac;
            LogLine(LogLevel::INFO, "[LAGCOMP] shooter=%u view=%u+%.2f rewind=%.1ft (%.0fms) "
                    "hit=%s id=%u dist=%.2f",
                    static_cast<unsigned>(shot.shooter),
                    static_cast<unsigned>(shot.viewTick),
                    static_cast<double>(shot.viewFrac),
                    static_cast<double>(rewindTicks),
                    static_cast<double>(rewindTicks) *
                        static_cast<double>(sim::TICK_DT) * 1000.0,
                    shot.target != 0xFF ? "yes" : "no",
                    static_cast<unsigned>(shot.target),
                    static_cast<double>(shot.target != 0xFF ? shot.distance
                                                            : 0.0f));
        }
    }

    // 5. Respawn countdown only for slots that were dead at tick start, and only
    // while the match is live: a body stays down through the result screen and
    // the next countdown, as in v1. A kill at T comes back at T + RESPAWN_TICKS.
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        PlayerSlot& slot = slots_[id];
        if (!slot.joined || start[id].alive || !IsMatchLive()) {
            continue;
        }
        if (slot.respawnTicksLeft > 0) {
            --slot.respawnTicksLeft;
        }
        if (slot.respawnTicksLeft == 0) {
            const SpawnPoint spawn = GetSpawnPoint(slot.team);
            sim::Respawn(slot.state, spawn.position, spawn.yaw);
            slot.spawnYaw = spawn.yaw;
            LogLine(LogLevel::INFO, "Player %u respawned", static_cast<unsigned>(id));
        }
    }

    // 6. Match flow publishes the phase the snapshot and the freeze flag read.
    UpdateMatchFlow();

    // 7. IS_FROZEN belongs to the published phase, never to the step above.
    const bool frozenPhase = matchState_ == MatchState::COUNTDOWN ||
                             matchState_ == MatchState::ENDED;
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        PlayerSlot& slot = slots_[id];
        if (!slot.joined) {
            continue;
        }
        if (frozenPhase) {
            slot.state.flags |= NetStateFlags::IS_FROZEN;
        } else {
            slot.state.flags &= ~NetStateFlags::IS_FROZEN;
        }
    }

    // 8. History records exactly the pose and life state being broadcast.
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        PlayerSlot& slot = slots_[id];
        if (!slot.joined) {
            continue;
        }
        slot.history.Record(
            currentTick, slot.state.position,
            (slot.state.flags & NetStateFlags::IS_DEAD) == 0);
    }

    // 9. Broadcast to joined slots in order and flush once.
    BroadcastSnapshots();
    transport_->Flush();
}

void GameServer::HandleConnected(uint8_t id) {
    transport_->SendMapInfo(id, mapInfo_);
}

void GameServer::HandleJoin(uint8_t id) {
    if (slots_[id].joined) {
        LogLine(LogLevel::WARN, "Player %u already in the match - ignoring duplicate join",
                static_cast<unsigned>(id));
        return;
    }
    if (matchState_ == MatchState::ENDED) {
        LogLine(LogLevel::INFO, "Player %u joined a finished match - rearming",
                static_cast<unsigned>(id));
        ResetMatch();
    }

    PlayerSlot fresh;
    fresh.joined = true;
    fresh.team = AssignTeam();
    const SpawnPoint spawn = GetSpawnPoint(fresh.team);
    fresh.state = sim::SpawnState(spawn.position, spawn.yaw);
    fresh.spawnYaw = spawn.yaw;
    fresh.joinedTick = tick_;
    // ENDED was rearmed above; step 7 derives the flag for every other phase.
    if (matchState_ == MatchState::COUNTDOWN) {
        fresh.state.flags |= NetStateFlags::IS_FROZEN;
    }
    slots_[id] = fresh;

    LogLine(LogLevel::INFO, "Player %u joined (Team %s) - spawned at (%.1f, %.1f, %.1f). "
            "Players: %u",
            static_cast<unsigned>(id),
            fresh.team == PlayerTeam::RED ? "RED" : "BLUE",
            static_cast<double>(fresh.state.position.x),
            static_cast<double>(fresh.state.position.y),
            static_cast<double>(fresh.state.position.z),
            static_cast<unsigned>(PlayerCount()));
}

void GameServer::HandleDisconnect(uint8_t id) {
    const bool wasJoined = slots_[id].joined;
    slots_[id] = PlayerSlot{};
    if (wasJoined) {
        LogLine(LogLevel::INFO, "Player %u left the match. Players: %u",
                static_cast<unsigned>(id),
                static_cast<unsigned>(PlayerCount()));
    }
}

uint8_t GameServer::AssignTeam() const {
    constexpr int kMaxTeamSize = MAX_PLAYERS / 2;
    int red = 0;
    int blue = 0;
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        if (!slots_[id].joined) {
            continue;
        }
        if (slots_[id].team == PlayerTeam::RED) {
            ++red;
        } else {
            ++blue;
        }
    }
    if (red >= kMaxTeamSize) {
        return PlayerTeam::BLUE;
    }
    if (blue >= kMaxTeamSize) {
        return PlayerTeam::RED;
    }
    return (blue < red) ? PlayerTeam::BLUE : PlayerTeam::RED;
}

float GameServer::RandomUnit() {
    return static_cast<float>(rng_() >> 8) / 16777216.0f;
}

// Map-authored spawn points, farthest from any live enemy first; a map with no
// spawns for the team falls back to the v1 team strips.
GameServer::SpawnPoint GameServer::GetSpawnPoint(uint8_t team) {
    const uint8_t wantTeam =
        (team == PlayerTeam::RED) ? mapio::TEAM_RED : mapio::TEAM_BLUE;

    std::vector<size_t> candidates;
    for (size_t i = 0; i < spawns_.size(); ++i) {
        if (spawns_[i].team == wantTeam) {
            candidates.push_back(i);
        }
    }

    if (!candidates.empty()) {
        size_t best = candidates[0];
        float bestScore = -1.0f;
        for (size_t index : candidates) {
            const mapio::MapSpawn& spawn = spawns_[index];
            float minEnemyDistSq = 1e9f;
            for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
                const PlayerSlot& other = slots_[id];
                if (!other.joined || other.team == team) {
                    continue;
                }
                if ((other.state.flags & NetStateFlags::IS_DEAD) != 0) {
                    continue;
                }
                const float dx = other.state.position.x - spawn.x;
                const float dz = other.state.position.z - spawn.z;
                const float distSq = dx * dx + dz * dz;
                if (distSq < minEnemyDistSq) {
                    minEnemyDistSq = distSq;
                }
            }
            // No live enemy: cap at 20 m so every candidate ties and only the
            // jitter picks.
            if (minEnemyDistSq > 1e8f) {
                minEnemyDistSq = 400.0f;
            }
            const float score = minEnemyDistSq + RandomUnit() * 9.0f;
            if (score > bestScore) {
                bestScore = score;
                best = index;
            }
        }
        const mapio::MapSpawn& spawn = spawns_[best];
        return {{spawn.x, spawn.y, spawn.z}, spawn.yaw};
    }

    const float minX = -9.0f;
    const float maxX = 9.0f;
    float minZ = 6.0f;
    float maxZ = 9.0f;
    if (team == PlayerTeam::RED) {
        minZ = -9.0f;
        maxZ = -6.0f;
    }
    const float x = minX + RandomUnit() * (maxX - minX);
    const float z = minZ + RandomUnit() * (maxZ - minZ);
    const float yaw = (team == PlayerTeam::RED) ? 0.0f : sim::PI;
    return {{x, 0.0f, z}, yaw};
}

void GameServer::UpdateMatchFlow() {
    const bool enoughPlayers = PlayerCount() >= minPlayers_;

    if (!enoughPlayers && matchState_ != MatchState::WAITING) {
        LogLine(LogLevel::INFO, "Match abandoned (%u/%u players) - waiting",
                static_cast<unsigned>(PlayerCount()),
                static_cast<unsigned>(minPlayers_));
        ResetMatch();
        return;
    }

    switch (matchState_) {
    case MatchState::WAITING:
        if (enoughPlayers) {
            ResetMatch();
            matchState_ = MatchState::COUNTDOWN;
            countdownRemaining_ = MatchConfig::COUNTDOWN_DURATION;
            LogLine(LogLevel::INFO, "Countdown started (%u players)",
                    static_cast<unsigned>(PlayerCount()));
        }
        break;
    case MatchState::COUNTDOWN:
        countdownRemaining_ -= sim::TICK_DT;
        if (countdownRemaining_ <= 0.0f) {
            ResetMatch();
            matchState_ = MatchState::PLAYING;
            LogLine(LogLevel::INFO, "Match started (%u players)",
                    static_cast<unsigned>(PlayerCount()));
        }
        break;
    case MatchState::PLAYING: {
        matchTimeRemaining_ -= sim::TICK_DT;
        const bool scoreOut = redScore_ >= MatchConfig::SCORE_LIMIT ||
                              blueScore_ >= MatchConfig::SCORE_LIMIT;
        const bool timeOut = matchTimeRemaining_ <= 0.0f;
        if (scoreOut || timeOut) {
            if (matchTimeRemaining_ < 0.0f) {
                matchTimeRemaining_ = 0.0f;
            }
            matchState_ = MatchState::ENDED;
            winningTeam_ = (redScore_ > blueScore_)
                               ? PlayerTeam::RED
                               : (blueScore_ > redScore_) ? PlayerTeam::BLUE
                                                          : MatchTeam::DRAW;
            for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
                PlayerSlot& slot = slots_[id];
                if (!slot.joined) {
                    continue;
                }
                slot.state.flags &=
                    ~(NetStateFlags::IS_FIRING | NetStateFlags::IS_ADS |
                      NetStateFlags::IS_RELOADING |
                      NetStateFlags::IS_RELOAD_EMPTY);
                slot.state.reloadTicksLeft = 0;
            }
            LogLine(LogLevel::INFO, "Match ended: RED %u BLUE %u winner=%u",
                    static_cast<unsigned>(redScore_),
                    static_cast<unsigned>(blueScore_),
                    static_cast<unsigned>(winningTeam_));
        }
        break;
    }
    case MatchState::ENDED:
    default:
        break;
    }
}

void GameServer::ResetMatch() {
    redScore_ = 0;
    blueScore_ = 0;
    winningTeam_ = MatchTeam::NONE;
    matchTimeRemaining_ = MatchConfig::MATCH_DURATION;
    countdownRemaining_ = 0.0f;
    matchState_ = MatchState::WAITING;
    killSeq_ = 0;
    for (KillFeedEntry& entry : recentKills_) {
        entry = KillFeedEntry{};
    }

    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        PlayerSlot& slot = slots_[id];
        if (!slot.joined) {
            continue;
        }
        const SpawnPoint spawn = GetSpawnPoint(slot.team);
        slot.state = sim::SpawnState(spawn.position, spawn.yaw);
        slot.spawnYaw = spawn.yaw;
        slot.kills = 0;
        slot.deaths = 0;
        slot.respawnTicksLeft = 0;
        slot.lastShotResult = LastShotResult::MISS;
        slot.lastShotSeqMod = 0;
        slot.hitBy = 0xFF;
        slot.staleLogged = false;
        // The input buffer and history stay: the client keeps aiming through
        // the freeze and old history ages out by tick.
    }
}

void GameServer::BroadcastSnapshots() {
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        const PlayerSlot& me = slots_[id];
        if (!me.joined) {
            continue;
        }

        Snapshot snapshot{};
        snapshot.serverTick = tick_;
        snapshot.inputLead = me.input.SmoothedLead();
        snapshot.matchTimeRemaining =
            (matchState_ == MatchState::COUNTDOWN) ? countdownRemaining_
                                                   : matchTimeRemaining_;
        snapshot.latestKillSeq = killSeq_;
        snapshot.underruns = me.input.Underruns();
        snapshot.redScore = redScore_;
        snapshot.blueScore = blueScore_;
        snapshot.localKills = me.kills;
        snapshot.localDeaths = me.deaths;
        snapshot.localPlayerId = id;
        snapshot.localTeam = me.team;
        snapshot.matchState = matchState_;
        snapshot.winningTeam = winningTeam_;
        snapshot.hitByPlayerId = me.hitBy;
        snapshot.lastShotResult = me.lastShotResult;
        snapshot.lastShotSeqMod = me.lastShotSeqMod;
        snapshot.localSpawnYawQ = QuantizeYaw16(me.spawnYaw);
        for (int i = 0; i < KILL_FEED_SIZE; ++i) {
            snapshot.recentKills[i] = recentKills_[i];
        }
        snapshot.local = me.state;

        uint8_t remoteCount = 0;
        for (uint8_t other = 0; other < MAX_PLAYERS; ++other) {
            if (other == id || !slots_[other].joined) {
                continue;
            }
            if (remoteCount >= MAX_PLAYERS - 1) {
                break;
            }
            const PlayerSlot& remote = slots_[other];
            RemotePlayerState& out = snapshot.remotes[remoteCount];
            out.position = remote.state.position;
            out.velocity = remote.state.velocity;
            out.yaw = remote.state.yaw;
            out.pitch = remote.state.pitch;
            out.flags = remote.state.flags;
            out.playerId = other;
            out.team = remote.team;
            out.health = remote.state.health;
            out.fireCounter = remote.state.fireCounter;
            out.kills = remote.kills;
            out.deaths = remote.deaths;
            ++remoteCount;
        }
        snapshot.remoteCount = remoteCount;

        transport_->SendSnapshot(id, snapshot);
    }
}
