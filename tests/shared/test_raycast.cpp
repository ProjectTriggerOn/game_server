#include <cfloat>
#include <vector>

#include "../test_util.h"
#include "sim_raycast.h"

namespace {

sim::Collider MakeBox(sim::Vec3 min, sim::Vec3 max, bool isGround) {
  return sim::Collider{{min, max}, isGround};
}

} // namespace

TEST(ray_hits_capsule_front) {
  float t = -1.0f;
  CHECK(sim::RayCapsule({0.0f, 1.0f, -5.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f},
                        1.6f, 0.3f, t));
  CHECK_NEAR(t, 4.7f, 1e-4f);
}

TEST(ray_hits_capsule_top_cap) {
  // Down the axis: top sphere centre y = 1.6 - 0.3 = 1.3, so the cap surface is
  // at y = 1.3 + 0.3 = 1.6 and t = 3 - 1.6 = 1.4.
  float t = -1.0f;
  CHECK(sim::RayCapsule({0.0f, 3.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 0.0f},
                        1.6f, 0.3f, t));
  CHECK_NEAR(t, 1.4f, 1e-4f);
}

TEST(ray_misses_capsule_beside) {
  float t = -1.0f;
  CHECK(!sim::RayCapsule({1.0f, 1.0f, -5.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f},
                         1.6f, 0.3f, t));
}

TEST(ray_misses_capsule_behind) {
  float t = -1.0f;
  CHECK(!sim::RayCapsule({0.0f, 1.0f, 5.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f},
                         1.6f, 0.3f, t));
}

TEST(ray_capsule_honours_max_range) {
  float t = -1.0f;
  CHECK(!sim::RayCapsule({0.0f, 1.0f, -5.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f},
                         1.6f, 0.3f, t, 4.0f));
  CHECK(sim::RayCapsule({0.0f, 1.0f, -5.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f},
                        1.6f, 0.3f, t, 5.0f));
  CHECK_NEAR(t, 4.7f, 1e-4f);
}

TEST(ray_aabb_entry) {
  float t = -1.0f;
  CHECK(sim::RayAABB({0.0f, 0.5f, -5.0f}, {0.0f, 0.0f, 1.0f},
                     {{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, t));
  CHECK_NEAR(t, 4.0f, 1e-5f);
}

TEST(ray_aabb_parallel_miss) {
  float t = -1.0f;
  CHECK(!sim::RayAABB({2.0f, 0.5f, -5.0f}, {0.0f, 0.0f, 1.0f},
                      {{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, t));
}

TEST(ray_aabb_honours_max_range) {
  float t = -1.0f;
  CHECK(!sim::RayAABB({0.0f, 0.5f, -5.0f}, {0.0f, 0.0f, 1.0f},
                      {{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, t, 3.9f));
}

TEST(ray_aabb_origin_inside_returns_zero) {
  float t = -1.0f;
  CHECK(sim::RayAABB({0.0f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f},
                     {{-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, t));
  CHECK_EQ(t, 0.0f);
}

TEST(raycast_world_nearest) {
  const std::vector<sim::Collider> twoBoxes = {
      MakeBox({-1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 2.0f}, false),     // entry t=5
      MakeBox({-1.0f, 0.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, false)};   // entry t=4
  CHECK_NEAR(sim::RaycastWorld(twoBoxes, {0.0f, 0.5f, -5.0f}, {0.0f, 0.0f, 1.0f}),
             4.0f, 1e-5f);
}

TEST(raycast_world_no_hit_is_flt_max) {
  const std::vector<sim::Collider> none;
  CHECK(sim::RaycastWorld(none, {0.0f, 0.5f, -5.0f}, {0.0f, 0.0f, 1.0f}) == FLT_MAX);
}

TEST(direction_yaw0_is_plus_z) {
  auto d = sim::DirectionFromYawPitch(0.0f, 0.0f);
  CHECK_NEAR(d.x, 0.0f, 1e-6f);
  CHECK_NEAR(d.y, 0.0f, 1e-6f);
  CHECK_NEAR(d.z, 1.0f, 1e-6f);
}

TEST(direction_quarter_turns_use_sim_trig) {
  auto right = sim::DirectionFromYawPitch(sim::PI * 0.5f, 0.0f);
  CHECK_NEAR(right.x, 1.0f, 1e-5f);
  CHECK_NEAR(right.z, 0.0f, 1e-5f);
  auto back = sim::DirectionFromYawPitch(sim::PI, 0.0f);
  CHECK_NEAR(back.x, 0.0f, 1e-5f);
  CHECK_NEAR(back.z, -1.0f, 1e-5f);
}

TEST(direction_pitch_up_is_plus_y) {
  auto up = sim::DirectionFromYawPitch(0.0f, sim::PI * 0.5f);
  CHECK_NEAR(up.x, 0.0f, 1e-5f);
  CHECK_NEAR(up.y, 1.0f, 1e-5f);
  CHECK_NEAR(up.z, 0.0f, 1e-5f);
}
