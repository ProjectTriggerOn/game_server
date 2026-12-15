#pragma once

#include <cstring>

#include "map_colliders.h"
#include "map_io.h"

// The compiled map served when --map is missing: the v1 colliders in order and
// no spawns (GameServer then falls back to its team strips). Its checksum
// cannot match a client's map, which is the signal that --map was not loaded.
inline mapio::MapData BuildFallbackMap() {
    mapio::MapData map;
    map.colliders.reserve(MAP_COLLIDER_COUNT);
    for (int i = 0; i < MAP_COLLIDER_COUNT; ++i) {
        const MapColliderDef& def = MAP_COLLIDERS[i];
        map.colliders.push_back(
            mapio::MapAABB{def.minX, def.minY, def.minZ,
                           def.maxX, def.maxY, def.maxZ,
                           static_cast<uint8_t>(def.isGround ? 1 : 0),
                           {0, 0, 0}});
    }
    std::strncpy(map.name, "compiled", sizeof(map.name) - 1);
    return map;
}
