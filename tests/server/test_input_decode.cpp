#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#include "../test_util.h"
#include "input_decode.h"
#include "protocol.h"
#include "server/input_buffer.h"
#include "sim_types.h"

// The wire layout the byte fixture below assumes. These live in the test, not
// in Shared/, so a field reorder fails here before it fails on the wire.
static_assert(offsetof(InputPacket, count) == 0, "InputPacket.count offset");
static_assert(offsetof(InputPacket, cmds) == 4, "InputPacket.cmds offset");
static_assert(offsetof(InputCmd, tick) == 0, "InputCmd.tick offset");
static_assert(offsetof(InputCmd, moveX) == 4, "InputCmd.moveX offset");
static_assert(offsetof(InputCmd, moveY) == 8, "InputCmd.moveY offset");
static_assert(offsetof(InputCmd, yaw) == 12, "InputCmd.yaw offset");
static_assert(offsetof(InputCmd, pitch) == 16, "InputCmd.pitch offset");
static_assert(offsetof(InputCmd, held) == 20, "InputCmd.held offset");
static_assert(offsetof(InputCmd, pressed) == 22, "InputCmd.pressed offset");
static_assert(offsetof(InputCmd, viewTick) == 24, "InputCmd.viewTick offset");
static_assert(offsetof(InputCmd, viewFrac) == 28, "InputCmd.viewFrac offset");
static_assert(sizeof(InputCmd) == 32, "InputCmd stride");
static_assert(sizeof(InputPacket) == 132, "InputPacket size");

namespace {

struct Bytes {
    uint8_t data[sizeof(InputPacket)];
};

InputPacket MakePacket(uint32_t firstTick) {
    InputPacket packet{};
    packet.count = INPUT_REDUNDANCY;
    for (uint8_t i = 0; i < INPUT_REDUNDANCY; ++i) {
        InputCmd& cmd = packet.cmds[i];
        cmd.tick = firstTick + i;
        cmd.moveX = 0.5f + static_cast<float>(i) * 0.125f;
        cmd.moveY = -0.25f - static_cast<float>(i) * 0.5f;
        cmd.yaw = 1.0f + static_cast<float>(i) * 0.25f;
        cmd.pitch = -0.5f + static_cast<float>(i) * 0.125f;
        cmd.viewTick = 100 + i;
        cmd.viewFrac = 0.25f * static_cast<float>(i);
        cmd.held = InputButtons::FIRE;
        cmd.pressed = InputButtons::JUMP;
    }
    return packet;
}

Bytes ToBytes(const InputPacket& packet) {
    Bytes bytes{};
    std::memcpy(bytes.data, &packet, sizeof(InputPacket));
    return bytes;
}

bool Decode(const Bytes& bytes, InputPacket& out) {
    return DecodeInputPacket(bytes.data, sizeof(bytes.data), out);
}

void PutU16(uint8_t* bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value & 0xFFu);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8);
}

void PutU32(uint8_t* bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value & 0xFFu);
    bytes[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    bytes[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24);
}

float FloatFromBits(uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// Exact IEEE-754 little-endian bit patterns, distinct per field per index.
constexpr uint32_t kMoveXBits[INPUT_REDUNDANCY] = {
    0x3F000000u, // 0.5
    0x3E800000u, // 0.25
    0x3F400000u, // 0.75
    0xBF000000u, // -0.5
};
constexpr uint32_t kMoveYBits[INPUT_REDUNDANCY] = {
    0xBE800000u, // -0.25
    0x3E000000u, // 0.125
    0xBF400000u, // -0.75
    0x3EC00000u, // 0.375
};
constexpr uint32_t kYawBits[INPUT_REDUNDANCY] = {
    0x3F800000u, // 1.0
    0x3FC00000u, // 1.5
    0xBF800000u, // -1.0
    0xBFC00000u, // -1.5
};
constexpr uint32_t kPitchBits[INPUT_REDUNDANCY] = {
    0xBF000000u, // -0.5
    0x3E800000u, // 0.25
    0xBE800000u, // -0.25
    0x3F000000u, // 0.5
};
constexpr uint32_t kViewFracBits[INPUT_REDUNDANCY] = {
    0x00000000u, // 0.0
    0x3E800000u, // 0.25
    0x3F000000u, // 0.5
    0x3F400000u, // 0.75
};

Bytes MakeWireFixture() {
    Bytes bytes{};
    bytes.data[offsetof(InputPacket, count)] = INPUT_REDUNDANCY;
    for (uint8_t i = 0; i < INPUT_REDUNDANCY; ++i) {
        const size_t base = offsetof(InputPacket, cmds) + sizeof(InputCmd) * i;
        PutU32(bytes.data, base + offsetof(InputCmd, tick), 1000u + i);
        PutU32(bytes.data, base + offsetof(InputCmd, moveX), kMoveXBits[i]);
        PutU32(bytes.data, base + offsetof(InputCmd, moveY), kMoveYBits[i]);
        PutU32(bytes.data, base + offsetof(InputCmd, yaw), kYawBits[i]);
        PutU32(bytes.data, base + offsetof(InputCmd, pitch), kPitchBits[i]);
        PutU16(bytes.data, base + offsetof(InputCmd, held),
               static_cast<uint16_t>(1u << i));
        PutU16(bytes.data, base + offsetof(InputCmd, pressed),
               static_cast<uint16_t>(0x20u >> i));
        PutU32(bytes.data, base + offsetof(InputCmd, viewTick), 5000u + i);
        PutU32(bytes.data, base + offsetof(InputCmd, viewFrac),
               kViewFracBits[i]);
    }
    return bytes;
}

} // namespace

