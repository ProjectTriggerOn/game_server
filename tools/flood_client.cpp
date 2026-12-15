// Headless ENet load/flood test client for the v2 server. This is a TEST TOOL,
// not shipped code.
//
// Modes:
//   --rate N   Send N InputPackets/s (a simulated normal player), join the
//              match and measure the interval between received snapshots - the
//              victim's view of server health. A healthy 64 Hz server
//              broadcasts every tick (~15.6ms).
//   --flood    Send InputPackets as fast as possible (the attacker).
//   --junk     Send wrong-length packets as fast as possible (malformed flood).
//
// Options: --host H (default 127.0.0.1)  --port P (required)
//          --secs S (30)  --label L (tag for log lines)
//
// Build (from the game_server directory): make tools

#include <enet/enet.h>
#include "lab_port.h"
#include "protocol.h"

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <chrono>
#include <thread>

using Clock = std::chrono::steady_clock;

// A valid one-command packet: every float is finite so it passes the decoder.
static void SendInputPacket(ENetPeer* peer, uint32_t tick)
{
    InputPacket packet{};
    packet.count = 1;
    packet.cmds[0].tick = tick;
    uint8_t buffer[1 + sizeof(InputPacket)];
    buffer[0] = static_cast<uint8_t>(PacketType::INPUT);
    std::memcpy(buffer + 1, &packet, sizeof(packet));
    ENetPacket* pkt = enet_packet_create(buffer, sizeof(buffer),
                                        ENET_PACKET_FLAG_UNSEQUENCED);
    if (pkt) enet_peer_send(peer, 0, pkt);
}

static void SendJoin(ENetPeer* peer)
{
    uint8_t type = static_cast<uint8_t>(PacketType::JOIN_REQUEST);
    ENetPacket* pkt = enet_packet_create(&type, 1, ENET_PACKET_FLAG_RELIABLE);
    if (pkt) enet_peer_send(peer, 0, pkt);
}

