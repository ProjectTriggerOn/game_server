// Headless conformance test for the server lifecycle: an ENet peer is a
// TRANSPORT connection, not a match participant, until it sends JOIN_REQUEST.
// This is a TEST TOOL, not shipped code. Exit code 0 = PASS, 1 = FAIL.
//
// Scenarios:
//   --scenario lurker   Connect and never join: MAP_INFO but zero snapshots.
//   --scenario join     Join later: zero snapshots before, flow after.
//   --scenario phantom  Two lurkers plus one joined player: the room holds one
//                       real player against MIN_PLAYERS=2, so WAITING forever.
//   --scenario match    Two peers that join carry WAITING -> COUNTDOWN ->
//                       PLAYING (the control for phantom).
//   --scenario silent   A joined player holds FIRE, then stops sending input
//                       without closing the peer. The server must stop firing
//                       on the stale command instead of acting for the player
//                       until ENet's 5-30s timeout.
//   --scenario version  Connect with a mismatched protocol version: a
//                       DISCONNECT carrying VERSION_MISMATCH, never MAP_INFO.
#include <enet/enet.h>
#include "lab_port.h"
#include "protocol.h"
#include "sim_config.h"

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>
#include <chrono>
#include <thread>

using Clock = std::chrono::steady_clock;

static const char* StateName(uint8_t s)
{
    switch (s)
    {
    case MatchState::PLAYING:   return "PLAYING";
    case MatchState::ENDED:     return "ENDED";
    case MatchState::WAITING:   return "WAITING";
    case MatchState::COUNTDOWN: return "COUNTDOWN";
    default:                    return "UNKNOWN";
    }
}

// One simulated client. Own host per peer, exactly like the real client.
struct TestPeer
{
    std::string name;
    ENetHost*   host = nullptr;
    ENetPeer*   peer = nullptr;

    bool     connected      = false;
    bool     gotMapInfo     = false;
    bool     joinSent       = false;
    bool     disconnected   = false;
    uint32_t disconnectData = 0;
    uint32_t snapsBeforeJoin = 0;
    uint32_t snapsAfterJoin  = 0;
    uint32_t lastSnapshotTick = 0;
    uint8_t  localPlayerId  = 0xFF;
    // From the most recent snapshot: this peer's own authoritative state.
    uint16_t fireCounter    = 0;
    uint32_t stateFlags     = 0;
    // Every distinct matchState this peer was told about, in order seen.
    std::vector<uint8_t> statesSeen;

    bool Open(const std::string& label, const char* hostName, uint16_t port,
              uint32_t version)
    {
        name = label;
        host = enet_host_create(nullptr, 1, 2, 0, 0);
        if (!host) return false;
        ENetAddress addr;
        enet_address_set_host(&addr, hostName);
        addr.port = port;
        peer = enet_host_connect(host, &addr, 2, version);
        return peer != nullptr;
    }

    void Close()
    {
        if (peer) enet_peer_disconnect_now(peer, 0);
        if (host) enet_host_destroy(host);
        peer = nullptr;
        host = nullptr;
    }

    // Ask to join the match room, as the real client does when the player
    // leaves the title screen.
    void SendJoin()
    {
        if (!peer || joinSent) return;
        uint8_t type = static_cast<uint8_t>(PacketType::JOIN_REQUEST);
        ENetPacket* pkt = enet_packet_create(&type, 1, ENET_PACKET_FLAG_RELIABLE);
        if (!pkt) return;
        enet_peer_send(peer, 0, pkt);
        joinSent = true;
    }

