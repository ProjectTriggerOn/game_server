#pragma once

#include <cfloat>
#include <cmath>
#include <vector>

#include "sim_collision.h"
#include "sim_math.h"

namespace sim {

namespace detail {

inline bool RaySphere(Vec3 origin, Vec3 dir, Vec3 center, float radius, float& outT) {
    const Vec3 oc = origin - center;
    const float a = Dot(dir, dir);
    const float h = Dot(oc, dir);
    const float c = Dot(oc, oc) - radius * radius;
    const float disc = h * h - a * c;
    if (disc < 0.0f) {
        return false;
    }
    const float sqrtDisc = sqrtf(disc);
    float t = (-h - sqrtDisc) / a;
    if (t < 0.0f) {
        t = (-h + sqrtDisc) / a;
    }
    if (t < 0.0f) {
        return false;
    }
    outT = t;
    return true;
}

} // namespace detail

// Closest hit among the infinite cylinder clamped to the capsule segment and
// the two end spheres.
inline bool RayCapsule(Vec3 origin, Vec3 dir, Vec3 capBottom, float capHeight,
                       float capRadius, float& outT, float maxRange = 200.0f) {
    const Vec3 segA = {capBottom.x, capBottom.y + capRadius, capBottom.z};
    const Vec3 segB = {capBottom.x, capBottom.y + capHeight - capRadius, capBottom.z};
    const Vec3 segDir = segB - segA;
    const float segLenSq = Dot(segDir, segDir);

    float bestT = maxRange + 1.0f;
    bool hasHit = false;

    if (segLenSq > 1e-8f) {
        const float segLen = sqrtf(segLenSq);
        const Vec3 axis = segDir * (1.0f / segLen);
        const Vec3 oc = origin - segA;

        const float dDotAxis = Dot(dir, axis);
        const float ocDotAxis = Dot(oc, axis);

        const Vec3 dPerp = dir - axis * dDotAxis;
        const Vec3 ocPerp = oc - axis * ocDotAxis;

        const float a = Dot(dPerp, dPerp);
        const float b = Dot(dPerp, ocPerp);
        const float c = Dot(ocPerp, ocPerp) - capRadius * capRadius;

        const float disc = b * b - a * c;
        if (disc >= 0.0f && a > 1e-8f) {
            const float sqrtDisc = sqrtf(disc);
            float t = (-b - sqrtDisc) / a;
            if (t < 0.0f) {
                t = (-b + sqrtDisc) / a;
            }

            if (t >= 0.0f && t <= maxRange) {
                const float hitOnAxis = ocDotAxis + t * dDotAxis;
                if (hitOnAxis >= 0.0f && hitOnAxis <= segLen) {
                    bestT = t;
                    hasHit = true;
                }
            }
        }
    }

    float tSphere = 0.0f;
    if (detail::RaySphere(origin, dir, segA, capRadius, tSphere) &&
        tSphere <= maxRange && tSphere < bestT) {
        bestT = tSphere;
        hasHit = true;
    }
    if (detail::RaySphere(origin, dir, segB, capRadius, tSphere) &&
        tSphere <= maxRange && tSphere < bestT) {
        bestT = tSphere;
        hasHit = true;
    }

    if (hasHit) {
        outT = bestT;
        return true;
    }
    return false;
}

inline Vec3 DirectionFromYawPitch(float yaw, float pitch) {
    const float cosPitch = Cos(pitch);
    return {Sin(yaw) * cosPitch, Sin(pitch), Cos(yaw) * cosPitch};
}

inline bool RayAABB(Vec3 origin, Vec3 dir, const AABB& box, float& outT,
                    float maxRange = 200.0f) {
    float tMin = 0.0f;
    float tMax = maxRange;

    // The explicit zero test lets MSVC prove the else-branch divisor nonzero
    // (/W4 C4723); |dir.x| < 1e-8f already covers zero.
    if (dir.x == 0.0f || fabsf(dir.x) < 1e-8f) {
        if (origin.x < box.min.x || origin.x > box.max.x) {
            return false;
        }
    } else {
        const float invD = 1.0f / dir.x;
        float t1 = (box.min.x - origin.x) * invD;
        float t2 = (box.max.x - origin.x) * invD;
        if (t1 > t2) {
            const float tmp = t1;
            t1 = t2;
            t2 = tmp;
        }
        if (t1 > tMin) {
            tMin = t1;
        }
        if (t2 < tMax) {
            tMax = t2;
        }
        if (tMin > tMax) {
            return false;
        }
    }

    if (dir.y == 0.0f || fabsf(dir.y) < 1e-8f) {
        if (origin.y < box.min.y || origin.y > box.max.y) {
            return false;
        }
    } else {
        const float invD = 1.0f / dir.y;
        float t1 = (box.min.y - origin.y) * invD;
        float t2 = (box.max.y - origin.y) * invD;
        if (t1 > t2) {
            const float tmp = t1;
            t1 = t2;
            t2 = tmp;
        }
        if (t1 > tMin) {
            tMin = t1;
        }
        if (t2 < tMax) {
            tMax = t2;
        }
        if (tMin > tMax) {
            return false;
        }
    }

    if (dir.z == 0.0f || fabsf(dir.z) < 1e-8f) {
        if (origin.z < box.min.z || origin.z > box.max.z) {
            return false;
        }
    } else {
        const float invD = 1.0f / dir.z;
        float t1 = (box.min.z - origin.z) * invD;
        float t2 = (box.max.z - origin.z) * invD;
        if (t1 > t2) {
            const float tmp = t1;
            t1 = t2;
            t2 = tmp;
        }
        if (t1 > tMin) {
            tMin = t1;
        }
        if (t2 < tMax) {
            tMax = t2;
        }
        if (tMin > tMax) {
            return false;
        }
    }

    outT = tMin;
    return true;
}

// Nearest map hit along the ray; FLT_MAX means the ray is clear.
inline float RaycastWorld(const std::vector<Collider>& colliders, Vec3 origin, Vec3 dir) {
    float closest = FLT_MAX;

    for (const Collider& collider : colliders) {
        float t = 0.0f;
        if (RayAABB(origin, dir, collider.box, t) && t < closest) {
            closest = t;
        }
    }
    return closest;
}

} // namespace sim
