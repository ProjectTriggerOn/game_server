#pragma once

#include <cmath>
#include <cstdint>

#include "../protocol.h"
#include "../sim_config.h"
#include "../sim_player.h"
#include "../sim_types.h"

// One tick-indexed ring per player. The server consumes exactly the command
// numbered for the tick it is running; a gap repeats the last real command
// without new button edges.
class InputBuffer {
public:
    static constexpr uint32_t CAPACITY = 32;

    enum class AddResult { STORED, ALREADY_STORED, LATE, TOO_EARLY };

    struct Taken {
        InputCmd cmd;
        bool underrun;
        bool stale;
        bool hasReal;
    };

    void Reset() {
        for (Slot& slot : slots_) {
            slot = Slot{};
        }
        lastReal_ = InputCmd{};
        hasReal_ = false;
        underruns_ = 0;
        smoothedLead_ = 0.0f;
        hasLead_ = false;
    }

    // nextTick is the tick the server is about to consume. Add never touches
    // the lead, so a caller that bypasses AddPacket cannot move the clock loop.
    AddResult Add(const InputCmd& cmd, uint32_t nextTick) {
        if (cmd.tick < nextTick) {
            return AddResult::LATE;
        }
        if (cmd.tick - nextTick >= CAPACITY) {
            return AddResult::TOO_EARLY;
        }
        Slot& slot = slots_[cmd.tick % CAPACITY];
        if (slot.filled && slot.cmd.tick == cmd.tick) {
            return AddResult::ALREADY_STORED;
        }
        slot.filled = true;
        slot.cmd = cmd;
        return AddResult::STORED;
    }

    // One lead sample per received packet, from its newest command, whatever
    // the per-command add results were (late and too-early packets are exactly
    // what the controller needs to see).
    void AddPacket(const InputPacket& packet, uint32_t nextTick) {
        const uint8_t count = packet.count;
        // A malformed count ignores the packet whole: no commands and no lead
        // sample, matching the decoder's all-or-nothing rule.
        if (count == 0 || count > INPUT_REDUNDANCY) {
            return;
        }
        for (uint8_t i = 0; i < count; ++i) {
            Add(packet.cmds[i], nextTick);
        }
        int32_t sample =
            static_cast<int32_t>(packet.cmds[count - 1].tick - nextTick);
        if (sample > 64) {
            sample = 64;
        }
        if (sample < -64) {
            sample = -64;
        }
        const float value = static_cast<float>(sample);
        if (!hasLead_ || std::fabs(value - smoothedLead_) > 8.0f) {
            smoothedLead_ = value;
            hasLead_ = true;
        } else {
            smoothedLead_ += (value - smoothedLead_) * 0.1f;
        }
    }

    Taken Take(uint32_t tick, float facingYaw, float facingPitch) {
        Taken taken{};
        const Slot& slot = slots_[tick % CAPACITY];
        if (slot.filled && slot.cmd.tick == tick) {
            taken.cmd = slot.cmd;
            taken.hasReal = true;
            lastReal_ = slot.cmd;
            hasReal_ = true;
            return taken;
        }

        FillUnderrun(tick, facingYaw, facingPitch, taken);
        return taken;
    }

    float SmoothedLead() const { return smoothedLead_; }
    uint16_t Underruns() const { return underruns_; }

private:
    struct Slot {
        InputCmd cmd{};
        bool filled = false;
    };

    void FillUnderrun(uint32_t tick, float facingYaw, float facingPitch,
                      Taken& taken) {
        if (!hasReal_) {
            // Startup: the server still steps a neutral command so gravity and
            // the match phase run; this is not a starvation underrun.
            taken.cmd = sim::UnderrunCommand(nullptr, tick, 0, facingYaw,
                                            facingPitch);
            taken.underrun = false;
            taken.stale = false;
            taken.hasReal = false;
            return;
        }
        const uint32_t ticksSinceReal = tick - lastReal_.tick;
        taken.cmd = sim::UnderrunCommand(&lastReal_, tick, ticksSinceReal,
                                         facingYaw, facingPitch);
        taken.underrun = true;
        taken.stale = ticksSinceReal > LagCompConfig::STALE_INPUT_TICKS;
        taken.hasReal = true;
        ++underruns_;
    }

    Slot slots_[CAPACITY]{};
    InputCmd lastReal_{};
    bool hasReal_ = false;
    uint16_t underruns_ = 0;
    float smoothedLead_ = 0.0f;
    bool hasLead_ = false;
};