    // One command for the tick after the newest snapshot. Before the first
    // snapshot tick 0 is sent, which the server drops as LATE.
    void SendInput(uint16_t held, uint16_t pressed)
    {
        if (!peer) return;
        InputPacket packet{};
        packet.count = 1;
        packet.cmds[0].tick = lastSnapshotTick == 0 ? 0 : lastSnapshotTick + 2;
        packet.cmds[0].held = held;
        packet.cmds[0].pressed = pressed;
        uint8_t buffer[1 + sizeof(InputPacket)];
        buffer[0] = static_cast<uint8_t>(PacketType::INPUT);
        std::memcpy(buffer + 1, &packet, sizeof(packet));
        ENetPacket* pkt = enet_packet_create(buffer, sizeof(buffer),
                                             ENET_PACKET_FLAG_UNSEQUENCED);
        if (!pkt) return;
        enet_peer_send(peer, 0, pkt);
    }

    void Pump()
    {
        if (!host) return;
        ENetEvent ev;
        while (enet_host_service(host, &ev, 0) > 0)
        {
            switch (ev.type)
            {
            case ENET_EVENT_TYPE_CONNECT:
                connected = true;
                break;

            case ENET_EVENT_TYPE_DISCONNECT:
                connected = false;
                disconnected = true;
                disconnectData = ev.data;
                peer = nullptr;
                break;

            case ENET_EVENT_TYPE_RECEIVE:
                if (ev.packet->dataLength >= 1)
                {
                    const PacketType t = static_cast<PacketType>(ev.packet->data[0]);
                    if (t == PacketType::SNAPSHOT &&
                        ev.packet->dataLength == 1 + sizeof(Snapshot))
                    {
                        Snapshot s;
                        std::memcpy(&s, ev.packet->data + 1, sizeof(Snapshot));
                        if (joinSent) snapsAfterJoin++; else snapsBeforeJoin++;
                        lastSnapshotTick = s.serverTick;
                        localPlayerId = s.localPlayerId;
                        fireCounter = s.local.fireCounter;
                        stateFlags = s.local.flags;
                        if (statesSeen.empty() || statesSeen.back() != s.matchState)
                            statesSeen.push_back(s.matchState);
                    }
                    else if (t == PacketType::MAP_INFO &&
                             ev.packet->dataLength == 1 + sizeof(MapInfo))
                    {
                        gotMapInfo = true;
                    }
                }
                enet_packet_destroy(ev.packet);
                break;

            default:
                break;
            }
        }
    }

    void ReportStates() const
    {
        std::printf("      [%s] matchStates seen:", name.c_str());
        if (statesSeen.empty()) std::printf(" (none)");
        for (uint8_t s : statesSeen) std::printf(" %s", StateName(s));
        std::printf("\n");
    }
};