TEST(decode_valid) {
    const InputPacket packet = MakePacket(7);
    const Bytes bytes = ToBytes(packet);
    InputPacket out{};
    CHECK(Decode(bytes, out));
    CHECK_EQ(out.count, INPUT_REDUNDANCY);
    for (uint8_t i = 0; i < INPUT_REDUNDANCY; ++i) {
        CHECK_EQ(out.cmds[i].tick, 7u + i);
        CHECK_EQ(out.cmds[i].moveX, 0.5f + static_cast<float>(i) * 0.125f);
        CHECK_EQ(out.cmds[i].held, InputButtons::FIRE);
    }
}

TEST(decode_rejects_bad) {
    const InputPacket good = MakePacket(7);
    const Bytes goodBytes = ToBytes(good);
    InputPacket out{};

    // Wrong length, either side.
    CHECK(!DecodeInputPacket(goodBytes.data, sizeof(InputPacket) - 1, out));
    CHECK(!DecodeInputPacket(goodBytes.data, sizeof(InputPacket) + 1, out));

    // count out of range.
    Bytes bytes = goodBytes;
    bytes.data[offsetof(InputPacket, count)] = 0;
    CHECK(!Decode(bytes, out));
    bytes = goodBytes;
    bytes.data[offsetof(InputPacket, count)] = INPUT_REDUNDANCY + 1;
    CHECK(!Decode(bytes, out));

    // Non-consecutive ticks: a pure gap (7, 8, 10, 11) and a repeated
    // tick (7, 8, 10, 10) in the same slot.
    InputPacket packet = good;
    packet.cmds[2].tick = 10;
    packet.cmds[3].tick = 11;
    CHECK(!Decode(ToBytes(packet), out));
    packet = good;
    packet.cmds[2].tick = packet.cmds[1].tick + 2;
    CHECK(!Decode(ToBytes(packet), out));

    // Non-finite floats in every float field of any active command.
    packet = good;
    packet.cmds[1].yaw = std::numeric_limits<float>::quiet_NaN();
    CHECK(!Decode(ToBytes(packet), out));
    packet = good;
    packet.cmds[0].moveX = std::numeric_limits<float>::infinity();
    CHECK(!Decode(ToBytes(packet), out));
    packet = good;
    packet.cmds[3].viewFrac = std::numeric_limits<float>::quiet_NaN();
    CHECK(!Decode(ToBytes(packet), out));

    // Out-of-range look and move axes.
    packet = good;
    packet.cmds[0].yaw = 1.0e30f;
    CHECK(!Decode(ToBytes(packet), out));
    packet = good;
    packet.cmds[2].pitch = -1.0e30f;
    CHECK(!Decode(ToBytes(packet), out));
    packet = good;
    packet.cmds[1].moveX = 3.0f;
    CHECK(!Decode(ToBytes(packet), out));
    packet = good;
    packet.cmds[3].moveY = -3.0f;
    CHECK(!Decode(ToBytes(packet), out));
}

TEST(decode_masks_buttons) {
    InputPacket packet = MakePacket(7);
    for (uint8_t i = 0; i < INPUT_REDUNDANCY; ++i) {
        packet.cmds[i].held = 0xFFFF;
        packet.cmds[i].pressed = 0xFFFF;
    }
    InputPacket out{};
    CHECK(Decode(ToBytes(packet), out));
    for (uint8_t i = 0; i < INPUT_REDUNDANCY; ++i) {
        CHECK_EQ(out.cmds[i].held, InputButtons::ALL);
        CHECK_EQ(out.cmds[i].pressed, InputButtons::ALL);
    }
}

TEST(decode_float_fields_each_index) {
    // Hand-encoded little-endian bytes, not a struct round-trip: a yaw/pitch
    // or held/pressed swap would decode to a different value here.
    const Bytes bytes = MakeWireFixture();
    InputPacket out{};
    CHECK(Decode(bytes, out));
    CHECK_EQ(out.count, INPUT_REDUNDANCY);
    CHECK_EQ(FloatFromBits(0x3F000000u), 0.5f); // fixture encoding sanity
    for (uint8_t i = 0; i < INPUT_REDUNDANCY; ++i) {
        CHECK_EQ(out.cmds[i].tick, 1000u + i);
        CHECK_EQ(out.cmds[i].moveX, FloatFromBits(kMoveXBits[i]));
        CHECK_EQ(out.cmds[i].moveY, FloatFromBits(kMoveYBits[i]));
        CHECK_EQ(out.cmds[i].yaw, FloatFromBits(kYawBits[i]));
        CHECK_EQ(out.cmds[i].pitch, FloatFromBits(kPitchBits[i]));
        CHECK_EQ(out.cmds[i].held, static_cast<uint16_t>(1u << i));
        CHECK_EQ(out.cmds[i].pressed, static_cast<uint16_t>(0x20u >> i));
        CHECK_EQ(out.cmds[i].viewTick, 5000u + i);
        CHECK_EQ(out.cmds[i].viewFrac, FloatFromBits(kViewFracBits[i]));
    }
}

