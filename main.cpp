// Server entry point. Loads the map, opens the ENet transport and runs the
// authoritative game loop.

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "enet_server_network.h"
#include "map_io.h"
#include "server/game_server.h"
#include "server_log.h"
#include "sim_config.h"

static volatile bool g_Running = true;

static void SignalHandler(int) { g_Running = false; }

static void LogSink(LogLevel level, const char* line) {
    if (level == LogLevel::WARN) {
        SLOG_WARN("%s", line);
    } else {
        SLOG_INFO("%s", line);
    }
}

int main(int argc, char* argv[]) {
    std::signal(SIGINT, SignalHandler);

    uint16_t port = 7777;
    const char* mapPath = "yard.map";
    for (int i = 1; i < argc; i++) {
        if (std::strncmp(argv[i], "--port=", 7) == 0) {
            port = static_cast<uint16_t>(std::atoi(argv[i] + 7));
        } else if (std::strncmp(argv[i], "--map=", 6) == 0) {
            mapPath = argv[i] + 6;
        }
    }

    std::printf("========================================\n");
    std::printf("  TriggerOn Game Server v2.0.1\n");
    std::printf("  Tick Rate: 64Hz\n");
    std::printf("  Port: %u\n", static_cast<unsigned>(port));
    std::printf("========================================\n");

    mapio::MapData map;
    if (!mapio::Read(mapPath, map)) {
        SLOG_WARN("WARNING: --map missing/unreadable ('%s'); running with an "
                  "empty map",
                  mapPath);
    }

    SetLogSink(LogSink);

    ENetServerNetwork network;
    if (!network.Initialize(port)) {
        SLOG_ERROR("Cannot serve on UDP port %u - already in use? (stale "
                   "container, a second game_server, or another service)",
                   static_cast<unsigned>(port));
        return 1;
    }

    GameServer server;
    server.Initialize(&network, map, 1, MatchConfig::MIN_PLAYERS);

    SLOG_INFO("Running. Press Ctrl+C to stop.");

    auto lastTime = std::chrono::steady_clock::now();
    double accumulator = 0.0;
    uint32_t lastReportedTick = 0;
    while (g_Running) {
        const auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - lastTime).count();
        lastTime = now;
        // A hitch must not become a burst: cap the pending ticks, as v1 did.
        const double maxDelta = 4.0 * static_cast<double>(sim::TICK_DT);
        if (dt > maxDelta) {
            dt = maxDelta;
        }
        accumulator += dt;

        network.PollEvents(0);
        while (accumulator >= static_cast<double>(sim::TICK_DT)) {
            network.RefillRecvBudgets();
            server.RunTick();
            accumulator -= static_cast<double>(sim::TICK_DT);
        }

        if (server.CurrentTick() - lastReportedTick >= 64) {
            lastReportedTick = server.CurrentTick();
            SLOG_INFO("Tick: %u | Clients: %u | Players: %u",
                      server.CurrentTick(),
                      static_cast<unsigned>(network.ConnectedCount()),
                      static_cast<unsigned>(server.PlayerCount()));
            network.ReportRecvStatsAndReset();
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    SLOG_INFO("Shutting down...");
    network.Finalize();
    return 0;
}
