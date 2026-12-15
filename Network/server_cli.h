#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "sim_config.h"

// Dedicated-server command line. Validated here, before any socket is opened;
// unknown arguments are warned about and ignored so a deployment's extra
// launch flags cannot crash-loop a live server.
struct ServerCli {
    std::uint16_t port = 7777;
    const char* mapPath = "yard.map";
    bool lagCompLog = false;
    std::size_t minPlayers = MatchConfig::MIN_PLAYERS;
};

using ServerCliWarnFn = void (*)(const char* arg);

// Full decimal only: no sign, no whitespace, no trailing junk, no overflow.
inline bool ParseDecimalInRange(const char* text, std::uint32_t low,
                                std::uint32_t high, std::uint32_t& out) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    std::uint64_t value = 0;
    for (const char* p = text; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        value = value * 10 + static_cast<std::uint64_t>(*p - '0');
        if (value > high) {
            return false;
        }
    }
    if (value < low) {
        return false;
    }
    out = static_cast<std::uint32_t>(value);
    return true;
}

inline void PrintServerUsage(const char* program) {
    std::printf("usage: %s [--port=1-65535] [--map=PATH] [--lagcomp-log] "
                "[--min-players=1-99]\n",
                program);
}

inline bool ParseServerArgs(int argc, const char* const* argv, ServerCli& out,
                            ServerCliWarnFn warn) {
    out = ServerCli{};
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strncmp(arg, "--port=", 7) == 0) {
            std::uint32_t value = 0;
            if (!ParseDecimalInRange(arg + 7, 1, 65535, value)) {
                return false;
            }
            out.port = static_cast<std::uint16_t>(value);
        } else if (std::strncmp(arg, "--map=", 6) == 0) {
            if (arg[6] == '\0') {
                return false;
            }
            out.mapPath = arg + 6;
        } else if (std::strcmp(arg, "--lagcomp-log") == 0) {
            out.lagCompLog = true;
        } else if (std::strncmp(arg, "--min-players=", 14) == 0) {
            std::uint32_t value = 0;
            if (!ParseDecimalInRange(arg + 14, 1, 99, value)) {
                return false;
            }
            out.minPlayers = static_cast<std::size_t>(value);
        } else if (warn != nullptr) {
            warn(arg);
        }
    }
    return true;
}
