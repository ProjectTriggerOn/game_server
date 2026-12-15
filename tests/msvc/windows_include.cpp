// MSVC-only gate: every Shared/ header must survive <windows.h> macro
// pollution with the client's Release|x64 options (/sdl /permissive- /DNOMINMAX).

#include <windows.h>

#include "map_io.h"
#include "recoil_math.h"
#include "sim_collision.h"
#include "sim_config.h"
#include "sim_math.h"
#include "sim_player.h"
#include "sim_raycast.h"
#include "sim_types.h"
