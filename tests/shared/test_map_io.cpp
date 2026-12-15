#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../test_util.h"
#include "map_io.h"
#include "sim_collision.h"

namespace {

// Tests write under build/ (created by both build systems), never the repo root.
const char* const kBadThumbnailMap = "build/test_map_io_bad_thumbnail.map";
const char* const kTruncatedMap = "build/test_map_io_truncated.map";

// MapHeader field offsets.
constexpr std::size_t kVisualOffsetField = 20;
constexpr std::size_t kVisualSizeField = 24;
constexpr std::size_t kThumbnailOffsetField = 28;
constexpr std::size_t kThumbnailSizeField = 32;

bool ReadBytes(const char* path, std::vector<uint8_t>& bytes) {
  FILE* file = mapio::OpenFile(path, "rb");
  if (file == nullptr) {
    return false;
  }
  std::fseek(file, 0, SEEK_END);
  const long size = std::ftell(file);
  std::fseek(file, 0, SEEK_SET);
  if (size < 0) {
    std::fclose(file);
    return false;
  }
  bytes.resize(static_cast<std::size_t>(size));
  const bool ok =
      bytes.empty() || std::fread(bytes.data(), bytes.size(), 1, file) == 1;
  std::fclose(file);
  return ok;
}

bool WriteBytes(const char* path, const std::vector<uint8_t>& bytes) {
  FILE* file = mapio::OpenFile(path, "wb");
  if (file == nullptr) {
    return false;
  }
  const bool ok =
      bytes.empty() || std::fwrite(bytes.data(), bytes.size(), 1, file) == 1;
  std::fclose(file);
  return ok;
}

void PatchU32(std::vector<uint8_t>& bytes, std::size_t offset, uint32_t value) {
  std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

bool SameMapData(const mapio::MapData& a, const mapio::MapData& b) {
  if (std::memcmp(a.name, b.name, sizeof(a.name)) != 0 ||
      std::memcmp(a.author, b.author, sizeof(a.author)) != 0) {
    return false;
  }
  if (a.colliders.size() != b.colliders.size() ||
      (!a.colliders.empty() &&
       std::memcmp(a.colliders.data(), b.colliders.data(),
                   a.colliders.size() * sizeof(mapio::MapAABB)) != 0)) {
    return false;
  }
  if (a.spawns.size() != b.spawns.size() ||
      (!a.spawns.empty() &&
       std::memcmp(a.spawns.data(), b.spawns.data(),
                   a.spawns.size() * sizeof(mapio::MapSpawn)) != 0)) {
    return false;
  }
  if (a.models.size() != b.models.size() ||
      (!a.models.empty() &&
       std::memcmp(a.models.data(), b.models.data(),
                   a.models.size() * sizeof(mapio::MapModelRef)) != 0)) {
    return false;
  }
  if (a.lights.size() != b.lights.size() ||
      (!a.lights.empty() &&
       std::memcmp(a.lights.data(), b.lights.data(),
                   a.lights.size() * sizeof(mapio::MapLight)) != 0)) {
    return false;
  }
  if (std::memcmp(&a.env, &b.env, sizeof(a.env)) != 0) {
    return false;
  }
  return a.thumbnail == b.thumbnail;
}

} // namespace

TEST(map_io_reads_yard_collision_section) {
  mapio::MapData data;
  CHECK(mapio::Read("yard.map", data));
  CHECK(!data.colliders.empty());

  int red = 0;
  int blue = 0;
  for (const mapio::MapSpawn& spawn : data.spawns) {
    if (spawn.team == mapio::TEAM_RED) {
      ++red;
    } else if (spawn.team == mapio::TEAM_BLUE) {
      ++blue;
    }
  }
  CHECK(red >= 1);
  CHECK(blue >= 1);
}

TEST(map_io_missing_file_returns_false) {
  mapio::MapData data;
  CHECK(!mapio::Read("no_such_map_file.map", data));
}

TEST(map_io_failed_read_leaves_output_unchanged) {
  std::vector<uint8_t> bytes;
  CHECK(ReadBytes("yard.map", bytes));
  CHECK(bytes.size() > kVisualSizeField + sizeof(uint32_t));

  // A visual section whose count points at the last four bytes parses the
  // collision section and then fails, so a non-atomic Read would have
  // overwritten every earlier field by the time it returns false.
  const std::size_t visual_offset = bytes.size() - sizeof(uint32_t);
  PatchU32(bytes, kVisualOffsetField, static_cast<uint32_t>(visual_offset));
  PatchU32(bytes, kVisualSizeField, static_cast<uint32_t>(sizeof(uint32_t)));
  PatchU32(bytes, visual_offset, 1u); // modelCount = 1
  CHECK(WriteBytes(kTruncatedMap, bytes));

  mapio::MapData data;
  std::memcpy(data.name, "sentinel", 8);
  std::memcpy(data.author, "unchanged", 10);
  mapio::MapAABB box{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f,
                     static_cast<uint8_t>(1), {0, 0, 0}};
  data.colliders.push_back(box);
  mapio::MapSpawn spawn{};
  spawn.x = 9.0f;
  spawn.team = mapio::TEAM_BLUE;
  data.spawns.push_back(spawn);
  mapio::MapModelRef model{};
  model.asset[0] = 'x';
  data.models.push_back(model);
  mapio::MapLight light{};
  light.type = mapio::LIGHT_POINT;
  data.lights.push_back(light);
  data.env.fogStart = 3.0f;
  data.env.fogEnd = 44.0f;
  data.thumbnail.push_back(7);
  const mapio::MapData before = data;

  CHECK(!mapio::Read(kTruncatedMap, data));
  CHECK(SameMapData(data, before));

  std::remove(kTruncatedMap);
}

TEST(map_io_rejects_overflowing_thumbnail_range) {
  std::vector<uint8_t> bytes;
  CHECK(ReadBytes("yard.map", bytes));
  CHECK(bytes.size() > kThumbnailSizeField + sizeof(uint32_t));

  PatchU32(bytes, kThumbnailOffsetField, 0xFFFFFFF0u);
  PatchU32(bytes, kThumbnailSizeField, 0x20u);
  CHECK(WriteBytes(kBadThumbnailMap, bytes));

  mapio::MapData data;
  CHECK(!mapio::Read(kBadThumbnailMap, data));

  std::remove(kBadThumbnailMap);
}

TEST(colliders_from_map_keeps_map_order_and_flags) {
  mapio::MapData data;
  CHECK(mapio::Read("yard.map", data));

  const std::vector<sim::Collider> colliders = sim::CollidersFromMap(data);
  CHECK_EQ(colliders.size(), data.colliders.size());
  for (std::size_t i = 0; i < colliders.size(); ++i) {
    const mapio::MapAABB& source = data.colliders[i];
    CHECK_EQ(colliders[i].box.min.x, source.minX);
    CHECK_EQ(colliders[i].box.min.y, source.minY);
    CHECK_EQ(colliders[i].box.min.z, source.minZ);
    CHECK_EQ(colliders[i].box.max.x, source.maxX);
    CHECK_EQ(colliders[i].box.max.y, source.maxY);
    CHECK_EQ(colliders[i].box.max.z, source.maxZ);
    CHECK_EQ(colliders[i].isGround, source.isGround != 0);
  }
}
