#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../test_util.h"
#include "fallback_map.h"
#include "map_colliders.h"
#include "sim_collision.h"

TEST(fallback_map_matches_compiled_colliders) {
    const mapio::MapData map = BuildFallbackMap();
    CHECK_EQ(map.colliders.size(),
             static_cast<std::size_t>(MAP_COLLIDER_COUNT));
    for (int i = 0; i < MAP_COLLIDER_COUNT; ++i) {
        const mapio::MapAABB& aabb = map.colliders[static_cast<std::size_t>(i)];
        const MapColliderDef& def = MAP_COLLIDERS[i];
        CHECK_EQ(aabb.minX, def.minX);
        CHECK_EQ(aabb.minY, def.minY);
        CHECK_EQ(aabb.minZ, def.minZ);
        CHECK_EQ(aabb.maxX, def.maxX);
        CHECK_EQ(aabb.maxY, def.maxY);
        CHECK_EQ(aabb.maxZ, def.maxZ);
        CHECK_EQ(aabb.isGround, static_cast<uint8_t>(def.isGround ? 1 : 0));
    }
}

TEST(fallback_map_has_no_spawns_and_a_compiled_name) {
    const mapio::MapData map = BuildFallbackMap();
    CHECK(map.spawns.empty());
    CHECK(std::strcmp(map.name, "compiled") == 0);
}

TEST(fallback_map_feeds_the_sim_in_order) {
    const mapio::MapData map = BuildFallbackMap();
    const std::vector<sim::Collider> colliders = sim::CollidersFromMap(map);
    CHECK_EQ(colliders.size(), map.colliders.size());
    bool hasGround = false;
    for (std::size_t i = 0; i < colliders.size(); ++i) {
        CHECK_EQ(colliders[i].box.min.x, map.colliders[i].minX);
        CHECK_EQ(colliders[i].box.max.z, map.colliders[i].maxZ);
        CHECK_EQ(colliders[i].isGround, map.colliders[i].isGround != 0);
        if (colliders[i].isGround) {
            hasGround = true;
        }
    }
    CHECK(hasGround);
}

TEST(fallback_map_checksum_is_the_v1_data) {
    const mapio::MapData map = BuildFallbackMap();
    CHECK_EQ(mapio::CollisionChecksum(map), 0x19b7230cu);
}
