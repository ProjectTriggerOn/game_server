#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include "../test_util.h"
#include "input_clock.h"
#include "protocol.h"
#include "server/input_buffer.h"
#include "sim_config.h"
#include "sim_player.h"
#include "tick_clock.h"

// Deterministic closed loop: the real InputBuffer, InputClock and TickClock
// joined by one-way delay lines. The client predicts one command per tick at
// 120 Hz frames; the server consumes one command per 1/64 s tick.
namespace {

using Clock = TickClock::Clock;
using Ns = std::chrono::nanoseconds;

constexpr int64_t kFrameNs = 8'333'333;    // 1/120 s client frame
constexpr int64_t kOneWayNs = 50'000'000;  // RTT 100 ms
constexpr int64_t kRunNs = 10'000'000'000;
constexpr int64_t kSecondNs = 1'000'000'000;
constexpr double kRttSeconds = 0.1;

Clock::time_point At(int64_t ns) { return Clock::time_point{} + Ns(ns); }

struct QueuedPacket {
    int64_t readyNs;
    InputPacket packet;
};

struct QueuedSnapshot {
    int64_t readyNs;
    uint32_t serverTick;
    float lead;
    uint16_t underruns;
};

struct ResyncRecord {
    int64_t wallNs;
    uint32_t previousTick;
    uint32_t newTick;
    uint32_t serverTick;
};

struct SnapshotRecord {
    int64_t wallNs;
    uint32_t serverTick;
    bool needsResync;
};

struct TakeRecord {
    int64_t wallNs;
    uint32_t tick;
    bool stored;
    bool stale;
};

InputCmd ClientCommand(uint32_t tick) {
    InputCmd cmd{};
    cmd.tick = tick;
    cmd.moveX = (tick % 5 == 0) ? 1.0f : 0.0f;
    cmd.moveY = (tick % 7 == 0) ? -1.0f : 0.0f;
    cmd.yaw = static_cast<float>(tick % 16) * 0.125f;
    cmd.pitch = -0.25f;
    cmd.held = (tick % 3 == 0) ? InputButtons::FIRE : 0;
    cmd.pressed = (tick % 11 == 0) ? InputButtons::JUMP : 0;
    cmd.viewTick = tick;
    cmd.viewFrac = 0.5f;
    return cmd;
}

class LeadLoop {
public:
    LeadLoop() : serverClock_(At(0)) {}

    void StallClient(int64_t startNs, int64_t endNs) {
        stallStart_ = startNs;
        stallEnd_ = endNs;
    }

    void HitchServer(int64_t startNs, int64_t endNs) {
        hitchStart_ = startNs;
        hitchEnd_ = endNs;
    }

    void RunTo(int64_t endNs) {
        for (int64_t frameNs = 0; frameNs <= endNs; frameNs += kFrameNs) {
            nowNs_ = frameNs;
            const bool clientStalled =
                frameNs >= stallStart_ && frameNs < stallEnd_;
            const bool serverHitched =
                frameNs >= hitchStart_ && frameNs < hitchEnd_;
            // The network pump keeps running; only the tick loop is suspended.
            DrainServerInputs();
            if (serverHitched) {
                hitchSeen_ = true;
            } else {
                const int due = serverClock_.TicksDue(At(frameNs));
                if (hitchSeen_ && catchupAtResume_ < 0) {
                    catchupAtResume_ = due;
                }
                for (int i = 0; i < due; ++i) {
                    ServerTick();
                }
            }
            if (!clientStalled) {
                ClientFrame();
            }
        }
        nowNs_ = endNs;
    }

    size_t TotalResyncs() const { return resyncs_.size(); }

    size_t ResyncCountAfter(int64_t ns) const {
        size_t count = 0;
        for (const ResyncRecord& resync : resyncs_) {
            if (resync.wallNs >= ns) {
                ++count;
            }
        }
        return count;
    }

    // Wall time of the newest tick whose command was not a clean stored one.
    int64_t LastNotStoredNs() const {
        for (size_t i = takes_.size(); i-- > 0;) {
            if (!takes_[i].stored || takes_[i].stale) {
                return takes_[i].wallNs;
            }
        }
        return -1;
    }

    // "Recovered" starts after both the last bad Take and the last resync.
    int64_t RecoveredNs() const {
        int64_t recovered = LastNotStoredNs();
        if (!resyncs_.empty() && resyncs_.back().wallNs > recovered) {
            recovered = resyncs_.back().wallNs;
        }
        return recovered;
    }

    bool NeedsResyncAfter(int64_t ns) const {
        for (const SnapshotRecord& snapshot : snapshots_) {
            if (snapshot.wallNs > ns && snapshot.needsResync) {
                return true;
            }
        }
        return false;
    }

