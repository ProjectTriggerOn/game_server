// Cross-compiler determinism digest of the shared simulation. g++ and MSVC
// must produce byte-identical files; the first differing block points at a
// divergence inside Shared/. --dump-from prints per-tick rows to find the tick.

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "../map_io.h"
#include "../sim_collision.h"
#include "../sim_config.h"
#include "../sim_math.h"
#include "../sim_player.h"
#include "../sim_types.h"

namespace {

constexpr uint32_t kRunTicks = 20000;
constexpr uint32_t kBlockTicks = 500;
constexpr uint32_t kRespawnTicks = 4000;
constexpr uint32_t kEmptyRunTicks = 2000;
constexpr uint32_t kFrozenStart = 1000;
constexpr uint32_t kFrozenTicks = 128;
// Late enough that a life can burn its magazine and reserve first, so the
// dry-fire probe sees a genuinely empty weapon before this revive refills it.
constexpr uint32_t kDeadStart = 3500;
constexpr uint32_t kDeadTicks = 128;
constexpr uint32_t kInspectTick = 120;

constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;

struct Hasher {
  uint64_t value = kFnvOffset;

  void Byte(uint8_t byte) {
    value ^= static_cast<uint64_t>(byte);
    value *= kFnvPrime;
  }
  void U8(uint8_t byte) { Byte(byte); }
  void U16(uint16_t word) {
    for (int i = 0; i < 2; ++i) {
      Byte(static_cast<uint8_t>(word >> (8 * i)));
    }
  }
  void U32(uint32_t word) {
    for (int i = 0; i < 4; ++i) {
      Byte(static_cast<uint8_t>(word >> (8 * i)));
    }
  }
  void Flag(bool flag) { Byte(static_cast<uint8_t>(flag ? 1 : 0)); }
  void Float(float number) {
    uint32_t bits = 0;
    std::memcpy(&bits, &number, sizeof(bits));
    U32(bits);
  }
};

void HashState(Hasher& hash, const sim::PlayerSimState& state) {
  hash.Float(state.position.x);
  hash.Float(state.position.y);
  hash.Float(state.position.z);
  hash.Float(state.velocity.x);
  hash.Float(state.velocity.y);
  hash.Float(state.velocity.z);
  hash.Float(state.yaw);
  hash.Float(state.pitch);
  hash.U32(state.flags);
  hash.Float(state.fireCooldown);
  hash.U16(state.fireCounter);
  hash.U16(state.reloadTicksLeft);
  hash.U8(state.ammo);
  hash.U8(state.ammoReserve);
  hash.U8(state.health);
  hash.U8(state.jumpBufferTicks);
  hash.Float(state.recoil.punchPitch);
  hash.Float(state.recoil.punchYaw);
  hash.Float(state.recoil.shotKickPitch);
  hash.Float(state.recoil.shotKickYaw);
  hash.Float(state.recoil.bloomDeg);
  hash.U8(state.recoil.ticksSinceShot);
}

void HashEvents(Hasher& hash, const sim::StepEvents& events) {
  hash.Flag(events.fired);
  hash.Flag(events.reloadStarted);
  hash.Flag(events.reloadFinished);
  hash.Flag(events.jumped);
  hash.Flag(events.landed);
  hash.Flag(events.dryFire);
}

void HashTick(Hasher& hash, uint32_t tick, const sim::PlayerSimState& state,
              const sim::StepEvents& events, const sim::ShotRay& shot) {
  hash.U32(tick);
  HashState(hash, state);
  HashEvents(hash, events);
  // ComputeShotRay is only valid right after the step that fired.
  if (events.fired) {
    hash.Float(shot.origin.x);
    hash.Float(shot.origin.y);
    hash.Float(shot.origin.z);
    hash.Float(shot.dir.x);
    hash.Float(shot.dir.y);
    hash.Float(shot.dir.z);
  }
}

uint8_t TeamForTick(uint32_t tick) {
  return static_cast<uint8_t>((tick / kRespawnTicks) % 2u == 0u
                                  ? PlayerTeam::RED
                                  : PlayerTeam::BLUE);
}

InputCmd ScriptCommand(uint32_t tick, const sim::PlayerSimState& state) {
  InputCmd cmd{};
  cmd.tick = tick;
  cmd.yaw = 0.01f * static_cast<float>(tick);
  cmd.pitch = 1.2f * sim::Sin(0.0025f * static_cast<float>(tick));

  // Every 400 ticks: strafe left, strafe right with ADS, sprint with a jump
  // pulse, stop.
  const uint32_t phase = (tick % 400) / 100;
  if (phase == 0) {
    cmd.moveX = -1.0f;
  } else if (phase == 1) {
    cmd.moveX = 1.0f;
    cmd.held |= InputButtons::ADS;
  } else if (phase == 2) {
    cmd.moveY = 1.0f;
    cmd.held |= InputButtons::SPRINT;
  }

  if (tick % 120 < 40) {
    cmd.held |= InputButtons::FIRE;
  }
  // FIRE is a continuous hold; RELOAD, INSPECT and JUMP are the other press
  // edges. A press during a live reload would cancel it, so the only extra
  // FIRE press is the dry-fire probe below.
  if (tick % 900 == 0) {
    cmd.pressed |= InputButtons::RELOAD;
  }
  if (tick % kRespawnTicks == kInspectTick) {
    cmd.pressed |= InputButtons::INSPECT;
  }
  if (phase == 2 && tick % 50 == 0) {
    cmd.pressed |= InputButtons::JUMP;
  }
  // A FIRE press with no rounds anywhere is the only way to reach dryFire.
  if (state.ammo == 0 && state.ammoReserve == 0 && tick % 8 == 0) {
    cmd.pressed |= InputButtons::FIRE;
  }
  return cmd;
}

// Server-owned flags and the respawn hooks cannot come from the input stream;
// both the hashing and the dump loop must run this exact sequence.
sim::StepEvents StepScripted(uint32_t tick, sim::PlayerSimState& state,
                             const std::vector<sim::Collider>& world,
                             const sim::Vec3& spawn_position, float spawn_yaw,
                             sim::ShotRay& shot) {
  const uint32_t life_tick = tick % kRespawnTicks;
  if (tick != 0 && life_tick == 0) {
    sim::Respawn(state, spawn_position, spawn_yaw);
  }
  if (life_tick == kFrozenStart) {
    state.flags |= NetStateFlags::IS_FROZEN;
  } else if (life_tick == kFrozenStart + kFrozenTicks) {
    state.flags &= ~NetStateFlags::IS_FROZEN;
  }
  if (life_tick == kDeadStart) {
    state.flags |= NetStateFlags::IS_DEAD;
  } else if (life_tick == kDeadStart + kDeadTicks) {
    sim::Respawn(state, spawn_position, spawn_yaw);
  }

  const uint8_t team = TeamForTick(tick);
  const sim::StepEvents events =
      sim::StepPlayer(state, ScriptCommand(tick, state), team, world);
  shot = events.fired ? sim::ComputeShotRay(state, team) : sim::ShotRay{};
  return events;
}

uint32_t FloatBits(float number) {
  uint32_t bits = 0;
  std::memcpy(&bits, &number, sizeof(bits));
  return bits;
}

void WriteDumpRow(FILE* out, uint32_t tick, const sim::PlayerSimState& state,
                  const sim::StepEvents& events, const sim::ShotRay& shot) {
  std::fprintf(out, "%u %08x %08x %08x %08x %08x %08x %u %u %08x",
               static_cast<unsigned>(tick),
               static_cast<unsigned>(FloatBits(state.position.x)),
               static_cast<unsigned>(FloatBits(state.position.y)),
               static_cast<unsigned>(FloatBits(state.position.z)),
               static_cast<unsigned>(FloatBits(state.velocity.x)),
               static_cast<unsigned>(FloatBits(state.velocity.y)),
               static_cast<unsigned>(FloatBits(state.velocity.z)),
               static_cast<unsigned>(state.fireCounter),
               static_cast<unsigned>(state.ammo),
               static_cast<unsigned>(FloatBits(state.recoil.punchPitch)));
  if (events.fired) {
    std::fprintf(out, " %08x %08x %08x\n",
                 static_cast<unsigned>(FloatBits(shot.dir.x)),
                 static_cast<unsigned>(FloatBits(shot.dir.y)),
                 static_cast<unsigned>(FloatBits(shot.dir.z)));
  } else {
    std::fprintf(out, " -------- -------- --------\n");
  }
}

void Usage() {
  std::fprintf(stderr,
               "usage: sim_digest <map> --out <path> "
               "[--dump-from <tick> --count <ticks>]\n");
}

bool ParseU32(const char* text, uint32_t& out) {
  char* end = nullptr;
  errno = 0;
  const unsigned long long parsed = std::strtoull(text, &end, 10);
  if (errno != 0 || end == text || *end != '\0' || parsed > 0xFFFFFFFFull) {
    return false;
  }
  out = static_cast<uint32_t>(parsed);
  return true;
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 4) {
    Usage();
    return 2;
  }