TEST(decode_partial_count_valid) {
    InputPacket out{};
    for (uint8_t count = 1; count < INPUT_REDUNDANCY; ++count) {
        InputPacket packet = MakePacket(7);
        packet.count = count;
        CHECK(Decode(ToBytes(packet), out));
        CHECK_EQ(out.count, count);
        for (uint8_t i = 0; i < count; ++i) {
            CHECK_EQ(out.cmds[i].tick, 7u + i);
        }
        // Every inactive command is zeroed, not left as raw wire bytes.
        for (uint8_t i = count; i < INPUT_REDUNDANCY; ++i) {
            CHECK_EQ(out.cmds[i].tick, 0u);
            CHECK_EQ(out.cmds[i].moveX, 0.0f);
            CHECK_EQ(out.cmds[i].held, 0);
            CHECK_EQ(out.cmds[i].pressed, 0);
            CHECK_EQ(out.cmds[i].viewTick, 0u);
            CHECK_EQ(out.cmds[i].viewFrac, 0.0f);
        }
    }

    // Inactive slots are not validated: garbage there must neither reject the
    // packet nor survive into the decoded copy.
    InputPacket packet = MakePacket(7);
    packet.count = 1;
    packet.cmds[1].yaw = std::numeric_limits<float>::quiet_NaN();
    packet.cmds[2].held = 0xFFFF;
    CHECK(Decode(ToBytes(packet), out));
    CHECK_EQ(out.cmds[1].yaw, 0.0f);
    CHECK_EQ(out.cmds[2].held, 0);
    CHECK_EQ(out.cmds[2].pressed, 0);
}

TEST(decode_view_frac_out_of_range_becomes_zero) {
    InputPacket packet = MakePacket(7);
    packet.cmds[0].viewFrac = 1.0f;
    packet.cmds[1].viewFrac = -0.5f;
    packet.cmds[2].viewFrac = 0.5f;
    packet.cmds[3].viewFrac = 0.0f;
    InputPacket out{};
    CHECK(Decode(ToBytes(packet), out));
    CHECK_EQ(out.cmds[0].viewFrac, 0.0f);
    CHECK_EQ(out.cmds[1].viewFrac, 0.0f);
    CHECK_EQ(out.cmds[2].viewFrac, 0.5f);
    CHECK_EQ(out.cmds[3].viewFrac, 0.0f);
}

TEST(decode_no_partial_enqueue) {
    InputPacket out{};

    // Fresh queue: a rejected packet leaves nothing behind.
    InputPacket bad = MakePacket(7);
    bad.cmds[3].yaw = std::numeric_limits<float>::quiet_NaN();
    const Bytes badBytes = ToBytes(bad);
    InputBuffer buffer;
    const bool accepted = DecodeInputPacket(badBytes.data, sizeof(InputPacket), out);
    CHECK(!accepted);
    if (accepted) {
        buffer.AddPacket(out, 7);
    }
    const InputBuffer::Taken none = buffer.Take(7, 0.0f, 0.0f);
    CHECK(!none.hasReal);
    CHECK(!none.underrun);
    CHECK_EQ(buffer.Underruns(), 0);
    CHECK_EQ(buffer.SmoothedLead(), 0.0f);

    // A buffer that already holds a valid packet is unchanged as well. The
    // rejected packet lies far ahead, so a partial enqueue would move the lead.
    InputPacket good = MakePacket(7);
    const Bytes goodBytes = ToBytes(good);
    CHECK(DecodeInputPacket(goodBytes.data, sizeof(InputPacket), out));
    buffer.AddPacket(out, 7);
    const float leadBefore = buffer.SmoothedLead();
    const uint16_t underrunsBefore = buffer.Underruns();

    InputPacket farAhead = MakePacket(107);
    farAhead.cmds[3].yaw = std::numeric_limits<float>::quiet_NaN();
    const Bytes farAheadBytes = ToBytes(farAhead);
    const bool acceptedFar = DecodeInputPacket(farAheadBytes.data,
                                               sizeof(InputPacket), out);
    CHECK(!acceptedFar);
    if (acceptedFar) {
        buffer.AddPacket(out, 7);
    }
    CHECK_EQ(buffer.SmoothedLead(), leadBefore);
    CHECK_EQ(buffer.Underruns(), underrunsBefore);
}
