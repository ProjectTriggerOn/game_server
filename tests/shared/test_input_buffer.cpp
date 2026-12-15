#include <cstdint>

#include "../test_util.h"
#include "protocol.h"
#include "server/input_buffer.h"
#include "sim_types.h"

namespace {

InputCmd MakeCmd(uint32_t tick, float moveX = 0.0f, float moveY = 0.0f,
                 float yaw = 0.0f, uint16_t held = 0, uint16_t pressed = 0) {
    InputCmd cmd{};
    cmd.tick = tick;
    cmd.moveX = moveX;
    cmd.moveY = moveY;
    cmd.yaw = yaw;
    cmd.pitch = 0.0f;
    cmd.held = held;
    cmd.pressed = pressed;
    cmd.viewTick = tick;
    cmd.viewFrac = 0.5f;
    return cmd;
}

// The newest command is the last one, as the wire format guarantees.
InputPacket MakePacketEndingAt(uint32_t newestTick, uint8_t count = INPUT_REDUNDANCY) {
    InputPacket packet{};
    packet.count = count;
    for (uint8_t i = 0; i < count; ++i) {
        packet.cmds[i] = MakeCmd(newestTick - (count - 1 - i));
    }
    return packet;
}

} // namespace

TEST(take_in_order) {
    InputBuffer buffer;
    for (uint32_t tick = 10; tick <= 13; ++tick) {
        CHECK(buffer.Add(MakeCmd(tick, 0.5f, -0.25f, 1.0f, InputButtons::FIRE),
                         10) == InputBuffer::AddResult::STORED);
    }

    for (uint32_t tick = 10; tick <= 13; ++tick) {
        const InputBuffer::Taken taken = buffer.Take(tick, 0.0f, 0.0f);
        CHECK(taken.hasReal);
        CHECK(!taken.underrun);
        CHECK(!taken.stale);
        CHECK_EQ(taken.cmd.tick, tick);
        CHECK_EQ(taken.cmd.moveX, 0.5f);
        CHECK_EQ(taken.cmd.moveY, -0.25f);
        CHECK_EQ(taken.cmd.yaw, 1.0f);
        CHECK_EQ(taken.cmd.held, InputButtons::FIRE);
    }
    CHECK_EQ(buffer.Underruns(), 0u);
}

TEST(late_and_early_rejected) {
    InputBuffer buffer;
    CHECK(buffer.Add(MakeCmd(99), 100) == InputBuffer::AddResult::LATE);
    CHECK(buffer.Add(MakeCmd(132), 100) == InputBuffer::AddResult::TOO_EARLY);
    CHECK(buffer.Add(MakeCmd(131), 100) == InputBuffer::AddResult::STORED);
}

TEST(duplicate_redundant_copy) {
    InputBuffer buffer;
    CHECK(buffer.Add(MakeCmd(42), 40) == InputBuffer::AddResult::STORED);
    // Every packet repeats the previous three commands; that is normal traffic.
    CHECK(buffer.Add(MakeCmd(42), 40) == InputBuffer::AddResult::ALREADY_STORED);
}

TEST(underrun_repeats_without_edges) {
    InputBuffer buffer;
    CHECK(buffer.Add(MakeCmd(10, 0.5f, -0.25f, 1.25f, InputButtons::FIRE,
                             InputButtons::JUMP),
                     10) == InputBuffer::AddResult::STORED);
    const InputBuffer::Taken real = buffer.Take(10, 0.0f, 0.0f);
    CHECK(real.hasReal);
    CHECK(!real.underrun);

    const InputBuffer::Taken gap = buffer.Take(11, 3.0f, -1.0f);
    CHECK(gap.hasReal);
    CHECK(gap.underrun);
    CHECK(!gap.stale);
    CHECK_EQ(gap.cmd.tick, 11u);
    CHECK_EQ(gap.cmd.held, InputButtons::FIRE);
    CHECK_EQ(gap.cmd.pressed, 0u);
    CHECK_EQ(gap.cmd.moveX, 0.5f);
    CHECK_EQ(gap.cmd.moveY, -0.25f);
    // The facing arguments only apply before the first real command.
    CHECK_EQ(gap.cmd.yaw, 1.25f);
    CHECK_EQ(buffer.Underruns(), 1u);
}