  const char* map_path = argv[1];
  const char* out_path = nullptr;
  bool dump = false;
  bool have_count = false;
  uint32_t dump_from = 0;
  uint32_t dump_count = 0;

  for (int i = 2; i < argc; ++i) {
    if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
      out_path = argv[++i];
    } else if (std::strcmp(argv[i], "--dump-from") == 0 && i + 1 < argc) {
      dump = true;
      if (!ParseU32(argv[++i], dump_from)) {
        Usage();
        return 2;
      }
    } else if (std::strcmp(argv[i], "--count") == 0 && i + 1 < argc) {
      have_count = true;
      if (!ParseU32(argv[++i], dump_count)) {
        Usage();
        return 2;
      }
    } else {
      Usage();
      return 2;
    }
  }

  if (out_path == nullptr || dump != have_count) {
    Usage();
    return 2;
  }
  if (dump && (dump_count == 0 || dump_from >= kRunTicks ||
               dump_count > kRunTicks - dump_from)) {
    std::fprintf(stderr, "sim_digest: dump range must stay inside [0, %u)\n",
                 static_cast<unsigned>(kRunTicks));
    return 2;
  }

  mapio::MapData map;
  if (!mapio::Read(map_path, map)) {
    std::fprintf(stderr, "sim_digest: cannot read map '%s'\n", map_path);
    return 1;
  }

  const mapio::MapSpawn* red_spawn = nullptr;
  for (const mapio::MapSpawn& spawn : map.spawns) {
    if (spawn.team == mapio::TEAM_RED) {
      red_spawn = &spawn;
      break;
    }
  }
  if (red_spawn == nullptr) {
    std::fprintf(stderr, "sim_digest: map '%s' has no RED spawn\n", map_path);
    return 1;
  }

  const sim::Vec3 spawn_position = {red_spawn->x, red_spawn->y, red_spawn->z};
  const float spawn_yaw = red_spawn->yaw;
  sim::PlayerSimState state = sim::SpawnState(spawn_position, spawn_yaw);
  const std::vector<sim::Collider> world = sim::CollidersFromMap(map);

  // A fresh checkout has no build/ yet, and --out usually points inside it.
  const std::filesystem::path out_dir = std::filesystem::path(out_path).parent_path();
  if (!out_dir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    if (ec) {
      const std::string dir = out_dir.string();
      std::fprintf(stderr, "sim_digest: cannot create '%s': %s\n", dir.c_str(),
                   ec.message().c_str());
      return 1;
    }
  }

  FILE* out = mapio::OpenFile(out_path, "wb");
  if (out == nullptr) {
    std::fprintf(stderr, "sim_digest: cannot open '%s' for writing\n", out_path);
    return 1;
  }

  if (dump) {
    const uint32_t dump_end = dump_from + dump_count;
    for (uint32_t tick = 0; tick < dump_end; ++tick) {
      sim::ShotRay shot{};
      const sim::StepEvents events = StepScripted(
          tick, state, world, spawn_position, spawn_yaw, shot);
      if (tick >= dump_from) {
        WriteDumpRow(out, tick, state, events, shot);
      }
    }
  } else {
    Hasher block;
    Hasher total;
    for (uint32_t tick = 0; tick < kRunTicks; ++tick) {
      sim::ShotRay shot{};
      const sim::StepEvents events = StepScripted(
          tick, state, world, spawn_position, spawn_yaw, shot);
      HashTick(block, tick, state, events, shot);
      HashTick(total, tick, state, events, shot);
      if ((tick + 1) % kBlockTicks == 0) {
        std::fprintf(out, "%u %016llx\n",
                     static_cast<unsigned>(tick + 1 - kBlockTicks),
                     static_cast<unsigned long long>(block.value));
        block = Hasher{};
      }
    }

    // Empty world: exercises StepPlayer's floor fallback. Its own ticks and
    // block lines, but the same continuous total stream.
    sim::PlayerSimState empty_state = sim::SpawnState(spawn_position, spawn_yaw);
    const std::vector<sim::Collider> empty_world;
    Hasher empty_block;
    for (uint32_t tick = 0; tick < kEmptyRunTicks; ++tick) {
      sim::ShotRay shot{};
      const sim::StepEvents events = StepScripted(
          tick, empty_state, empty_world, spawn_position, spawn_yaw, shot);
      HashTick(empty_block, tick, empty_state, events, shot);
      HashTick(total, tick, empty_state, events, shot);
      if ((tick + 1) % kBlockTicks == 0) {
        std::fprintf(out, "empty %u %016llx\n",
                     static_cast<unsigned>(tick + 1 - kBlockTicks),
                     static_cast<unsigned long long>(empty_block.value));
        empty_block = Hasher{};
      }
    }
    std::fprintf(out, "total %016llx\n",
                 static_cast<unsigned long long>(total.value));
  }

  return std::fclose(out) == 0 ? 0 : 1;
}
