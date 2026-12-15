#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "../test_util.h"
#include "fake_transport.h"
#include "input_clock.h"
#include "map_io.h"
#include "protocol.h"
#include "server/game_server.h"
#include "sim_collision.h"
#include "sim_config.h"
#include "sim_player.h"

namespace {

constexpr float kTestPi = 3.14159265358979323846f;

std::vector<std::string> gCapturedLog;

void CaptureLogLine(LogLevel level, const char* line) {
    const char* prefix = level == LogLevel::WARN ? "WARN " : "INFO ";
    gCapturedLog.push_back(std::string(prefix) + line);
}

int CountCaptured(LogLevel level, const char* needle) {
    const bool wantWarn = level == LogLevel::WARN;
    int count = 0;
    for (const std::string& line : gCapturedLog) {
        const bool isWarn = line.rfind("WARN ", 0) == 0;
        if (isWarn == wantWarn && line.find(needle) != std::string::npos) {
            ++count;
        }
    }
    return count;
}

mapio::MapAABB MakeBox(float minX, float minY, float minZ, float maxX,
                       float maxY, float maxZ, uint8_t isGround = 0) {
    mapio::MapAABB box{};
    box.minX = minX;
    box.minY = minY;
    box.minZ = minZ;
    box.maxX = maxX;
    box.maxY = maxY;
    box.maxZ = maxZ;
    box.isGround = isGround;
    return box;
}

// One spawn per team at a known pose: the spawn tests need a stable facing.
mapio::MapData MakeMap(const std::vector<mapio::MapAABB>& colliders = {}) {
    mapio::MapData map;
    std::memcpy(map.name, "test", 5);
    map.colliders = colliders;
    mapio::MapSpawn red{};
    red.x = 0.0f;
    red.y = 0.0f;
    red.z = -8.0f;
    red.yaw = 0.75f;
    red.team = mapio::TEAM_RED;
    mapio::MapSpawn blue{};
    blue.x = 0.0f;
    blue.y = 0.0f;
    blue.z = 8.0f;
    blue.yaw = -2.5f;
    blue.team = mapio::TEAM_BLUE;
    map.spawns.push_back(red);
    map.spawns.push_back(blue);
    return map;
}

InputCmd NeutralCmd(float yaw, float pitch) {
    InputCmd cmd{};
    cmd.yaw = yaw;
    cmd.pitch = pitch;
    return cmd;
}

InputCmd FireCmd(uint32_t tick, float yaw, float pitch, uint32_t viewTick = 0,
                 float viewFrac = 0.0f) {
    InputCmd cmd{};
    cmd.tick = tick;
    cmd.yaw = yaw;
    cmd.pitch = pitch;
    cmd.held = InputButtons::FIRE;
    cmd.pressed = InputButtons::FIRE;
    cmd.viewTick = viewTick;
    cmd.viewFrac = viewFrac;
    return cmd;
}

// Aim angles that make ComputeShotRay start at the eye and pass through point.
void AimAt(const sim::Vec3& shooterPosition, const sim::Vec3& point, float& yaw,
           float& pitch) {
    const float dx = point.x - shooterPosition.x;
    const float dy = point.y - (shooterPosition.y + PhysicsConfig::EYE_HEIGHT);
    const float dz = point.z - shooterPosition.z;
    yaw = std::atan2(dx, dz);
    pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
}

struct Harness {
    FakeTransport transport;
    GameServer server;
    mapio::MapData map;

    explicit Harness(const std::vector<mapio::MapAABB>& colliders = {},
                     size_t minPlayers = MatchConfig::MIN_PLAYERS)
        : map(MakeMap(colliders)) {
        server.Initialize(&transport, map, 1, minPlayers);
    }

    void Join(uint8_t id) {
        transport.PushEvent(id, PlayerEventType::CONNECTED);
        transport.PushEvent(id, PlayerEventType::JOINED);
    }

    void Disconnect(uint8_t id) {
        transport.PushEvent(id, PlayerEventType::DISCONNECTED);
    }

    void Tick(size_t count = 1) {
        for (size_t i = 0; i < count; ++i) {
            server.RunTick();
        }
    }

    uint32_t NextTick() const { return server.CurrentTick() + 1; }

    void FeedAt(uint8_t id, const InputCmd& cmd, uint32_t tick) {
        InputPacket packet{};
        packet.count = 1;
        packet.cmds[0] = cmd;
        packet.cmds[0].tick = tick;
        transport.PushInput(id, packet);
    }

    void Feed(uint8_t id, const InputCmd& cmd) { FeedAt(id, cmd, NextTick()); }

    void FeedPacket(uint8_t id, const InputPacket& packet) {
        transport.PushInput(id, packet);
    }

    const Snapshot* Last(uint8_t id) const {
        return transport.LastSnapshot(id);
    }

    // Joins every id in one drain, then runs the countdown to PLAYING.
    void StartMatch(std::initializer_list<uint8_t> ids) {
        for (uint8_t id : ids) {
            Join(id);
        }
        Tick(1);
        Tick(static_cast<size_t>(MatchConfig::COUNTDOWN_DURATION *
                                 static_cast<float>(sim::TICK_RATE)));
    }

    void TickUntilAlive(uint8_t id, size_t maxTicks = 300) {
        for (size_t i = 0; i < maxTicks; ++i) {
            if ((server.Slot(id)->state.flags & NetStateFlags::IS_DEAD) == 0) {
                return;
            }
            Tick(1);
        }
    }