    bool NeedsResyncNow() const { return inputClock_.NeedsResync(); }
    int CatchupAtResume() const { return catchupAtResume_; }
    uint16_t ServerUnderruns() const { return input_.Underruns(); }
    uint32_t LastServerTick() const { return serverNextTick_ - 1; }

private:
    void DrainServerInputs() {
        while (!toServer_.empty() && toServer_.front().readyNs <= nowNs_) {
            input_.AddPacket(toServer_.front().packet, serverNextTick_);
            toServer_.pop_front();
        }
    }

    void ServerTick() {
        const uint32_t tick = serverNextTick_;
        const InputBuffer::Taken taken = input_.Take(tick, 0.0f, 0.0f);
        takes_.push_back({nowNs_, tick, taken.hasReal && !taken.underrun,
                          taken.stale});
        ++serverNextTick_;

        QueuedSnapshot snapshot{};
        snapshot.readyNs = nowNs_ + kOneWayNs;
        snapshot.serverTick = tick;
        snapshot.lead = input_.SmoothedLead();
        snapshot.underruns = input_.Underruns();
        toClient_.push_back(snapshot);
    }

    void ClientFrame() {
        DeliverSnapshots();
        if (!synced_) {
            return;
        }
        const double scale = inputClock_.TimeScale();
        tickAccumulator_ +=
            (static_cast<double>(kFrameNs) / 1.0e9) *
            static_cast<double>(sim::TICK_RATE) * scale;
        while (tickAccumulator_ >= 1.0) {
            tickAccumulator_ -= 1.0;
            Predict();
        }
    }

    void DeliverSnapshots() {
        // The client reconciles the newest snapshot that arrived this frame;
        // older ones may fill interpolation buffers but never touch the clocks.
        bool have = false;
        QueuedSnapshot newest{};
        while (!toClient_.empty() && toClient_.front().readyNs <= nowNs_) {
            newest = toClient_.front();
            have = true;
            toClient_.pop_front();
        }
        if (have) {
            ClientOnSnapshot(newest);
        }
    }

    void ClientOnSnapshot(const QueuedSnapshot& snapshot) {
        const uint32_t clientTick = newestTick_;
        inputClock_.OnSnapshot(snapshot.serverTick, snapshot.lead,
                               snapshot.underruns, clientTick);
        // Recorded before OnResync clears it, so every resync is also a
        // NeedsResync event and the recovery check cannot be vacuous.
        const bool needsResync = inputClock_.NeedsResync();
        snapshots_.push_back({nowNs_, snapshot.serverTick, needsResync});
        if (needsResync) {
            const uint32_t newTick =
                inputClock_.ResyncTick(clientTick, snapshot.serverTick,
                                       kRttSeconds);
            const bool firstSync = !synced_;
            Jump(newTick, firstSync);
            inputClock_.OnResync(newTick);
            resyncs_.push_back({nowNs_, clientTick, newTick,
                                snapshot.serverTick});
            synced_ = true;
        }
    }

    InputCmd FillCommand(uint32_t tick) const {
        if (hasLastReal_) {
            return sim::UnderrunCommand(&lastReal_, tick,
                                        tick - lastReal_.tick, 0.0f, 0.0f);
        }
        return sim::UnderrunCommand(nullptr, tick, 0, 0.0f, 0.0f);
    }

    // Jump straight to newTick. Only the redundancy window is modelled; the
    // skips beyond it only matter to the client's own prediction buffer.
    // Ticks at or below the previous newest were already recorded, so the ring
    // rebuilds them from the same deterministic generator; skipped ticks are
    // the neutral underrun fill.
    void Jump(uint32_t newTick, bool firstSync) {
        const uint32_t previousNewest = newestTick_;
        recent_.clear();
        const uint32_t lastKept = newTick - 1;
        const uint32_t firstKept = (lastKept > 3) ? lastKept - 3 : 1;
        for (uint32_t tick = firstKept; tick <= lastKept; ++tick) {
            if (!firstSync && tick <= previousNewest) {
                recent_.push_back(ClientCommand(tick));
            } else {
                recent_.push_back(FillCommand(tick));
            }
        }
        newestTick_ = lastKept;
        tickAccumulator_ = 0.0;
    }