// Pump every peer for `seconds`, calling `onTick(elapsed)` each pass.
template <typename F>
static void Run(std::vector<TestPeer*>& peers, double seconds, F onTick)
{
    const auto t0 = Clock::now();
    for (;;)
    {
        const double el = std::chrono::duration<double>(Clock::now() - t0).count();
        if (el >= seconds) break;
        for (TestPeer* p : peers) p->Pump();
        onTick(el);
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
}

static bool Check(const char* what, bool ok)
{
    std::printf("   %-4s %s\n", ok ? "PASS" : "FAIL", what);
    return ok;
}

static int Usage(const char* program)
{
    std::printf("usage: %s --port P [--host H] [--scenario S] [--secs N] [--version N]\n"
                "  --port is required; the test lab only allows 7900-7999.\n",
                program);
    return 2;
}

int main(int argc, char** argv)
{
    std::string scenario = "lurker";
    std::string host = "127.0.0.1";
    uint16_t port = 0;
    bool portSet = false;
    uint32_t version = PROTOCOL_VERSION;
    bool versionSet = false;
    double secs = 0.0;   // 0 = per-scenario default

    for (int i = 1; i < argc; i++)
    {
        if (!std::strcmp(argv[i], "--scenario") && i + 1 < argc) scenario = argv[++i];
        else if (!std::strcmp(argv[i], "--host") && i + 1 < argc) host = argv[++i];
        else if (!std::strcmp(argv[i], "--port"))
        {
            if (i + 1 >= argc || !ParseLabPort(argv[i + 1], port)) return Usage(argv[0]);
            ++i;
            portSet = true;
        }
        else if (!std::strcmp(argv[i], "--secs") && i + 1 < argc) secs = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--version") && i + 1 < argc) {
            version = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
            versionSet = true;
        }
    }

    if (!portSet)
    {
        return Usage(argv[0]);
    }

    if (enet_initialize() != 0)
    {
        std::printf("FAIL: enet_initialize\n");
        return 1;
    }

    bool ok = true;
    std::printf("=== session_test: %s (%s:%u) ===\n", scenario.c_str(), host.c_str(), port);

    if (scenario == "lurker")
    {
        // A client parked on the title screen: the peer is open, nothing else.
        if (secs <= 0.0) secs = 10.0;

        TestPeer a;
        if (!a.Open("lurker", host.c_str(), port, version)) { std::printf("FAIL: connect\n"); return 1; }
        std::vector<TestPeer*> peers{ &a };
        Run(peers, secs, [](double) {});

        ok &= Check("peer is connected at the transport level", a.connected);
        ok &= Check("server sent MAP_INFO (so the map can be verified before joining)", a.gotMapInfo);
        ok &= Check("a peer that never joined received ZERO snapshots", a.snapsBeforeJoin == 0);
        std::printf("      snapshots received while never joined: %u\n", a.snapsBeforeJoin);
        a.Close();
    }
    else if (scenario == "join")
    {
        // Connect at process start, join later - the real client's lifecycle.
        if (secs <= 0.0) secs = 10.0;
        const double joinAt = secs * 0.4;

        TestPeer a;
        if (!a.Open("joiner", host.c_str(), port, version)) { std::printf("FAIL: connect\n"); return 1; }
        std::vector<TestPeer*> peers{ &a };

        uint32_t snapsAtJoin = 0;
        Run(peers, secs, [&](double el) {
            if (el >= joinAt && !a.joinSent)
            {
                snapsAtJoin = a.snapsBeforeJoin;
                a.SendJoin();
            }
        });

        ok &= Check("no snapshots between CONNECT and JOIN_REQUEST", snapsAtJoin == 0);
        ok &= Check("snapshots start flowing after JOIN_REQUEST", a.snapsAfterJoin > 0);
        ok &= Check("the joined peer is named as a live player", a.localPlayerId < MAX_PLAYERS);
        std::printf("      before join: %u   after join: %u   localPlayerId: %u\n",
                    snapsAtJoin, a.snapsAfterJoin, a.localPlayerId);
        a.Close();
    }
    else if (scenario == "phantom")
    {
        // Two clients idling on the title screen next to one real player. The
        // real player is alone against MIN_PLAYERS=2, so nothing may start.
        if (secs <= 0.0) secs = 20.0;

        TestPeer t1, t2, j;
        if (!t1.Open("title-1", host.c_str(), port, version) ||
            !t2.Open("title-2", host.c_str(), port, version) ||
            !j.Open("player",  host.c_str(), port, version))
        {
            std::printf("FAIL: connect\n");
            return 1;
        }
        std::vector<TestPeer*> peers{ &t1, &t2, &j };

        Run(peers, secs, [&](double el) {
            if (el >= 1.0 && !j.joinSent && j.gotMapInfo) j.SendJoin();
        });

        bool stayedWaiting = true;
        for (uint8_t s : j.statesSeen) if (s != MatchState::WAITING) stayedWaiting = false;

        ok &= Check("the real player did join", j.joinSent && j.snapsAfterJoin > 0);
        ok &= Check("two title-screen peers received ZERO snapshots",
                    t1.snapsBeforeJoin == 0 && t2.snapsBeforeJoin == 0);
        ok &= Check("match stayed in WAITING: idle peers do not reach MIN_PLAYERS",
                    stayedWaiting);
        j.ReportStates();
        std::printf("      title-1 snapshots: %u   title-2 snapshots: %u\n",
                    t1.snapsBeforeJoin, t2.snapsBeforeJoin);
        t1.Close(); t2.Close(); j.Close();
    }
    else if (scenario == "match")
    {
        // Two real players. MIN_PLAYERS is met, so the room must actually run:
        // this is what stops `phantom` from passing for the wrong reason.
        if (secs <= 0.0) secs = MatchConfig::COUNTDOWN_DURATION + 8.0;

        TestPeer p1, p2;
        if (!p1.Open("player-1", host.c_str(), port, version) ||
            !p2.Open("player-2", host.c_str(), port, version))
        {
            std::printf("FAIL: connect\n");
            return 1;
        }
        std::vector<TestPeer*> peers{ &p1, &p2 };

        Run(peers, secs, [&](double el) {
            if (el >= 1.0 && p1.gotMapInfo) p1.SendJoin();
            if (el >= 2.0 && p2.gotMapInfo) p2.SendJoin();
        });

        bool sawWaiting = false, sawCountdown = false, sawPlaying = false;
        for (uint8_t s : p1.statesSeen)
        {
            if (s == MatchState::WAITING)   sawWaiting = true;
            if (s == MatchState::COUNTDOWN) sawCountdown = true;
            if (s == MatchState::PLAYING)   sawPlaying = true;
        }

        ok &= Check("both peers joined", p1.snapsAfterJoin > 0 && p2.snapsAfterJoin > 0);
        ok &= Check("the first player waited alone (WAITING)", sawWaiting);
        ok &= Check("the second player's join started the COUNTDOWN", sawCountdown);
        ok &= Check("the countdown handed over to PLAYING", sawPlaying);
        p1.ReportStates();
        p1.Close(); p2.Close();
    }
    else if (scenario == "silent")
    {
        // Alone in the room, so the match stays in WAITING, which is a warm-up
        // you can shoot in. Hold FIRE briefly, then go quiet without closing
        // the peer. Samples are taken well after the 16-tick staleness window,
        // and the gap is long enough for several shots at either team's rate
        // while staying inside one 30-round magazine.
        constexpr double JOIN_AT      = 1.0;
        constexpr double FIRE_FOR     = 0.3;
        constexpr double SAMPLE_A     = 0.75;  // after going quiet
        constexpr double SAMPLE_B     = 1.75;
        if (secs <= 0.0) secs = JOIN_AT + 1.0 + FIRE_FOR + SAMPLE_B + 0.25;

        TestPeer a;
        if (!a.Open("player", host.c_str(), port, version)) { std::printf("FAIL: connect\n"); return 1; }
        std::vector<TestPeer*> peers{ &a };

        double fireStart = -1.0, quietAt = -1.0, lastSend = -1.0;
        uint16_t firedWhileHeld = 0, fcA = 0, fcB = 0;
        uint32_t quietTick = 0, tickA = 0, tickB = 0;
        bool sampledA = false, sampledB = false, firingFlagAtB = true;
        bool connectedAtA = false, connectedAtB = false;

        Run(peers, secs, [&](double el) {
            if (el >= JOIN_AT && a.gotMapInfo) a.SendJoin();
            // Start firing once snapshots prove we are a live player.
            if (fireStart < 0.0 && a.snapsAfterJoin > 0 && a.localPlayerId < MAX_PLAYERS)
                fireStart = el;
            if (fireStart < 0.0) return;

            if (el < fireStart + FIRE_FOR)
            {
                if (el - lastSend >= 1.0 / sim::TICK_RATE)
                {
                    a.SendInput(InputButtons::FIRE, 0);
                    lastSend = el;
                }
                return;
            }
            if (quietAt < 0.0)
            {
                quietAt = el;
                quietTick = a.lastSnapshotTick;
                firedWhileHeld = a.fireCounter;
            }

            if (!sampledA && el >= quietAt + SAMPLE_A)
            {
                fcA = a.fireCounter;
                tickA = a.lastSnapshotTick;
                connectedAtA = a.connected;
                sampledA = true;
            }
            if (!sampledB && el >= quietAt + SAMPLE_B)
            {
                fcB = a.fireCounter;
                tickB = a.lastSnapshotTick;
                connectedAtB = a.connected;
                firingFlagAtB = (a.stateFlags & NetStateFlags::IS_FIRING) != 0;
                sampledB = true;
            }
        });

        ok &= Check("the player joined and fired while FIRE was being sent",
                    a.snapsAfterJoin > 0 && firedWhileHeld > 0);
        ok &= Check("both samples were taken after going quiet", sampledA && sampledB);
        ok &= Check("the peer stayed connected through both samples",
                    connectedAtA && connectedAtB);
        ok &= Check("snapshots advanced from quiet to sample A", tickA > quietTick);
        ok &= Check("snapshots advanced from sample A to sample B", tickB > tickA);
        ok &= Check("no shots after input stopped (server dropped the stale command)",
                    sampledA && sampledB && fcB == fcA);
        ok &= Check("IS_FIRING is no longer broadcast for the silent player",
                    sampledB && !firingFlagAtB);
        std::printf("      ticks: quiet %u   A %u   B %u\n", quietTick, tickA, tickB);
        std::printf("      fireCounter: while held %u   quiet+%.2fs %u   quiet+%.2fs %u\n",
                    firedWhileHeld, SAMPLE_A, fcA, SAMPLE_B, fcB);
        a.Close();
    }
    else if (scenario == "full")
    {
        TestPeer slots[MAX_PLAYERS], rejected, replacement;
        std::vector<TestPeer*> peers;
        for (auto& slot : slots) {
            if (!slot.Open("slot", host.c_str(), port, PROTOCOL_VERSION)) return 1;
            peers.push_back(&slot);
        }
        Run(peers, 1.0, [](double) {});
        for (auto& slot : slots) ok &= slot.gotMapInfo && slot.connected;
        if (!rejected.Open("overflow", host.c_str(), port, PROTOCOL_VERSION)) return 1;
        peers.push_back(&rejected);
        Run(peers, 2.0, [](double) {});
        ok &= Check("extra peer receives SERVER_FULL before map transfer",
                    rejected.disconnected && !rejected.gotMapInfo &&
                    rejected.disconnectData == DisconnectReason::SERVER_FULL);
        rejected.Close();
        slots[0].Close();
        Run(peers, 0.25, [](double) {});
        if (!replacement.Open("replacement", host.c_str(), port, PROTOCOL_VERSION)) return 1;
        peers.push_back(&replacement);
        Run(peers, 1.0, [](double) {});
        ok &= Check("released slot accepts a new peer", replacement.gotMapInfo);
        replacement.Close();
        for (auto& slot : slots) slot.Close();
    }
    else if (scenario == "version")
    {
        // A peer speaking another protocol version must be dropped with the
        // reason in the disconnect data, before it can see the map.
        if (secs <= 0.0) secs = 2.0;
        const uint32_t connectVersion = versionSet ? version : 1;

        TestPeer a;
        if (!a.Open("mismatch", host.c_str(), port, connectVersion))
        {
            std::printf("FAIL: connect\n");
            return 1;
        }
        std::vector<TestPeer*> peers{ &a };
        Run(peers, secs, [](double) {});

        ok &= Check("the server answered with a DISCONNECT event", a.disconnected);
        ok &= Check("the disconnect data is VERSION_MISMATCH",
                    a.disconnected && a.disconnectData == DisconnectReason::VERSION_MISMATCH);
        ok &= Check("a rejected peer received no MAP_INFO", !a.gotMapInfo);
        std::printf("      connect version: %u   disconnect data: %u\n",
                    connectVersion, a.disconnectData);
        a.Close();
    }

    else
    {
        std::printf("unknown scenario '%s'\n", scenario.c_str());
        enet_deinitialize();
        return 2;
    }

    enet_deinitialize();
    std::printf("=== %s: %s ===\n", scenario.c_str(), ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
