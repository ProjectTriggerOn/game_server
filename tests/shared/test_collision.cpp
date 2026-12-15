#include <cstdint>
#include <cstring>
#include <vector>

#include "../test_util.h"
#include "sim_collision.h"

namespace {

sim::Collider MakeBox(sim::Vec3 min, sim::Vec3 max, bool isGround) {
  return sim::Collider{{min, max}, isGround};
}

bool BitsEqual(float value, uint32_t bits) {
  uint32_t actual = 0;
  std::memcpy(&actual, &value, sizeof(actual));
  return actual == bits;
}

} // namespace

TEST(capsule_rests_on_ground) {   // floor box y in [-1,0], isGround
  const std::vector<sim::Collider> floor = {
      MakeBox({-10.0f, -1.0f, -10.0f}, {10.0f, 0.0f, 10.0f}, true)};
  auto r = sim::ResolveCapsule(floor, {0.0f, -0.05f, 0.0f}, 1.6f, 0.3f,
                               {0.0f, -1.0f, 0.0f});
  CHECK(r.grounded);
  CHECK_NEAR(r.position.y, 0.0f, 1e-4f);
  CHECK(r.velocity.y >= 0.0f);
}

TEST(capsule_pushed_out_of_wall) { // wall box x in [1,2], capsule at x=0.8
  const std::vector<sim::Collider> wall = {
      MakeBox({1.0f, -1.0f, -10.0f}, {2.0f, 3.0f, 10.0f}, false)};
  auto r = sim::ResolveCapsule(wall, {0.8f, 0.0f, 0.0f}, 1.6f, 0.3f,
                               {1.0f, 0.0f, 0.0f});
  CHECK_NEAR(r.position.x, 0.7f, 1e-4f);
  CHECK(r.velocity.x <= 0.0f);
  CHECK(!r.grounded);
}

TEST(capsule_without_colliders_keeps_pose) {
  const std::vector<sim::Collider> none;
  auto r = sim::ResolveCapsule(none, {1.0f, 2.0f, 3.0f}, 1.6f, 0.3f,
                               {0.5f, -2.0f, 0.0f});
  CHECK_EQ(r.position.x, 1.0f);
  CHECK_EQ(r.position.y, 2.0f);
  CHECK_EQ(r.position.z, 3.0f);
  CHECK_EQ(r.velocity.x, 0.5f);
  CHECK_EQ(r.velocity.y, -2.0f);
  CHECK(!r.grounded);
}

TEST(capsule_already_resting_stays_grounded) {
  const std::vector<sim::Collider> floor = {
      MakeBox({-10.0f, -1.0f, -10.0f}, {10.0f, 0.0f, 10.0f}, true)};
  auto r = sim::ResolveCapsule(floor, {0.0f, 0.0f, 0.0f}, 1.6f, 0.3f, {0.0f, 0.0f, 0.0f});
  CHECK(r.grounded);
  CHECK_EQ(r.position.y, 0.0f);
}

TEST(capsule_corner_pushes_both_axes) {
  const std::vector<sim::Collider> corner = {
      MakeBox({-10.0f, -1.0f, -10.0f}, {10.0f, 0.0f, 10.0f}, true),
      MakeBox({1.0f, -1.0f, -10.0f}, {2.0f, 3.0f, 10.0f}, false)};
  auto r = sim::ResolveCapsule(corner, {0.9f, -0.02f, 0.0f}, 1.6f, 0.3f,
                               {1.0f, -1.0f, 0.0f});
  CHECK_NEAR(r.position.x, 0.7f, 1e-4f);
  CHECK_NEAR(r.position.y, 0.0f, 1e-4f);
  CHECK(r.grounded);
  CHECK_NEAR(r.velocity.x, 0.0f, 1e-4f);
  CHECK_NEAR(r.velocity.y, 0.0f, 1e-4f);
}

TEST(grounded_requires_steep_normal) { // isGround collider touched from the side
  const std::vector<sim::Collider> wall = {
      MakeBox({1.0f, -1.0f, -10.0f}, {2.0f, 3.0f, 10.0f}, true)};
  auto r = sim::ResolveCapsule(wall, {0.8f, 0.0f, 0.0f}, 1.6f, 0.3f,
                               {1.0f, 0.0f, 0.0f});
  CHECK(!r.grounded);
}

TEST(capsule_deep_overlap_uses_min_axis) {
  const std::vector<sim::Collider> floor = {
      MakeBox({-10.0f, -1.0f, -10.0f}, {10.0f, 0.0f, 10.0f}, true)};
  auto r = sim::ResolveCapsule(floor, {0.0f, -0.5f, 0.0f}, 1.6f, 0.3f,
                               {0.0f, -1.0f, 0.0f});
  CHECK(r.grounded);
  CHECK_NEAR(r.position.x, 0.0f, 1e-4f);
  CHECK_NEAR(r.position.y, 0.0f, 1e-4f);
  CHECK_NEAR(r.position.z, 0.0f, 1e-4f);
}

TEST(capsule_squeeze_depends_on_collider_order) {
  // Inner faces 0.5 m apart vs a 0.6 m capsule: each pass ends on the wall
  // pushed last, so the collider order is observable in the result.
  const std::vector<sim::Collider> leftWallFirst = {
      MakeBox({-2.0f, -1.0f, -1.0f}, {-0.25f, 3.0f, 1.0f}, false),
      MakeBox({0.25f, -1.0f, -1.0f}, {2.0f, 3.0f, 1.0f}, false)};
  const std::vector<sim::Collider> rightWallFirst = {
      MakeBox({0.25f, -1.0f, -1.0f}, {2.0f, 3.0f, 1.0f}, false),
      MakeBox({-2.0f, -1.0f, -1.0f}, {-0.25f, 3.0f, 1.0f}, false)};

  const auto leftFirst = sim::ResolveCapsule(leftWallFirst, {0.0f, 0.0f, 0.0f}, 1.6f,
                                             0.3f, {0.0f, 0.0f, 0.0f});
  const auto rightFirst = sim::ResolveCapsule(rightWallFirst, {0.0f, 0.0f, 0.0f}, 1.6f,
                                              0.3f, {0.0f, 0.0f, 0.0f});

  // v1 ServerCollision::ResolveCapsule gives -0.0500000119f / +0.0500000119f
  // (bits 0xBD4CCCD0 / 0x3D4CCCD0); pin those exact bits.
  CHECK(BitsEqual(leftFirst.position.x, 0xBD4CCCD0u));
  CHECK(BitsEqual(rightFirst.position.x, 0x3D4CCCD0u));
  CHECK(leftFirst.position.x != rightFirst.position.x);
  CHECK_EQ(leftFirst.position.y, 0.0f);
  CHECK_EQ(leftFirst.position.z, 0.0f);
  CHECK_EQ(leftFirst.velocity.x, 0.0f);
  CHECK(!leftFirst.grounded);
  CHECK(!rightFirst.grounded);
}