int main(int argc, char** argv)
{
    std::string mode = "rate";
    std::string host = "127.0.0.1";
    std::string label = "client";
    uint16_t port = 0;
    bool portSet = false;
    int rate = 64;
    int secs = 30;

    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if      (a == "--flood") mode = "flood";
        else if (a == "--junk")  mode = "junk";
        else if (a == "--rate" && i + 1 < argc) { mode = "rate"; rate = std::atoi(argv[++i]); }
        else if (a == "--host" && i + 1 < argc) host  = argv[++i];
        else if (a == "--port")
        {
            if (i + 1 >= argc || !ParseLabPort(argv[i + 1], port))
            {
                std::printf("usage: %s --port P [--host H] [--rate N | --flood | --junk]\n"
                            "                [--secs S] [--label L]\n"
                            "  --port is required; the test lab only allows 7900-7999.\n",
                            argv[0]);
                return 2;
            }
            ++i;
            portSet = true;
        }
        else if (a == "--secs" && i + 1 < argc) secs  = std::atoi(argv[++i]);
        else if (a == "--label"&& i + 1 < argc) label = argv[++i];
    }

    if (!portSet)
    {
        std::printf("usage: %s --port P [--host H] [--rate N | --flood | --junk]\n"
                    "                [--secs S] [--label L]\n"
                    "  --port is required; the test lab only allows 7900-7999.\n",
                    argv[0]);
        return 2;
    }

    if (enet_initialize() != 0)
    {
        fprintf(stderr, "[%s] enet_initialize failed\n", label.c_str());
        return 1;
    }
    atexit(enet_deinitialize);

    ENetHost* client = enet_host_create(nullptr, 1, 2, 0, 0);
    if (!client) { fprintf(stderr, "[%s] host_create failed\n", label.c_str()); return 1; }

    ENetAddress addr;
    enet_address_set_host(&addr, host.c_str());
    addr.port = static_cast<uint16_t>(port);

    ENetPeer* peer = enet_host_connect(client, &addr, 2, PROTOCOL_VERSION);
    if (!peer) { fprintf(stderr, "[%s] connect failed\n", label.c_str()); return 1; }

    // Wait up to 5s for the protocol handshake; a version mismatch shows up as
    // a disconnect here, not as a connect.
    ENetEvent ev;
    bool connected = false;
    for (int waited = 0; waited < 5000 && !connected; waited += 100)
    {
        while (enet_host_service(client, &ev, 100) > 0)
        {
            if (ev.type == ENET_EVENT_TYPE_CONNECT) { connected = true; break; }
            if (ev.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                fprintf(stderr, "[%s] server refused the connection (data=%u)\n",
                        label.c_str(), static_cast<unsigned>(ev.data));
                enet_host_destroy(client);
                return 1;
            }
            if (ev.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(ev.packet);
        }
    }
    if (!connected)
    {
        fprintf(stderr, "[%s] no CONNECT within 5s\n", label.c_str());
        enet_host_destroy(client);
        return 1;
    }
    printf("[%s] connected to %s:%d | mode=%s rate=%d secs=%d\n",
           label.c_str(), host.c_str(), port, mode.c_str(), rate, secs);
    fflush(stdout);

    const bool victim = (mode == "rate");
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::seconds(secs);

    uint64_t sent = 0, snaps = 0;
    uint32_t floodTick = 1;
    bool gotMapInfo = false, joinSent = false;
    bool haveSnapshot = false;
    uint32_t lastSnapshotTick = 0;

    // Victim metric: interval between consecutive received snapshots. The gap
    // before the first snapshot is join latency, not server health.
    auto lastSnap = Clock::now();
    double sumIntervalMs = 0.0, maxIntervalMs = 0.0;
    uint64_t intervalCount = 0;

    // Rate pacing.
    auto nextSend = Clock::now();
    const std::chrono::nanoseconds sendPeriod(rate > 0 ? (1000000000LL / rate) : 0);

    // Per-second progress reporting.
    auto lastReport = Clock::now();
    uint64_t sentAtReport = 0, snapAtReport = 0;

    const uint8_t junkbuf[5] = { 0xEE, 1, 2, 3, 4 };  // unknown type, bad length

    bool running = true;
    while (running && Clock::now() < deadline)
    {
        // 1. Drain incoming; time the gaps between snapshots.
        while (enet_host_service(client, &ev, 0) > 0)
        {
            if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                if (ev.packet->dataLength >= 1 &&
                    ev.packet->data[0] == static_cast<uint8_t>(PacketType::SNAPSHOT) &&
                    ev.packet->dataLength == 1 + sizeof(Snapshot))
                {
                    Snapshot snapshot;
                    std::memcpy(&snapshot, ev.packet->data + 1, sizeof(Snapshot));
                    lastSnapshotTick = snapshot.serverTick;
                    const auto now = Clock::now();
                    if (haveSnapshot)
                    {
                        double ms = std::chrono::duration<double, std::milli>(
                                        now - lastSnap).count();
                        sumIntervalMs += ms;
                        if (ms > maxIntervalMs) maxIntervalMs = ms;
                        intervalCount++;
                    }
                    haveSnapshot = true;
                    lastSnap = now;
                    snaps++;
                }
                else if (ev.packet->dataLength == 1 + sizeof(MapInfo) &&
                         ev.packet->data[0] == static_cast<uint8_t>(PacketType::MAP_INFO))
                {
                    gotMapInfo = true;
                }
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                const double elapsed =
                    std::chrono::duration<double>(Clock::now() - start).count();
                printf("[%s] DISCONNECTED at t=%.1fs\n", label.c_str(), elapsed);
                fflush(stdout);
                running = false;
                break;
            }
        }

        // A peer that drops (or times out) before --secs is up is a failure;
        // the runner must not treat a short run as healthy.
        if (!running)
        {
            enet_host_destroy(client);
            return 1;
        }

        // The victim joins as soon as the map arrives; the attacker never does.
        if (victim && !joinSent && gotMapInfo)
        {
            SendJoin(peer);
            joinSent = true;
        }

        // 2. Send according to mode.
        if (mode == "flood")
        {
            for (int b = 0; b < 512; ++b)
            {
                SendInputPacket(peer, floodTick++);
                sent++;
            }
            enet_host_flush(client);
        }
        else if (mode == "junk")
        {
            for (int b = 0; b < 512; ++b)
            {
                ENetPacket* pkt = enet_packet_create(junkbuf, sizeof(junkbuf),
                                                     ENET_PACKET_FLAG_UNSEQUENCED);
                if (pkt) { enet_peer_send(peer, 0, pkt); sent++; }
            }
            enet_host_flush(client);
        }
        else
        {
            const auto now = Clock::now();
            while (now >= nextSend)
            {
                // One command for the tick after the newest snapshot; before
                // the first snapshot tick 0 is dropped as LATE.
                SendInputPacket(peer, haveSnapshot ? lastSnapshotTick + 2 : 0);
                sent++;
                nextSend += sendPeriod;
            }
            enet_host_flush(client);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        // 3. Per-second progress line, including the elapsed second so the
        // runner can select the flood window.
        const auto now = Clock::now();
        if (now - lastReport >= std::chrono::seconds(1))
        {
            double dt = std::chrono::duration<double>(now - lastReport).count();
            double sps = (sent - sentAtReport) / dt;
            double rps = (snaps - snapAtReport) / dt;
            double elapsed = std::chrono::duration<double>(now - start).count();
            double avgInt = intervalCount ? (sumIntervalMs / intervalCount) : 0.0;
            printf("[%s] t=%.0fs send=%.0f/s snapRecv=%.0f/s "
                   "snapInterval(avg/max)=%.6f/%.6fms samples=%llu\n",
                   label.c_str(), elapsed, sps, rps, avgInt, maxIntervalMs,
                   (unsigned long long)intervalCount);
            fflush(stdout);
            lastReport = now;
            sentAtReport = sent;
            snapAtReport = snaps;
            sumIntervalMs = 0.0; maxIntervalMs = 0.0; intervalCount = 0;  // reset window
        }
    }

    double total = std::chrono::duration<double>(Clock::now() - start).count();
    printf("[%s] DONE: sent=%llu (%.0f/s) snapRecv=%llu (%.0f/s) over %.1fs\n",
           label.c_str(),
           (unsigned long long)sent, total > 0 ? sent / total : 0.0,
           (unsigned long long)snaps, total > 0 ? snaps / total : 0.0,
           total);
    fflush(stdout);

    enet_peer_disconnect(peer, 0);
    for (int waited = 0; waited < 1000; waited += 100)
    {
        bool done = false;
        while (enet_host_service(client, &ev, 100) > 0)
        {
            if (ev.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(ev.packet);
            else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) { done = true; break; }
        }
        if (done) break;
    }
    enet_host_destroy(client);
    return 0;
}