    void Predict() {
        ++newestTick_;
        const InputCmd cmd = ClientCommand(newestTick_);
        lastReal_ = cmd;
        hasLastReal_ = true;
        recent_.push_back(cmd);
        while (recent_.size() > INPUT_REDUNDANCY) {
            recent_.pop_front();
        }
        InputPacket packet{};
        packet.count = static_cast<uint8_t>(recent_.size());
        size_t index = 0;
        for (const InputCmd& kept : recent_) {
            packet.cmds[index] = kept;
            ++index;
        }
        toServer_.push_back({nowNs_ + kOneWayNs, packet});
    }

    TickClock serverClock_;
    uint32_t serverNextTick_ = 1;
    InputBuffer input_;
    std::deque<QueuedPacket> toServer_;
    std::deque<QueuedSnapshot> toClient_;
    std::vector<TakeRecord> takes_;
    std::vector<ResyncRecord> resyncs_;
    std::vector<SnapshotRecord> snapshots_;

    sim::InputClock inputClock_;
    bool synced_ = false;
    uint32_t newestTick_ = 0;
    double tickAccumulator_ = 0.0;
    std::deque<InputCmd> recent_;
    InputCmd lastReal_{};
    bool hasLastReal_ = false;

    int64_t nowNs_ = 0;
    int64_t stallStart_ = kRunNs + 1;
    int64_t stallEnd_ = kRunNs + 1;
    int64_t hitchStart_ = kRunNs + 1;
    int64_t hitchEnd_ = kRunNs + 1;
    bool hitchSeen_ = false;
    int catchupAtResume_ = -1;
};

} // namespace

TEST(closed_loop_fixed_100ms) {
    LeadLoop loop;
    loop.RunTo(kRunNs);

    // One resync: the initial seed. Nothing after it.
    CHECK_EQ(loop.TotalResyncs(), 1u);
    CHECK_EQ(loop.ResyncCountAfter(0), 1u);

    const int64_t recoveredNs = loop.RecoveredNs();
    CHECK(recoveredNs >= 0);
    // Recovery within 1 s of connect: the startup fills drain long before.
    CHECK(recoveredNs <= kSecondNs);
    CHECK(!loop.NeedsResyncAfter(recoveredNs));
    CHECK(!loop.NeedsResyncNow());
    CHECK_EQ(loop.ServerUnderruns(), 0);
    CHECK(loop.LastServerTick() >= 600u);
}

TEST(closed_loop_client_stall_recovers) {
    constexpr int64_t kStallStart = 3 * kSecondNs;
    constexpr int64_t kStallEnd = 5 * kSecondNs;
    LeadLoop loop;
    loop.StallClient(kStallStart, kStallEnd);
    loop.RunTo(kRunNs);

    // Startup seed plus exactly one resync for the stall.
    CHECK_EQ(loop.TotalResyncs(), 2u);
    CHECK_EQ(loop.ResyncCountAfter(kStallStart), 1u);

    const int64_t recoveredNs = loop.RecoveredNs();
    // Non-vacuous: the recovery point is at or after the disturbance, and the
    // NeedsResync half of the definition is measured there too.
    CHECK(recoveredNs >= kStallStart);
    CHECK(recoveredNs <= kStallEnd + kSecondNs);
    CHECK(!loop.NeedsResyncAfter(recoveredNs));
    CHECK(!loop.NeedsResyncNow());
    // The stall really starved the server after the first real command.
    CHECK(loop.ServerUnderruns() > 0);
}

TEST(closed_loop_server_hitch_recovers) {
    constexpr int64_t kHitchStart = 3 * kSecondNs;
    constexpr int64_t kHitchEnd = 4 * kSecondNs;
    LeadLoop loop;
    loop.HitchServer(kHitchStart, kHitchEnd);
    loop.RunTo(kRunNs);

    // The resume frame runs the capped catch-up batch and re-anchors.
    CHECK_EQ(loop.CatchupAtResume(), TickClock::MAX_CATCHUP);
    CHECK_EQ(loop.TotalResyncs(), 2u);
    CHECK_EQ(loop.ResyncCountAfter(kHitchStart), 1u);

    const int64_t recoveredNs = loop.RecoveredNs();
    // The hitch resync is the recovery point (there are no bad Takes after
    // startup), so this now fails if that resync is missing or late.
    CHECK(recoveredNs >= kHitchStart);
    CHECK(recoveredNs <= kHitchEnd + kSecondNs);
    CHECK(!loop.NeedsResyncAfter(recoveredNs));
    CHECK(!loop.NeedsResyncNow());
    // Wall time yields 639 deadlines over this 10 s run; the hitch skips 64 of
    // them and the capped batch repays 4, so the exact model ends at 578 ticks
    // (61 behind wall). A +/-3 window absorbs the frame/deadline phase.
    CHECK(loop.LastServerTick() >= 575u);
    CHECK(loop.LastServerTick() <= 581u);
}