    void Place(uint8_t id, const sim::Vec3& position, float yaw, float pitch) {
        PlayerSlot* slot = server.MutableSlot(id);
        slot->state.position = position;
        slot->state.velocity = {0.0f, 0.0f, 0.0f};
        slot->state.yaw = yaw;
        slot->state.pitch = pitch;
        slot->state.flags |= NetStateFlags::IS_GROUNDED;
        slot->state.flags &= ~NetStateFlags::IS_JUMPING;
    }

    void PlaceHealth(uint8_t id, uint8_t health) {
        server.MutableSlot(id)->state.health = health;
    }

    InputCmd FireAt(uint8_t shooter, const sim::Vec3& point,
                    uint32_t viewTick = 0, float viewFrac = 0.0f) {
        float yaw = 0.0f;
        float pitch = 0.0f;
        AimAt(server.Slot(shooter)->state.position, point, yaw, pitch);
        return FireCmd(0, yaw, pitch, viewTick, viewFrac);
    }
};

void RunTrade(uint8_t redId, uint8_t blueId) {
    Harness h;
    h.StartMatch({redId, blueId});
    h.Place(redId, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(blueId, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.PlaceHealth(redId, 20);
    h.PlaceHealth(blueId, 20);
    h.Feed(redId, h.FireAt(redId, {2.5f, 1.0f, 0.0f}));
    h.Feed(blueId, h.FireAt(blueId, {-2.5f, 1.0f, 0.0f}));
    h.Tick(1);

    const PlayerSlot* red = h.server.Slot(redId);
    const PlayerSlot* blue = h.server.Slot(blueId);
    CHECK((red->state.flags & NetStateFlags::IS_DEAD) != 0);
    CHECK((blue->state.flags & NetStateFlags::IS_DEAD) != 0);
    CHECK_EQ(red->kills, 1);
    CHECK_EQ(red->deaths, 1);
    CHECK_EQ(blue->kills, 1);
    CHECK_EQ(blue->deaths, 1);

    const Snapshot* redSnap = h.Last(redId);
    const Snapshot* blueSnap = h.Last(blueId);
    if (redSnap == nullptr || blueSnap == nullptr) {
        CHECK(redSnap != nullptr);
        CHECK(blueSnap != nullptr);
        return;
    }
    CHECK_EQ(redSnap->latestKillSeq, 2u);
    CHECK_EQ(redSnap->redScore, 1);
    CHECK_EQ(redSnap->blueScore, 1);
    CHECK_EQ(redSnap->lastShotResult, LastShotResult::HIT_KILL);
    CHECK_EQ(redSnap->hitByPlayerId, blueId);
    CHECK_EQ(blueSnap->lastShotResult, LastShotResult::HIT_KILL);
    CHECK_EQ(blueSnap->hitByPlayerId, redId);

    int redEntries = 0;
    int blueEntries = 0;
    int otherEntries = 0;
    for (int i = 0; i < 2; ++i) {
        const KillFeedEntry& entry = redSnap->recentKills[i];
        if (entry.killerId == redId && entry.victimId == blueId) {
            ++redEntries;
        } else if (entry.killerId == blueId && entry.victimId == redId) {
            ++blueEntries;
        } else {
            ++otherEntries;
        }
    }
    CHECK_EQ(redEntries, 1);
    CHECK_EQ(blueEntries, 1);
    CHECK_EQ(otherEntries, 0);
}

void RunSharedVictim(uint8_t aId, uint8_t bId, uint8_t cId, uint8_t dId) {
    Harness h;
    // Join order decides teams: RED, BLUE, RED, BLUE.
    h.StartMatch({aId, bId, cId, dId});
    h.Place(bId, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(dId, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(aId, {5.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(cId, {4.0f, 0.0f, 1.5f}, 0.0f, 0.0f);
    h.PlaceHealth(bId, 20);
    h.Feed(aId, h.FireAt(aId, {0.0f, 1.0f, 0.0f}));
    h.Feed(cId, h.FireAt(cId, {0.0f, 1.0f, 0.0f}));
    h.Tick(1);

    const PlayerSlot* b = h.server.Slot(bId);
    const PlayerSlot* d = h.server.Slot(dId);
    CHECK((b->state.flags & NetStateFlags::IS_DEAD) != 0);
    CHECK_EQ(b->deaths, 1);
    CHECK_EQ(b->kills, 0);
    CHECK_EQ(d->state.health, MatchConfig::MAX_HEALTH);
    CHECK((d->state.flags & NetStateFlags::IS_DEAD) == 0);

    const uint8_t aResult = h.server.Slot(aId)->lastShotResult;
    const uint8_t cResult = h.server.Slot(cId)->lastShotResult;
    if (aId < cId) {
        CHECK_EQ(aResult, LastShotResult::HIT_KILL);
        CHECK_EQ(cResult, LastShotResult::HIT_PLAYER);
    } else {
        CHECK_EQ(cResult, LastShotResult::HIT_KILL);
        CHECK_EQ(aResult, LastShotResult::HIT_PLAYER);
    }
    CHECK_EQ(h.server.Slot(aId)->kills + h.server.Slot(cId)->kills, 1);

    const Snapshot* snap = h.Last(bId);
    if (snap == nullptr) {
        CHECK(snap != nullptr);
        return;
    }
    CHECK_EQ(snap->latestKillSeq, 1u);
    CHECK_EQ(snap->redScore, 1);
    CHECK_EQ(snap->blueScore, 0);
}

// One killing shot into the victim's chest; the victim must be alive.
void DeliverKillingShot(Harness& h, uint8_t shooter, uint8_t victim) {
    h.Place(shooter, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(victim, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.PlaceHealth(victim, 20);
    h.Feed(shooter, h.FireAt(shooter, {2.5f, 1.0f, 0.0f}));
    h.Tick(1);
}

// Releases the trigger and advances until the victim respawns (PLAYING only).
void ReleaseAndWaitRespawn(Harness& h, uint8_t shooter, uint8_t victim) {
    float yaw = 0.0f;
    float pitch = 0.0f;
    AimAt(h.server.Slot(shooter)->state.position, {2.5f, 1.0f, 0.0f}, yaw, pitch);
    h.Feed(shooter, NeutralCmd(yaw, pitch));
    h.Tick(1);
    h.TickUntilAlive(victim);
}

} // namespace

TEST(full_width_map_name_is_terminated) {
    Harness h;
    std::memset(h.map.name, 'x', sizeof(h.map.name));
    h.server.Initialize(&h.transport, h.map, 1, 2);
    h.transport.PushEvent(3, PlayerEventType::CONNECTED);
    h.Tick(1);
    CHECK_EQ(h.transport.mapInfos.size(), 1u);
    const auto& name = h.transport.mapInfos[0].info.name;
    CHECK_EQ(name[sizeof(name) - 2], 'x');
    CHECK_EQ(name[sizeof(name) - 1], 0);
}

TEST(spectator_gets_mapinfo_only) {
    Harness h;
    h.transport.PushEvent(3, PlayerEventType::CONNECTED);
    h.Tick(3);

    CHECK_EQ(h.server.PlayerCount(), 0u);
    CHECK(h.transport.snapshots.empty());
    CHECK_EQ(h.transport.mapInfos.size(), 1u);
    if (h.transport.mapInfos.size() == 1) {
        CHECK_EQ(h.transport.mapInfos[0].playerId, 3);
        CHECK(std::strcmp(h.transport.mapInfos[0].info.name, "test") == 0);
        CHECK_EQ(h.transport.mapInfos[0].info.checksum,
                 mapio::CollisionChecksum(h.map));
    }
}

TEST(join_spawns_and_snapshots_flow) {
    Harness h;
    h.Join(4);
    h.Tick(5);
    CHECK_EQ(h.transport.mapInfos.size(), 1u);

    CHECK_EQ(h.server.PlayerCount(), 1u);
    CHECK_EQ(h.transport.CountSnapshots(4), 5u);
    CHECK_EQ(h.transport.flushes, 5);
    const Snapshot* snap = h.Last(4);
    if (snap == nullptr) {
        CHECK(snap != nullptr);
        return;
    }
    CHECK_EQ(snap->serverTick, h.server.CurrentTick());
    CHECK_EQ(snap->localPlayerId, 4);
    CHECK_EQ(snap->matchState, MatchState::WAITING);
    CHECK_EQ(snap->local.health, MatchConfig::MAX_HEALTH);
    CHECK_EQ(snap->local.ammo, WeaponConfig::MAG_SIZE);
    CHECK_EQ(snap->local.ammoReserve, WeaponConfig::MAX_RESERVE);
}

TEST(one_cmd_consumed_per_tick) {
    Harness h;
    h.Join(0);
    h.Tick(1);

    const PlayerSlot* slot = h.server.Slot(0);
    sim::PlayerSimState expected = slot->state;
    const uint8_t team = slot->team;
    const std::vector<sim::Collider> world = sim::CollidersFromMap(h.map);

    std::vector<InputCmd> cmds;
    const uint32_t first = h.NextTick();
    for (uint32_t i = 0; i < 4; ++i) {
        InputCmd cmd{};
        cmd.tick = first + i;
        cmd.moveX = 0.1f * static_cast<float>(i);
        cmd.moveY = 1.0f;
        cmd.yaw = 0.2f * static_cast<float>(i);
        cmd.held = InputButtons::SPRINT;
        cmds.push_back(cmd);
        h.FeedAt(0, cmd, first + i);
    }
    h.Tick(4);

    for (const InputCmd& cmd : cmds) {
        sim::StepPlayer(expected, cmd, team, world);
    }
    const PlayerSlot* after = h.server.Slot(0);
    CHECK_NEAR(after->state.position.x, expected.position.x, 1e-5);
    CHECK_NEAR(after->state.position.y, expected.position.y, 1e-5);
    CHECK_NEAR(after->state.position.z, expected.position.z, 1e-5);
    CHECK_NEAR(after->state.velocity.z, expected.velocity.z, 1e-5);
    CHECK_NEAR(after->state.yaw, expected.yaw, 1e-6);
    const Snapshot* snap = h.Last(0);
    CHECK(snap != nullptr);
    if (snap != nullptr) {
        CHECK_EQ(snap->underruns, 0);
    }
}

TEST(underrun_counted_in_snapshot) {
    Harness h;
    h.Join(0);
    h.Tick(1);

    h.Feed(0, NeutralCmd(0.0f, 0.0f));
    h.Tick(1);
    CHECK_EQ(h.Last(0)->underruns, 0);

    h.Tick(1); // No command for this tick.
    CHECK_EQ(h.Last(0)->underruns, 1);
}

TEST(stale_player_stops_firing) {
    Harness h;
    h.Join(0);
    h.Tick(1);
    h.Feed(0, FireCmd(0, 0.0f, 0.0f));
    h.Tick(1);
    CHECK(h.server.Slot(0)->state.fireCounter > 0);

    h.Tick(17); // Silence: stale after STALE_INPUT_TICKS + 1.
    const uint16_t counter = h.server.Slot(0)->state.fireCounter;
    h.Tick(10);
    CHECK_EQ(h.server.Slot(0)->state.fireCounter, counter);
}

TEST(same_tick_trade_both_die) {
    RunTrade(0, 1);
}

TEST(trade_independent_of_slot_order) {
    RunTrade(7, 2);
}

TEST(shared_victim_slot_order_independent) {
    RunSharedVictim(0, 1, 2, 3);
    RunSharedVictim(7, 2, 1, 6);
}

TEST(friendly_fire_off) {
    Harness h;
    h.StartMatch({0, 1, 2}); // RED, BLUE, RED
    h.Place(0, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(2, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Feed(0, h.FireAt(0, {2.5f, 1.0f, 0.0f}));
    h.Tick(1);

    CHECK_EQ(h.server.Slot(2)->state.health, MatchConfig::MAX_HEALTH);
    CHECK((h.server.Slot(2)->state.flags & NetStateFlags::IS_DEAD) == 0);
    CHECK_EQ(h.Last(0)->lastShotResult, LastShotResult::MISS);
}

TEST(wall_blocks_shot) {
    std::vector<mapio::MapAABB> colliders;
    colliders.push_back(MakeBox(-50.0f, -1.0f, -50.0f, 50.0f, 0.0f, 50.0f, 1));
    colliders.push_back(MakeBox(1.0f, 0.0f, -2.0f, 1.5f, 2.0f, 2.0f));
    Harness h(colliders);
    h.StartMatch({0, 1});
    h.Place(0, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(1, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Feed(0, h.FireAt(0, {2.5f, 1.0f, 0.0f}));
    h.Tick(1);

    CHECK_EQ(h.server.Slot(1)->state.health, MatchConfig::MAX_HEALTH);
    CHECK_EQ(h.Last(0)->lastShotResult, LastShotResult::MISS);
}

TEST(lag_comp_hits_where_shooter_saw) {
    Harness h;
    h.StartMatch({0, 1});
    h.Place(1, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(0, {0.0f, 0.0f, -5.0f}, 0.0f, 0.0f);
    h.Tick(1); // Records the target at x = 0.
    const uint32_t viewTick = h.server.CurrentTick();

    h.Place(1, {1.25f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Feed(0, h.FireAt(0, {0.0f, 1.0f, 0.0f}, viewTick, 0.0f));
    h.Tick(1);
    CHECK_EQ(h.server.Slot(1)->state.health,
             MatchConfig::MAX_HEALTH - WeaponConfig::RED_DAMAGE);
    CHECK_EQ(h.Last(0)->lastShotResult, LastShotResult::HIT_PLAYER);

    // The same shot against the live pose misses.
    h.server.MutableSlot(1)->state.health = MatchConfig::MAX_HEALTH;
    h.server.MutableSlot(0)->state.fireCooldown = 0.0f;
    h.server.MutableSlot(0)->state.ammo = WeaponConfig::MAG_SIZE;
    h.Feed(0, h.FireAt(0, {0.0f, 1.0f, 0.0f}, 0, 0.0f));
    h.Tick(1);
    CHECK_EQ(h.server.Slot(1)->state.health, MatchConfig::MAX_HEALTH);
    CHECK_EQ(h.Last(0)->lastShotResult, LastShotResult::MISS);
}

TEST(frozen_flag_by_phase) {
    Harness h;
    h.Join(0);
    h.Tick(1);
    CHECK_EQ(h.Last(0)->matchState, MatchState::WAITING);
    CHECK((h.Last(0)->local.flags & NetStateFlags::IS_FROZEN) == 0);

    h.Join(1);
    h.Tick(1);
    CHECK_EQ(h.Last(0)->matchState, MatchState::COUNTDOWN);
    CHECK((h.Last(0)->local.flags & NetStateFlags::IS_FROZEN) != 0);

    h.Tick(static_cast<size_t>(MatchConfig::COUNTDOWN_DURATION *
                               static_cast<float>(sim::TICK_RATE)));
    CHECK_EQ(h.Last(0)->matchState, MatchState::PLAYING);
    CHECK((h.Last(0)->local.flags & NetStateFlags::IS_FROZEN) == 0);

    for (int i = 0; i < 10; ++i) {
        DeliverKillingShot(h, 0, 1);
        if (i < 9) {
            ReleaseAndWaitRespawn(h, 0, 1);
        }
    }
    const Snapshot* ended = h.Last(0);
    CHECK(ended != nullptr);
    if (ended == nullptr) {
        return;
    }
    CHECK_EQ(ended->matchState, MatchState::ENDED);
    CHECK_EQ(ended->redScore, MatchConfig::SCORE_LIMIT);
    CHECK((ended->local.flags & NetStateFlags::IS_FROZEN) != 0);
    CHECK_EQ(ended->remoteCount, 1);
    CHECK((ended->remotes[0].flags & NetStateFlags::IS_FROZEN) != 0);
}

TEST(phase_boundary_flags_and_pose) {
    Harness h;
    h.Join(0);
    h.Join(1);
    h.Tick(1);

    const Snapshot* countdown = h.Last(0);
    CHECK(countdown != nullptr);
    if (countdown == nullptr) {
        return;
    }
    CHECK_EQ(countdown->matchState, MatchState::COUNTDOWN);
    CHECK((countdown->local.flags & NetStateFlags::IS_FROZEN) != 0);
    CHECK_EQ(countdown->remoteCount, 1);
    CHECK((countdown->remotes[0].flags & NetStateFlags::IS_FROZEN) != 0);

    // Displace slot 0 while the countdown freeze holds it there. Entering
    // PLAYING respawns everyone, so the first PLAYING tick is a forced spawn
    // change: the history record must store the spawn, not the displaced pose.
    const sim::Vec3 displaced = {7.0f, 0.0f, -3.0f};
    h.server.MutableSlot(0)->state.position = displaced;
    h.Tick(static_cast<size_t>(MatchConfig::COUNTDOWN_DURATION *
                               static_cast<float>(sim::TICK_RATE)));
    const Snapshot* playing = h.Last(0);
    CHECK(playing != nullptr);
    if (playing == nullptr) {
        return;
    }
    CHECK_EQ(playing->matchState, MatchState::PLAYING);
    CHECK((playing->local.flags & NetStateFlags::IS_FROZEN) == 0);
    CHECK_EQ(playing->remoteCount, 1);
    CHECK((playing->remotes[0].flags & NetStateFlags::IS_FROZEN) == 0);
    CHECK_NEAR(playing->local.position.x, 0.0, 1e-6);
    CHECK_NEAR(playing->local.position.y, 0.0, 1e-6);
    CHECK_NEAR(playing->local.position.z, -8.0, 1e-6);
    const sim::Vec3 sentinel = {123.0f, 456.0f, 789.0f};
    const sim::Vec3 recorded = h.server.Slot(0)->history.Rewound(
        playing->serverTick, 0.0f, playing->serverTick + 1, sentinel);
    CHECK_NEAR(recorded.x, playing->local.position.x, 1e-6);
    CHECK_NEAR(recorded.y, playing->local.position.y, 1e-6);
    CHECK_NEAR(recorded.z, playing->local.position.z, 1e-6);
    CHECK(std::fabs(recorded.x - displaced.x) > 1.0f ||
          std::fabs(recorded.z - displaced.z) > 1.0f);

    h.Tick(static_cast<size_t>(MatchConfig::MATCH_DURATION *
                               static_cast<float>(sim::TICK_RATE)));
    const Snapshot* ended = h.Last(0);
    CHECK(ended != nullptr);
    if (ended == nullptr) {
        return;
    }
    CHECK_EQ(ended->matchState, MatchState::ENDED);
    CHECK((ended->local.flags & NetStateFlags::IS_FROZEN) != 0);
    CHECK((ended->remotes[0].flags & NetStateFlags::IS_FROZEN) != 0);
}

TEST(dead_player_only_turns) {
    Harness h;
    h.StartMatch({0, 1});
    h.Place(0, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(1, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.PlaceHealth(1, 20);
    h.Feed(0, h.FireAt(0, {2.5f, 1.0f, 0.0f}));
    h.Tick(1);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) != 0);

    const sim::Vec3 deadPosition = h.server.Slot(1)->state.position;
    const uint8_t deadHealth = h.server.Slot(1)->state.health;
    const uint16_t deadCounter = h.server.Slot(1)->state.fireCounter;
    const uint8_t deadAmmo = h.server.Slot(1)->state.ammo;

    InputCmd cmd{};
    cmd.moveX = 1.0f;
    cmd.moveY = 1.0f;
    cmd.yaw = 1.25f;
    cmd.pitch = 0.4f;
    cmd.held = InputButtons::FIRE | InputButtons::SPRINT;
    cmd.pressed = InputButtons::FIRE | InputButtons::JUMP;
    h.Feed(1, cmd);
    h.Tick(1);

    const PlayerSlot* dead = h.server.Slot(1);
    CHECK_NEAR(dead->state.yaw, 1.25, 1e-6);
    CHECK_NEAR(dead->state.pitch, 0.4, 1e-6);
    CHECK_NEAR(dead->state.position.x, deadPosition.x, 1e-6);
    CHECK_NEAR(dead->state.position.y, deadPosition.y, 1e-6);
    CHECK_NEAR(dead->state.position.z, deadPosition.z, 1e-6);
    CHECK_EQ(dead->state.health, deadHealth);
    CHECK_EQ(dead->state.fireCounter, deadCounter);
    CHECK_EQ(dead->state.ammo, deadAmmo);
}

TEST(neutral_facing_kept_before_first_cmd) {
    Harness h;
    h.Join(0);
    h.Tick(1);
    const Snapshot* snap = h.Last(0);
    CHECK(snap != nullptr);
    if (snap == nullptr) {
        return;
    }
    CHECK_NEAR(snap->local.yaw, 0.75, 1e-6);
    CHECK_NEAR(snap->local.pitch, 0.0, 1e-6);
    CHECK_NEAR(snap->local.position.x, 0.0, 1e-6);
    CHECK_NEAR(snap->local.position.z, -8.0, 1e-6);
}

TEST(slot_reuse_is_fresh) {
    Harness h({}, 1); // A single player keeps the match live across the reuse.
    h.StartMatch({0, 3});
    h.Place(0, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(3, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.PlaceHealth(0, 20);
    h.Feed(3, h.FireAt(3, {-2.5f, 1.0f, 0.0f}));
    h.Tick(1);
    CHECK_EQ(h.server.Slot(3)->kills, 1);

    const sim::Vec3 beforeMove = h.server.Slot(3)->state.position;
    InputCmd move{};
    move.moveY = 1.0f;
    h.Feed(3, move);
    h.Tick(4);
    CHECK(std::fabs(h.server.Slot(3)->state.position.z - beforeMove.z) > 1e-3f);
    const uint32_t oldHistoryTick = h.server.CurrentTick();

    h.Disconnect(3);
    h.Tick(1);
    CHECK(!h.server.Slot(3)->joined);

    h.Join(3);
    h.Tick(1);
    const PlayerSlot* slot = h.server.Slot(3);
    CHECK(slot->joined);
    CHECK_EQ(slot->kills, 0);
    CHECK_EQ(slot->deaths, 0);
    CHECK_EQ(slot->state.health, MatchConfig::MAX_HEALTH);
    CHECK_EQ(slot->state.fireCounter, 0);
    CHECK_EQ(slot->state.ammo, WeaponConfig::MAG_SIZE);
    CHECK_NEAR(slot->state.position.x, 0.0, 1e-6);
    CHECK_NEAR(slot->state.position.z, 8.0, 1e-6);

    const InputBuffer::Taken taken =
        h.server.MutableSlot(3)->input.Take(h.NextTick(), 0.0f, 0.0f);
    CHECK(!taken.hasReal);
    const Snapshot* snap = h.Last(3);
    CHECK(snap != nullptr);
    if (snap != nullptr) {
        CHECK_EQ(snap->inputLead, 0.0f);
        CHECK_EQ(snap->underruns, 0);
    }

    const sim::Vec3 sentinel = {123.0f, 456.0f, 789.0f};
    const sim::Vec3 old = h.server.Slot(3)->history.Rewound(
        oldHistoryTick, 0.0f, h.NextTick() + 1, sentinel);
    CHECK_NEAR(old.x, sentinel.x, 1e-6);
    CHECK_NEAR(old.y, sentinel.y, 1e-6);
    CHECK_NEAR(old.z, sentinel.z, 1e-6);
}

TEST(queued_input_does_not_cross_join) {
    Harness h({}, 1); // The match stays live while slot 1 changes hands.
    h.StartMatch({0, 1});

    InputPacket packet{};
    packet.count = 1;
    packet.cmds[0] = NeutralCmd(1.2f, 0.3f);
    packet.cmds[0].tick = h.NextTick();
    packet.cmds[0].moveY = 1.0f;
    packet.cmds[0].held = InputButtons::FIRE;
    h.FeedPacket(1, packet);
    h.Disconnect(1);
    h.Join(1);
    h.Tick(1);

    const PlayerSlot* slot = h.server.Slot(1);
    CHECK(slot->joined);
    CHECK_EQ(slot->team, PlayerTeam::BLUE);
    CHECK_EQ(slot->kills, 0);
    CHECK_EQ(slot->deaths, 0);
    CHECK_NEAR(slot->state.yaw, -2.5, 1e-6);
    CHECK_NEAR(slot->state.position.z, 8.0, 1e-6);
    const Snapshot* snap = h.Last(1);
    CHECK(snap != nullptr);
    if (snap != nullptr) {
        CHECK_EQ(snap->underruns, 0);
        CHECK_EQ(snap->inputLead, 0.0f);
        CHECK_EQ(snap->lastShotResult, LastShotResult::MISS);
    }
}

TEST(new_player_not_hit_by_old_view) {
    Harness h({}, 1);
    h.StartMatch({0, 1});
    h.Place(1, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(0, {0.0f, 0.0f, 5.0f}, 0.0f, 0.0f);
    h.Tick(1);

    h.Disconnect(1);
    h.Tick(1);
    h.Join(1);
    h.Tick(1);
    const uint32_t joinedTick = h.server.Slot(1)->joinedTick;

    // A view from the previous occupant's era is refused.
    h.Feed(0, h.FireAt(0, {0.0f, 1.0f, 8.0f}, joinedTick - 1, 0.0f));
    h.Tick(1);
    CHECK_EQ(h.server.Slot(1)->state.health, MatchConfig::MAX_HEALTH);
    CHECK_EQ(h.Last(0)->lastShotResult, LastShotResult::MISS);

    // The same ray against the current life hits.
    h.server.MutableSlot(0)->state.fireCooldown = 0.0f;
    h.server.MutableSlot(0)->state.ammo = WeaponConfig::MAG_SIZE;
    h.Feed(0, h.FireAt(0, {0.0f, 1.0f, 8.0f}, 0, 0.0f));
    h.Tick(1);
    CHECK_EQ(h.server.Slot(1)->state.health,
             MatchConfig::MAX_HEALTH - WeaponConfig::RED_DAMAGE);
}

TEST(input_lead_drives_resync) {
    {
        Harness h({}, 1);
        h.Join(0);
        h.Tick(60); // Keep the next tick above the 50-tick offset.
        InputPacket packet{};
        packet.count = 1;
        packet.cmds[0] = NeutralCmd(0.0f, 0.0f);
        packet.cmds[0].tick = h.NextTick() - 50;
        h.FeedPacket(0, packet);
        h.Tick(1);

        const Snapshot* snap = h.Last(0);
        CHECK(snap != nullptr);
        if (snap == nullptr) {
            return;
        }
        CHECK(snap->inputLead < -1.0f);
        sim::InputClock clock;
        clock.OnSnapshot(snap->serverTick, snap->inputLead, snap->underruns,
                         snap->serverTick + 10);
        CHECK(clock.NeedsResync());
    }
    {
        Harness h({}, 1);
        h.Join(0);
        h.Tick(1);
        InputPacket packet{};
        packet.count = 1;
        packet.cmds[0] = NeutralCmd(0.0f, 0.0f);
        packet.cmds[0].tick = h.NextTick() + 60;
        h.FeedPacket(0, packet);
        h.Tick(1);

        const Snapshot* snap = h.Last(0);
        CHECK(snap != nullptr);
        if (snap == nullptr) {
            return;
        }
        sim::InputClock clock;
        clock.OnSnapshot(snap->serverTick, snap->inputLead, snap->underruns,
                         snap->serverTick + 10);
        CHECK(clock.TargetLead() + 8.0f < snap->inputLead);
        CHECK(clock.NeedsResync());
    }
}

TEST(respawn_after_128_ticks) {
    Harness h({}, 1);
    h.StartMatch({0, 1});
    h.Place(0, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(1, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.PlaceHealth(1, 20);
    h.server.MutableSlot(1)->state.fireCounter = 3;
    h.Feed(0, h.FireAt(0, {2.5f, 1.0f, 0.0f}));
    h.Tick(1);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) != 0);
    CHECK_EQ(h.server.Slot(1)->respawnTicksLeft, MatchConfig::RESPAWN_TICKS);

    // Displace the corpse while it is dead; the respawn tick must record the
    // spawn pose and a live flag.
    const sim::Vec3 displaced = {6.0f, 0.0f, 3.0f};
    h.server.MutableSlot(1)->state.position = displaced;

    h.Feed(0, NeutralCmd(0.0f, 0.0f));
    h.Tick(127);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) != 0);
    h.Tick(1);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) == 0);
    CHECK_EQ(h.server.Slot(1)->state.health, MatchConfig::MAX_HEALTH);
    CHECK_EQ(h.server.Slot(1)->state.fireCounter, 3);

    const Snapshot* respawned = h.Last(1);
    CHECK(respawned != nullptr);
    if (respawned != nullptr) {
        CHECK_NEAR(respawned->local.position.x, 0.0, 1e-6);
        CHECK_NEAR(respawned->local.position.y, 0.0, 1e-6);
        CHECK_NEAR(respawned->local.position.z, 8.0, 1e-6);
        const uint32_t respawnTick = respawned->serverTick;
        const sim::Vec3 sentinel = {123.0f, 456.0f, 789.0f};
        const sim::Vec3 recorded = h.server.Slot(1)->history.Rewound(
            respawnTick, 0.0f, respawnTick + 1, sentinel);
        CHECK_NEAR(recorded.x, respawned->local.position.x, 1e-6);
        CHECK_NEAR(recorded.y, respawned->local.position.y, 1e-6);
        CHECK_NEAR(recorded.z, respawned->local.position.z, 1e-6);
        CHECK(std::fabs(recorded.x - displaced.x) > 1.0f ||
              std::fabs(recorded.z - displaced.z) > 1.0f);
        CHECK(h.server.Slot(1)->history.WasAlive(respawnTick));
        CHECK(!h.server.Slot(1)->history.WasAlive(respawnTick - 1));
    }

    h.Place(1, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Feed(1, FireCmd(0, kTestPi * 0.5f, 0.0f));
    h.Tick(1);
    CHECK_EQ(h.server.Slot(1)->state.fireCounter, 4);
    CHECK_EQ(h.server.Slot(1)->state.ammo, WeaponConfig::MAG_SIZE - 1);
}

TEST(spawn_yaw_is_broadcast_every_tick) {
    Harness h({}, 1);
    h.Join(0);
    h.Tick(1);
    // Run the countdown into PLAYING so the next join happens mid-match and
    // uses the join spawn path, not the countdown reset.
    h.Tick(static_cast<size_t>(MatchConfig::COUNTDOWN_DURATION *
                               static_cast<float>(sim::TICK_RATE)));
    CHECK_EQ(h.server.MatchStateValue(), MatchState::PLAYING);
    const Snapshot* reset = h.Last(0);
    CHECK(reset != nullptr);
    if (reset == nullptr) {
        return;
    }
    // The countdown reset respawned player 0; the field follows that life.
    CHECK_EQ(reset->localSpawnYawQ, QuantizeYaw16(reset->local.yaw));

    // Mid-match join: BLUE spawns at (0, 0, 8) facing -2.5.
    h.Join(1);
    h.Tick(1);
    const Snapshot* joined = h.Last(1);
    CHECK(joined != nullptr);
    if (joined == nullptr) {
        return;
    }
    CHECK_NEAR(joined->local.yaw, -2.5, 1e-6);
    CHECK_EQ(joined->localSpawnYawQ, QuantizeYaw16(-2.5f));

    // Commands turn the live player; the spawn yaw does not follow.
    h.Feed(1, NeutralCmd(1.25f, 0.2f));
    h.Tick(1);
    const Snapshot* turned = h.Last(1);
    CHECK(turned != nullptr);
    if (turned == nullptr) {
        return;
    }
    CHECK_NEAR(turned->local.yaw, 1.25, 1e-6);
    CHECK_EQ(turned->localSpawnYawQ, QuantizeYaw16(-2.5f));

    // Kill player 1; while dead the camera turns, then the respawn resets it.
    DeliverKillingShot(h, 0, 1);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) != 0);
    h.Feed(1, NeutralCmd(2.0f, 0.0f));
    h.Tick(1);
    CHECK_NEAR(h.server.Slot(1)->state.yaw, 2.0, 1e-6);
    ReleaseAndWaitRespawn(h, 0, 1);

    const Snapshot* respawned = h.Last(1);
    CHECK(respawned != nullptr);
    if (respawned == nullptr) {
        return;
    }
    CHECK_NEAR(respawned->local.position.z, 8.0, 1e-6);
    CHECK_NEAR(respawned->local.yaw, -2.5, 1e-6);
    CHECK_EQ(respawned->localSpawnYawQ, QuantizeYaw16(-2.5f));

    // R+1: the first in-flight command after the respawn moves the aim, but
    // the broadcast spawn yaw still belongs to the current life.
    const uint32_t respawnTick = respawned->serverTick;
    h.Feed(1, NeutralCmd(1.0f, 0.0f));
    h.Tick(1);
    const Snapshot* after = h.Last(1);
    CHECK(after != nullptr);
    if (after == nullptr) {
        return;
    }
    CHECK_EQ(after->serverTick, respawnTick + 1);
    CHECK_NEAR(after->local.yaw, 1.0, 1e-6);
    CHECK_EQ(after->localSpawnYawQ, QuantizeYaw16(-2.5f));
}

TEST(below_min_players_rearms) {
    Harness h;
    h.StartMatch({0, 1});
    h.Place(0, {-2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.Place(1, {2.5f, 0.0f, 0.0f}, 0.0f, 0.0f);
    h.PlaceHealth(1, 20);
    h.Feed(0, h.FireAt(0, {2.5f, 1.0f, 0.0f}));
    h.Tick(1);
    CHECK_EQ(h.Last(0)->redScore, 1);

    h.Disconnect(1);
    h.Tick(1);
    CHECK_EQ(h.server.PlayerCount(), 1u);
    const Snapshot* snap = h.Last(0);
    CHECK(snap != nullptr);
    if (snap == nullptr) {
        return;
    }
    CHECK_EQ(snap->matchState, MatchState::WAITING);
    CHECK_EQ(snap->redScore, 0);
    CHECK_EQ(snap->blueScore, 0);
    CHECK_EQ(snap->winningTeam, MatchTeam::NONE);
}

TEST(join_into_ended_rearms) {
    Harness h;
    h.StartMatch({0, 1});
    h.Tick(static_cast<size_t>(MatchConfig::MATCH_DURATION *
                               static_cast<float>(sim::TICK_RATE)));
    CHECK_EQ(h.Last(0)->matchState, MatchState::ENDED);

    h.Join(2);
    h.Tick(1);
    CHECK_EQ(h.server.PlayerCount(), 3u);
    CHECK(h.Last(2) != nullptr);
    const Snapshot* snap = h.Last(0);
    CHECK(snap != nullptr);
    if (snap == nullptr) {
        return;
    }
    CHECK_EQ(snap->matchState, MatchState::COUNTDOWN);
    CHECK_EQ(snap->redScore, 0);
    CHECK_EQ(snap->blueScore, 0);
    CHECK((snap->local.flags & NetStateFlags::IS_FROZEN) != 0);
}

TEST(spectator_input_dropped) {
    Harness h;
    h.transport.PushEvent(0, PlayerEventType::CONNECTED);
    InputPacket packet{};
    packet.count = 1;
    packet.cmds[0] = NeutralCmd(1.2f, 0.3f);
    packet.cmds[0].tick = h.NextTick();
    packet.cmds[0].moveY = 1.0f;
    packet.cmds[0].held = InputButtons::FIRE;
    h.FeedPacket(0, packet);
    h.Tick(1);

    CHECK_EQ(h.server.PlayerCount(), 0u);
    CHECK(h.transport.snapshots.empty());

    // The slot the peer later joins starts with an empty buffer.
    h.Join(0);
    h.Tick(1);
    const Snapshot* snap = h.Last(0);
    CHECK(snap != nullptr);
    if (snap != nullptr) {
        CHECK_EQ(snap->underruns, 0);
        CHECK_EQ(snap->inputLead, 0.0f);
        CHECK_NEAR(snap->local.yaw, 0.75, 1e-6);
        CHECK_NEAR(snap->local.position.z, -8.0, 1e-6);
    }
}

TEST(stale_log_fires_once_per_episode) {
    Harness h;
    gCapturedLog.clear();
    SetLogSink(CaptureLogLine);
    h.Join(0);
    h.Tick(1);
    h.Feed(0, FireCmd(0, 0.0f, 0.0f));
    h.Tick(1);

    h.Tick(17); // First stale episode.
    const int firstEpisode = CountCaptured(LogLevel::WARN, "no input");
    h.Tick(10); // Still the same episode.
    const int stillFirstEpisode = CountCaptured(LogLevel::WARN, "no input");

    h.Feed(0, NeutralCmd(0.0f, 0.0f));
    h.Tick(1);
    h.Tick(17); // Real input ended the episode; this is a second one.
    const int secondEpisode = CountCaptured(LogLevel::WARN, "no input");
    SetLogSink(nullptr);

    CHECK_EQ(firstEpisode, 1);
    CHECK_EQ(stillFirstEpisode, 1);
    CHECK_EQ(secondEpisode, 2);
}

TEST(respawn_paused_outside_playing) {
    Harness h;
    h.StartMatch({0, 1});
    for (int i = 0; i < 10; ++i) {
        DeliverKillingShot(h, 0, 1);
        if (i < 9) {
            ReleaseAndWaitRespawn(h, 0, 1);
        }
    }

    const Snapshot* ended = h.Last(0);
    CHECK(ended != nullptr);
    if (ended == nullptr) {
        return;
    }
    CHECK_EQ(ended->matchState, MatchState::ENDED);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) != 0);
    CHECK_EQ(h.server.Slot(1)->respawnTicksLeft, MatchConfig::RESPAWN_TICKS);

    // The result screen owns the body: no countdown, no respawn.
    h.Tick(128);
    CHECK_EQ(h.Last(0)->matchState, MatchState::ENDED);
    CHECK((h.server.Slot(1)->state.flags & NetStateFlags::IS_DEAD) != 0);
    CHECK_EQ(h.server.Slot(1)->respawnTicksLeft, MatchConfig::RESPAWN_TICKS);
}