TEST(stale_after_16_ticks) {
    InputBuffer buffer;
    CHECK(buffer.Add(MakeCmd(10, 0.5f, -0.5f, 1.25f,
                             InputButtons::FIRE | InputButtons::JUMP,
                             InputButtons::JUMP),
                     10) == InputBuffer::AddResult::STORED);
    CHECK(buffer.Take(10, 0.0f, 0.0f).hasReal);

    // Exactly STALE_INPUT_TICKS (16) since the last real command is not stale.
    const InputBuffer::Taken edge = buffer.Take(26, 0.0f, 0.0f);
    CHECK(edge.underrun);
    CHECK(!edge.stale);
    CHECK_EQ(edge.cmd.held, InputButtons::FIRE | InputButtons::JUMP);
    CHECK_EQ(edge.cmd.moveX, 0.5f);

    const InputBuffer::Taken old = buffer.Take(27, 0.0f, 0.0f);
    CHECK(old.hasReal);
    CHECK(old.underrun);
    CHECK(old.stale);
    CHECK_EQ(old.cmd.tick, 27u);
    CHECK_EQ(old.cmd.held, 0u);
    CHECK_EQ(old.cmd.moveX, 0.0f);
    CHECK_EQ(old.cmd.moveY, 0.0f);
    CHECK_EQ(old.cmd.pressed, 0u);
    CHECK_EQ(old.cmd.yaw, 1.25f);
    CHECK_EQ(buffer.Underruns(), 2u);
}

TEST(burst_after_stall) {
    InputBuffer buffer;
    // The server consumed 100 ticks with no input (a stalled client).
    for (uint32_t tick = 1; tick <= 100; ++tick) {
        const InputBuffer::Taken taken = buffer.Take(tick, 0.3f, -0.2f);
        CHECK(!taken.hasReal);
        CHECK(!taken.underrun);
    }
    CHECK_EQ(buffer.Underruns(), 0u);

    // The client then bursts 140 queued commands. Late ones are dropped, only
    // the window ahead of the server is accepted.
    for (uint32_t tick = 1; tick <= 140; ++tick) {
        const InputBuffer::AddResult result = buffer.Add(MakeCmd(tick), 101);
        if (tick < 101) {
            CHECK(result == InputBuffer::AddResult::LATE);
        } else if (tick < 101 + InputBuffer::CAPACITY) {
            CHECK(result == InputBuffer::AddResult::STORED);
        } else {
            CHECK(result == InputBuffer::AddResult::TOO_EARLY);
        }
    }
}

TEST(lead_ema) {
    InputBuffer buffer;
    for (uint32_t i = 0; i < 50; ++i) {
        const uint32_t nextTick = 100 + i;
        buffer.AddPacket(MakePacketEndingAt(nextTick + 2), nextTick);
    }
    CHECK_NEAR(buffer.SmoothedLead(), 2.0, 0.05);

    // Bare Add() never feeds the lead sample; only AddPacket does.
    const float before = buffer.SmoothedLead();
    CHECK(buffer.Add(MakeCmd(152), 150) == InputBuffer::AddResult::STORED);
    CHECK_EQ(buffer.SmoothedLead(), before);
}

TEST(lead_ema_step) {
    InputBuffer buffer;
    buffer.AddPacket(MakePacketEndingAt(100), 100); // sample 0 seeds the EMA
    CHECK_NEAR(buffer.SmoothedLead(), 0.0, 1e-6);
    buffer.AddPacket(MakePacketEndingAt(105), 100); // sample 5
    CHECK_NEAR(buffer.SmoothedLead(), 0.5, 1e-6);
    buffer.AddPacket(MakePacketEndingAt(105), 100); // sample 5 again
    CHECK_NEAR(buffer.SmoothedLead(), 0.95, 1e-6);
}

TEST(lead_reset_threshold) {
    InputBuffer exact;
    exact.AddPacket(MakePacketEndingAt(100), 100); // EMA 0
    exact.AddPacket(MakePacketEndingAt(108), 100); // exactly 8 away: smoothed
    CHECK_NEAR(exact.SmoothedLead(), 0.8, 1e-6);

    InputBuffer outside;
    outside.AddPacket(MakePacketEndingAt(200), 200); // EMA 0
    outside.AddPacket(MakePacketEndingAt(209), 200); // 9 away: reset
    CHECK_NEAR(outside.SmoothedLead(), 9.0, 1e-6);
}

