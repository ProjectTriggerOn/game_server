// MSVC-only gate: every Shared/ header must survive <windows.h> macro
// pollution with the client's Release|x64 options (/sdl /permissive- /DNOMINMAX).

#include <windows.h>

#include "input_clock.h"
#include "interp_clock.h"
#include "map_io.h"
#include "prediction.h"
#include "protocol.h"
#include "recoil_math.h"
#include "server/game_server.h"
#include "server/input_buffer.h"
#include "server/lag_history.h"
#include "server/server_transport.h"
#include "sim_collision.h"
#include "sim_config.h"
#include "sim_math.h"
#include "sim_player.h"
#include "sim_raycast.h"
#include "sim_types.h"

// Compile-only: every AddResult member must survive the macro namespace of
// <windows.h> (nb30.h defines DUPLICATE, for example).
inline InputBuffer::AddResult WindowsIncludeAddResultProbe(
    InputBuffer::AddResult result) {
    switch (result) {
    case InputBuffer::AddResult::STORED:
        return InputBuffer::AddResult::ALREADY_STORED;
    case InputBuffer::AddResult::ALREADY_STORED:
        return InputBuffer::AddResult::LATE;
    case InputBuffer::AddResult::LATE:
        return InputBuffer::AddResult::TOO_EARLY;
    case InputBuffer::AddResult::TOO_EARLY:
        return InputBuffer::AddResult::STORED;
    }
    return result;
}

// Compile-only: the transport event enumerators share the macro namespace too.
inline PlayerEventType WindowsIncludePlayerEventTypeProbe(PlayerEventType type) {
    switch (type) {
    case PlayerEventType::CONNECTED:
        return PlayerEventType::JOINED;
    case PlayerEventType::JOINED:
        return PlayerEventType::DISCONNECTED;
    case PlayerEventType::DISCONNECTED:
        return PlayerEventType::CONNECTED;
    }
    return type;
}

// Compile-only: both log levels must survive <windows.h> as well.
inline LogLevel WindowsIncludeLogLevelProbe(LogLevel level) {
    switch (level) {
    case LogLevel::INFO:
        return LogLevel::WARN;
    case LogLevel::WARN:
        return LogLevel::INFO;
    }
    return level;
}
