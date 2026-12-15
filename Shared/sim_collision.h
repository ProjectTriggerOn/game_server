#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "map_io.h"
#include "sim_config.h"
#include "sim_math.h"

namespace sim {

struct AABB {
    Vec3 min;
    Vec3 max;
};

struct Collider {
    AABB box;
    bool isGround;
};

struct CapsuleResult {
    Vec3 position;
    Vec3 velocity;
    bool grounded;
};

// The one MapAABB -> Collider conversion. ResolveCapsule's result depends on
// collider order, so every caller must build its list through this function.
inline std::vector<Collider> CollidersFromMap(const mapio::MapData& data) {
    std::vector<Collider> colliders;
    colliders.reserve(data.colliders.size());
    for (const mapio::MapAABB& source : data.colliders) {
        Collider collider;
        collider.box.min = {source.minX, source.minY, source.minZ};
        collider.box.max = {source.maxX, source.maxY, source.maxZ};
        collider.isGround = source.isGround != 0;
        colliders.push_back(collider);
    }
    return colliders;
}

namespace detail {

inline Vec3 ClosestPointOnSegment(Vec3 segA, Vec3 segB, Vec3 point) {
    const Vec3 ab = segB - segA;
    const float abLenSq = Dot(ab, ab);
    if (abLenSq < 1e-8f) {
        return segA;
    }
    const Vec3 ap = point - segA;
    const float t = std::clamp(Dot(ap, ab) / abLenSq, 0.0f, 1.0f);
    return segA + ab * t;
}

inline Vec3 ClampToAABB(Vec3 point, const AABB& box) {
    return {std::clamp(point.x, box.min.x, box.max.x),
            std::clamp(point.y, box.min.y, box.max.y),
            std::clamp(point.z, box.min.z, box.max.z)};
}

} // namespace detail

inline CapsuleResult ResolveCapsule(const std::vector<Collider>& colliders,
                                    Vec3 capsuleBottom, float capsuleHeight,
                                    float capsuleRadius, Vec3 velocity) {
    CapsuleResult result;
    result.position = capsuleBottom;
    result.velocity = velocity;
    result.grounded = false;

    const float innerBottom = capsuleRadius;
    float innerTop = capsuleHeight - capsuleRadius;
    if (innerTop < innerBottom) {
        innerTop = innerBottom;
    }

    // The push order (colliders in list order, four passes) is part of the
    // shared determinism contract; do not reorder.
    for (int iter = 0; iter < 4; ++iter) {
        bool anyCollision = false;

        for (const Collider& collider : colliders) {
            const AABB& box = collider.box;

            const Vec3 segA = {result.position.x, result.position.y + innerBottom,
                               result.position.z};
            const Vec3 segB = {result.position.x, result.position.y + innerTop,
                               result.position.z};

            Vec3 closestOnSeg = detail::ClosestPointOnSegment(
                segA, segB, detail::ClampToAABB(segA, box));
            Vec3 closestOnAABB = detail::ClampToAABB(closestOnSeg, box);
            closestOnSeg = detail::ClosestPointOnSegment(segA, segB, closestOnAABB);
            closestOnAABB = detail::ClampToAABB(closestOnSeg, box);

            const float dx = closestOnSeg.x - closestOnAABB.x;
            const float dy = closestOnSeg.y - closestOnAABB.y;
            const float dz = closestOnSeg.z - closestOnAABB.z;
            const float distSq = dx * dx + dy * dy + dz * dz;

            if (distSq > capsuleRadius * capsuleRadius) {
                continue;
            }

            const float dist = sqrtf(distSq);
            float nx, ny, nz;

            if (dist > 1e-6f) {
                nx = dx / dist;
                ny = dy / dist;
                nz = dz / dist;
            } else {
                // Segment point lies inside the box: exit along the axis of
                // least overlap.
                const float cx = (box.min.x + box.max.x) * 0.5f;
                const float cy = (box.min.y + box.max.y) * 0.5f;
                const float cz = (box.min.z + box.max.z) * 0.5f;
                const float hx = (box.max.x - box.min.x) * 0.5f;
                const float hy = (box.max.y - box.min.y) * 0.5f;
                const float hz = (box.max.z - box.min.z) * 0.5f;

                const float relX = closestOnSeg.x - cx;
                const float relY = closestOnSeg.y - cy;
                const float relZ = closestOnSeg.z - cz;

                const float overlapX = hx + capsuleRadius - fabsf(relX);
                const float overlapY = hy + capsuleRadius - fabsf(relY);
                const float overlapZ = hz + capsuleRadius - fabsf(relZ);

                nx = ny = nz = 0.0f;
                if (overlapX <= overlapY && overlapX <= overlapZ) {
                    nx = (relX >= 0.0f) ? 1.0f : -1.0f;
                } else if (overlapY <= overlapX && overlapY <= overlapZ) {
                    ny = (relY >= 0.0f) ? 1.0f : -1.0f;
                } else {
                    nz = (relZ >= 0.0f) ? 1.0f : -1.0f;
                }
            }

            const float penetration = capsuleRadius - dist;

            result.position.x += nx * penetration;
            result.position.y += ny * penetration;
            result.position.z += nz * penetration;

            const float velDotN = result.velocity.x * nx + result.velocity.y * ny +
                                  result.velocity.z * nz;
            if (velDotN < 0.0f) {
                result.velocity.x -= velDotN * nx;
                result.velocity.y -= velDotN * ny;
                result.velocity.z -= velDotN * nz;
            }

            if (collider.isGround && ny > PhysicsConfig::GROUND_NORMAL_THRESHOLD) {
                result.grounded = true;
            }

            anyCollision = true;
        }

        if (!anyCollision) {
            break;
        }
    }

    return result;
}

} // namespace sim