TEST(lead_sample_from_late_and_early) {
    InputBuffer buffer;
    for (uint32_t i = 0; i < 50; ++i) {
        const uint32_t nextTick = 200 + i;
        buffer.AddPacket(MakePacketEndingAt(nextTick - 5), nextTick);
    }
    CHECK_NEAR(buffer.SmoothedLead(), -5.0, 0.5);

    // A sample more than 8 from the EMA resets the EMA to that sample, so the
    // burst of early packets takes effect at once instead of over seconds.
    for (uint32_t i = 0; i < 50; ++i) {
        const uint32_t nextTick = 400 + i;
        buffer.AddPacket(MakePacketEndingAt(nextTick + 60), nextTick);
    }
    CHECK(buffer.SmoothedLead() >= 30.0f);
}

TEST(lead_clamps_to_64) {
    InputBuffer buffer;
    buffer.AddPacket(MakePacketEndingAt(1000 + 200), 1000);
    CHECK_EQ(buffer.SmoothedLead(), 64.0f);

    InputBuffer late;
    late.AddPacket(MakePacketEndingAt(1000 - 200), 1000);
    CHECK_EQ(late.SmoothedLead(), -64.0f);
}

TEST(add_packet_ignores_malformed_count) {
    InputBuffer buffer;
    buffer.AddPacket(MakePacketEndingAt(100), 98); // valid: lead sample +2
    const float leadBefore = buffer.SmoothedLead();

    // Count 5 is a decoder reject; AddPacket must ignore the whole packet, not
    // store its first four commands.
    InputPacket tooMany = MakePacketEndingAt(94); // ticks 91..94
    tooMany.count = INPUT_REDUNDANCY + 1;
    buffer.AddPacket(tooMany, 91);
    CHECK_EQ(buffer.SmoothedLead(), leadBefore);
    CHECK(!buffer.Take(92, 0.0f, 0.0f).hasReal);

    // Count 0 has no newest command to sample.
    InputPacket empty = MakePacketEndingAt(200);
    empty.count = 0;
    buffer.AddPacket(empty, 100);
    CHECK_EQ(buffer.SmoothedLead(), leadBefore);
}

TEST(neutral_before_first_real) {
    InputBuffer buffer;
    const InputBuffer::Taken taken = buffer.Take(5, 1.5f, -0.25f);
    CHECK(!taken.hasReal);
    CHECK(!taken.underrun);
    CHECK(!taken.stale);
    CHECK_EQ(taken.cmd.tick, 5u);
    CHECK_EQ(taken.cmd.yaw, 1.5f);
    CHECK_EQ(taken.cmd.pitch, -0.25f);
    CHECK_EQ(taken.cmd.moveX, 0.0f);
    CHECK_EQ(taken.cmd.moveY, 0.0f);
    CHECK_EQ(taken.cmd.held, 0u);
    CHECK_EQ(taken.cmd.pressed, 0u);
    CHECK_EQ(buffer.Underruns(), 0u);
}

TEST(reset_clears_state) {
    InputBuffer buffer;
    buffer.AddPacket(MakePacketEndingAt(100), 98); // lead sample +2
    CHECK(buffer.Take(100, 0.0f, 0.0f).hasReal);
    CHECK(buffer.Take(101, 0.0f, 0.0f).underrun);
    CHECK(buffer.Underruns() > 0);
    CHECK_EQ(buffer.SmoothedLead(), 2.0f);

    buffer.Reset();
    CHECK_EQ(buffer.Underruns(), 0u);
    CHECK_EQ(buffer.SmoothedLead(), 0.0f);
    const InputBuffer::Taken taken = buffer.Take(200, 0.5f, 0.4f);
    CHECK(!taken.hasReal);
    CHECK(!taken.underrun);
    CHECK_EQ(taken.cmd.yaw, 0.5f);
    // Nothing written before the reset is reachable afterwards.
    CHECK(buffer.Add(MakeCmd(100), 100) == InputBuffer::AddResult::STORED);
    CHECK_EQ(buffer.Take(100, 0.0f, 0.0f).cmd.moveX, 0.0f);
}
