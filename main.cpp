#include <chrono>
#include <csignal>
#include <cstdio>
#include <string>

#include "enet_server_network.h"
#include "fallback_map.h"
#include "map_io.h"
#include "server/game_server.h"
#include "server_cli.h"
#include "server_log.h"
#include "tick_clock.h"
#include "tick_stats.h"

static volatile std::sig_atomic_t g_Running = 1;

static void SignalHandler(int) { g_Running = 0; }

static void LogSink(LogLevel level, const char* line) {
    if (level == LogLevel::WARN) {
        SLOG_WARN("%s", line);
    } else {
        SLOG_INFO("%s", line);
    }
}

static void WarnUnknownArgument(const char* arg) {
    SLOG_WARN("WARN: ignoring unknown argument '%s'", arg);
}

int main(int argc, char* argv[]) {
    ServerCli cli;
    if (!ParseServerArgs(argc, argv, cli, WarnUnknownArgument)) {
        PrintServerUsage(argv[0]);
        return 2;
    }

    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);

    const uint16_t port = cli.port;
    const char* mapPath = cli.mapPath;

    std::printf("========================================\n");
    std::printf("  TriggerOn Game Server v2.0.1\n");
    std::printf("  Tick Rate: 64Hz\n");
    std::printf("  Port: %u\n", static_cast<unsigned>(port));
    std::printf("========================================\n");

    SetLogSink(LogSink);

    mapio::MapData map;
    if (!mapio::Read(mapPath, map)) {
        // The compiled map has no spawns, so spawns use the
        // GameServer strips and a client's map checksum will not match.
        SLOG_WARN("WARNING: --map missing/unreadable ('%s'); using the compiled "
                  "MAP_COLLIDERS (a client's map checksum will not match)",
                  mapPath);
        map = BuildFallbackMap();
    }

    ENetServerNetwork network;
    if (!network.Initialize(port)) {
        SLOG_ERROR("Cannot serve on UDP port %u - already in use? (stale "
                   "container, a second game_server, or another service)",
                   static_cast<unsigned>(port));
        return 1;
    }

    GameServer server;
    server.lagCompLog = cli.lagCompLog;
    server.Initialize(&network, map, 1, cli.minPlayers);

    SLOG_INFO("Running. Press Ctrl+C to stop.");

    TickClock clock(TickClock::Clock::now());
    TickStats runStats;
    TickWindow window;
    uint32_t lastReportedTick = 0;

    while (g_Running) {
        // The same call waits for the next deadline and receives packets that
        // arrive before it.
        network.PollEvents(clock.MillisUntilNext(TickClock::Clock::now()));
        const int due = clock.TicksDue(TickClock::Clock::now());
        for (int i = 0; i < due; ++i) {
            network.RefillRecvBudgets();
            const auto tickStart = TickClock::Clock::now();
            server.RunTick();
            const int64_t elapsed =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    TickClock::Clock::now() - tickStart)
                    .count();
            const uint64_t nanos =
                elapsed > 0 ? static_cast<uint64_t>(elapsed) : 0;
            runStats.Add(nanos);
            window.Add(nanos);

            if (server.CurrentTick() - lastReportedTick >= 64) {
                lastReportedTick = server.CurrentTick();
                const std::string p99 = FormatMs2(window.PercentileMs(99));
                const std::string max = FormatMs2(window.MaxMs());
                SLOG_INFO("Tick: %u | Clients: %zu | Players: %zu | "
                          "TickP99: %sms | TickMax: %sms",
                          server.CurrentTick(), network.ConnectedCount(),
                          server.PlayerCount(), p99.c_str(), max.c_str());
                network.ReportRecvStatsAndReset();
                window.Reset();
            }
        }
    }

    SLOG_INFO("Shutting down...");
    network.Finalize();
    SLOG_INFO("TickStats n=%zu p50=%.3fms p99=%.3fms max=%.3fms",
              runStats.Count(), runStats.PercentileMs(50),
              runStats.PercentileMs(99), runStats.MaxMs());
    return 0;
}
