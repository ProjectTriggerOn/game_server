#include <enet/enet.h>

#include "input_clock.h"
#include "interp_clock.h"
#include "lab_port.h"
#include "prediction.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <deque>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using Seconds = std::chrono::duration<double>;
using InputClock = sim::InputClock;
volatile std::sig_atomic_t resumed = 0;

struct Options {
    std::string host = "127.0.0.1", map = "yard.map", label = "bot", script = "all";
    uint16_t port = 0;
    int seconds = 300, hz = 250;

    bool Parse(int argc, char** argv) {
        for (int i = 1; i < argc; i += 2) {
            if (i + 1 == argc) return false;
            const std::string key = argv[i];
            const char* value = argv[i + 1];
            if (key == "--port") {
                if (!ParseLabPort(value, port)) return false;
            } else if (key == "--host") host = value;
            else if (key == "--map") map = value;
            else if (key == "--label") label = value;
            else if (key == "--script") script = value;
            else if (key == "--secs" || key == "--recv-quantize-hz") {
                int& n = key == "--secs" ? seconds : hz;
                const char* end = value + std::strlen(value);
                const auto result = std::from_chars(value, end, n);
                if (result.ec != std::errc{} || result.ptr != end || n <= 0) return false;
            } else return false;
        }
        return port && !label.empty() &&
               label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_@.-") == std::string::npos &&
               (script == "move" || script == "fire" || script == "all");
    }
};

double Percentile(std::vector<double>& samples, size_t p) {
    if (samples.empty()) return 0;
    std::sort(samples.begin(), samples.end());
    return samples[(samples.size() * p - 1) / 100];
}

double Ratio(double n, size_t count) { return count ? n / count : 0; }

struct Metrics {
    unsigned snapshots = 0, comparable = 0, corrected = 0, large = 0, longest = 0;
    unsigned rollbacks = 0, mismatches = 0, shots = 0, taps = 0;
    unsigned underruns = 0, serverTicks = 0, ticks = 0, reordered = 0;
    unsigned jumps = 0, pauses = 0, renumbers = 0;
    unsigned rendered = 0, extrapolated = 0, held = 0, errors = 0;
    float maxError = 0;
    double rttSum = 0, errorSum = 0, hitchEnd = -1, recovery = 0;
    std::vector<double> delays, intervals;

    void Print(const std::string& label) {
        std::printf(
            "{\"label\":\"%s\",\"snapshots\":%u,\"comparable\":%u,\"corrected\":%u,"
            "\"corrected_pos_ge_1cm\":%u,\"longest_corrected_streak\":%u,"
            "\"max_pos_error_m\":%.6f,\"fire_rollbacks\":%u,\"fire_mismatches\":%u,"
            "\"shots\":%u,\"taps\":%u,\"underruns\":%u,\"server_ticks\":%u,\"ticks\":%u,"
            "\"interp_delay_ms_avg\":%.6f,\"interp_delay_ms_p95\":%.6f,"
            "\"interp_extrapolated_pct\":%.6f,\"interp_error_m_avg\":%.6f,"
            "\"interp_hold_pct\":%.6f,\"snap_interval_ms_p99\":%.6f,"
            "\"snap_reordered\":%u,\"rtt_ms_avg\":%.6f,\"recovery_s\":%.6f,"
            "\"resyncs\":%u,\"resync_jumps\":%u,\"resync_pauses\":%u,"
            "\"resync_renumbers\":%u,\"remote_samples\":%u}\n",
            label.c_str(), snapshots, comparable, corrected, large, longest, maxError,
            rollbacks, mismatches, shots, taps, underruns, serverTicks, ticks,
            Ratio(std::accumulate(delays.begin(), delays.end(), 0.0), delays.size()),
            Percentile(delays, 95), Ratio(100.0 * extrapolated, rendered),
            Ratio(errorSum, errors), Ratio(100.0 * held, rendered), Percentile(intervals, 99),
            reordered, Ratio(rttSum, snapshots), recovery, jumps + pauses + renumbers,
            jumps, pauses, renumbers, rendered);
    }
};

float Wrap(float yaw) {
    return yaw - sim::TWO_PI * std::floor((yaw + sim::PI) / sim::TWO_PI);
}

struct Pose {
    double tick;
    sim::Vec3 position;
    float yaw, pitch;
};

Pose Between(const Pose& a, const Pose& b, double tick) {
    const float t = static_cast<float>((tick - a.tick) / (b.tick - a.tick));
    return {tick, a.position + (b.position - a.position) * t,
            Wrap(a.yaw + Wrap(b.yaw - a.yaw) * t), a.pitch + (b.pitch - a.pitch) * t};
}

struct Remote {
    std::deque<Pose> history, pending;
    sim::Vec3 velocity{};

    void Push(const RemotePlayerState& state, uint32_t tick, Metrics& m) {
        const Pose pose{double(tick), state.position, state.yaw, state.pitch};
        // Only an extrapolated pose needs a future snapshot to bracket it.
        while (!pending.empty() && pending.front().tick <= tick) {
            const Pose& sample = pending.front();
            const Pose truth = Between(history.back(), pose, sample.tick);
            m.errorSum += std::sqrt(sim::LengthSq(sample.position - truth.position));
            ++m.errors;
            pending.pop_front();
        }
        history.push_back(pose);
        if (history.size() > sim::PredictionBuffer::SIZE) history.pop_front();
        velocity = state.velocity;
    }

    Pose Render(double tick, Metrics& m) {
        const Pose& last = history.back();
        ++m.rendered;
        if (tick > last.tick) {
            // Advance already caps view time at the 100 ms hold boundary.
            Pose pose = last;
            pose.tick = tick;
            pose.position = last.position + velocity * float((tick - last.tick) * sim::TICK_DT);
            if (tick >= last.tick + 0.1 * sim::TICK_RATE) ++m.held;
            else ++m.extrapolated;
            pending.push_back(pose);
            return pose;
        }
        if (tick < history.front().tick) {
            ++m.held;
            return history.front();
        }
        const auto hi = std::lower_bound(history.begin(), history.end(), tick,
            [](const Pose& p, double t) { return p.tick < t; });
        ++m.errors; // A bracketed render is already on the authoritative segment.
        return hi == history.begin() ? *hi : Between(*(hi - 1), *hi, tick);
    }
};

struct Script {
    uint32_t step = 0, burst = 0, tapTime = 0, tapIndex = 0;
    bool jump = false;

    InputCmd Next(const std::string& mode, const sim::PlayerSimState& state) {
        InputCmd cmd{};
        cmd.yaw = state.yaw;
        cmd.pitch = 1.0f;
        if (mode != "fire") {
            const unsigned phase = step % 400 / 100;
            cmd.yaw = Wrap(0.01f * step);
            if (phase == 0) cmd.moveX = -1;
            if (phase == 1) {
                cmd.moveX = 1;
                cmd.held |= InputButtons::ADS;
            }
            if (phase == 2) {
                cmd.moveY = 1;
                cmd.held |= InputButtons::SPRINT;
                if (step % 50 == 0) jump = true;
            }
            if (mode == "move") cmd.pitch = 1.2f * sim::Sin(0.0025f * step);
        }
        ++step;
        if (mode != "move" && !state.reloadTicksLeft && state.ammo) {
            if (burst < sim::SecondsToTicks(1)) {
                if (burst == 0) cmd.pressed |= InputButtons::FIRE;
                cmd.held |= InputButtons::FIRE;
                ++burst;
            } else if (burst == sim::SecondsToTicks(1)) {
                if (state.ammoReserve) cmd.pressed |= InputButtons::RELOAD;
                ++burst;
            } else {
                if (tapTime == sim::SecondsToTicks(0.15 * tapIndex)) {
                    cmd.pressed |= InputButtons::FIRE;
                    ++tapIndex;
                }
                if (++tapTime == sim::SecondsToTicks(0.15 * 5)) {
                    burst = tapTime = tapIndex = 0;
                }
            }
        }
        // A jump edge would cancel the scripted reload.
        if (jump && !state.reloadTicksLeft && !(cmd.pressed & InputButtons::RELOAD)) {
            cmd.pressed |= InputButtons::JUMP;
            jump = false;
        }
        return cmd;
    }
};

struct Session {
    const Options& options;
    const std::vector<sim::Collider>& world;
    Metrics& m;
    ENetHost* host;
    ENetPeer* peer;
    uint32_t checksum;
    bool joined = false, closing = false;
    double lastReceive = 0, accumulator = 0, view = 0, nextTrace = 0;
    unsigned streak = 0;
    Snapshot latest{};
    sim::PlayerSimState current{};
    sim::PredictionBuffer history;
    InputClock input;
    sim::InterpClock interp;
    Remote remotes[MAX_PLAYERS];
    InputCmd lastReal{};
    Script script;

    Session(const Options& opt, const std::vector<sim::Collider>& colliders,
            Metrics& totals, ENetHost* client, const ENetAddress& addr, uint32_t crc)
        : options(opt), world(colliders), m(totals), host(client),
          peer(enet_host_connect(client, &addr, 2, PROTOCOL_VERSION)), checksum(crc) {
        if (!peer) throw std::runtime_error("connect failed");
        history.Reset();
    }

    void Send(const uint8_t* bytes, size_t size, uint32_t flags) {
        ENetPacket* packet = enet_packet_create(bytes, size, flags);
        if (!packet || enet_peer_send(peer, 0, packet) != 0) {
            if (packet) enet_packet_destroy(packet);
            throw std::runtime_error("ENet send failed");
        }
        enet_host_flush(host);
    }

    void Accept(const Snapshot& s, double now) {
        if (!TickNewer(s.serverTick, latest.serverTick)) {
            ++m.reordered;
            return;
        }
        if (s.remoteCount >= MAX_PLAYERS || s.matchState != MatchState::WAITING)
            throw std::runtime_error("unexpected snapshot or match phase");
        if (latest.serverTick) {
            m.intervals.push_back(1000 * (now - lastReceive));
            m.serverTicks += s.serverTick - latest.serverTick;
        } else ++m.serverTicks;
        ++m.snapshots;
        m.rttSum += peer->roundTripTime;
        const uint16_t delta = static_cast<uint16_t>(s.underruns - latest.underruns);
        if (delta && delta <= 32767) {
            m.underruns += delta;
            if (m.hitchEnd >= 0) m.recovery = now - m.hitchEnd;
        }
        const auto* predicted = history.Find(s.serverTick);
        if (predicted && predicted->state.fireCounter != s.local.fireCounter) {
            ++m.mismatches;
            std::fprintf(stderr, "[%s] mismatch t=%.6f server=%u predicted=%u auth=%u "
                         "pressed=%u held=%u underruns=+%u\n", options.label.c_str(),
                         now, s.serverTick, predicted->state.fireCounter, s.local.fireCounter,
                         predicted->cmd.pressed, predicted->cmd.held, delta);
        }
        bool present[MAX_PLAYERS]{};
        for (unsigned i = 0; i < s.remoteCount; ++i) {
            const auto& remote = s.remotes[i];
            if (remote.playerId >= MAX_PLAYERS || present[remote.playerId])
                throw std::runtime_error("invalid remote id");
            present[remote.playerId] = true;
            remotes[remote.playerId].Push(remote, s.serverTick, m);
        }
        for (unsigned i = 0; i < MAX_PLAYERS; ++i)
            if (!present[i] && !remotes[i].history.empty()) remotes[i] = Remote{};
        latest = s;
        lastReceive = now;
    }

    void Receive(const ENetPacket& packet, double now) {
        if (!packet.dataLength) return;
        const auto type = static_cast<PacketType>(packet.data[0]);
        if (!joined && type == PacketType::MAP_INFO && packet.dataLength == 1 + sizeof(MapInfo)) {
            MapInfo info{};
            std::memcpy(&info, packet.data + 1, sizeof(info));
            if (info.checksum != checksum) throw std::runtime_error("map checksum mismatch");
            const uint8_t join = static_cast<uint8_t>(PacketType::JOIN_REQUEST);
            Send(&join, 1, ENET_PACKET_FLAG_RELIABLE);
            joined = true;
        } else if (joined && type == PacketType::SNAPSHOT && packet.dataLength == 1 + sizeof(Snapshot)) {
            Snapshot s{};
            std::memcpy(&s, packet.data + 1, sizeof(s));
            Accept(s, now);
        }
    }

    sim::StepEvents Record(const InputCmd& cmd) {
        const auto events = sim::StepPlayer(current, cmd, latest.localTeam, world);
        history.Record(cmd, current);
        return events;
    }

    void Renumber(uint32_t p0) {
        // After a long stall the ring can start past the snapshot. Only the
        // retained suffix ending at P0-1 is needed to rewind.
        if (!history.Find(p0 - 1)) throw std::runtime_error("renumber target expired");
        uint32_t first = p0 - 1;
        while (TickNewer(first, latest.serverTick) && history.Find(first - 1)) --first;
        const auto previous = history;
        history.Clear();
        for (uint32_t tick = first; tick != p0; ++tick) {
            const auto* entry = previous.Find(tick);
            history.Record(entry->cmd, entry->state);
            current = entry->state;
            lastReal = entry->cmd;
        }
    }

    bool Resync(uint32_t base, double now) {
        const uint32_t p0 = input.ResyncTick(base, latest.serverTick, peer->roundTripTime / 1000.0);
        const int32_t d = static_cast<int32_t>(base + 1 - p0);
        uint32_t next = p0;
        const char* path = "";
        const auto action = InputClock::ActionFor(p0, base);
        switch (action) {
        case InputClock::ResyncAction::JUMP:
            path = "JUMP";
            ++m.jumps;
            for (uint32_t tick = base + 1; tick != p0; ++tick) {
                Record(sim::UnderrunCommand(lastReal.tick ? &lastReal : nullptr, tick,
                    lastReal.tick ? tick - lastReal.tick : 0, current.yaw, current.pitch));
            }
            accumulator = 0;
            break;
        case InputClock::ResyncAction::PAUSE:
            path = "PAUSE";
            ++m.pauses;
            accumulator -= d;
            next = base + 1;
            break;
        case InputClock::ResyncAction::RENUMBER:
            path = "RENUMBER";
            ++m.renumbers;
            Renumber(p0);
            accumulator = 0;
            break;
        }
        input.OnResync(next);
        std::fprintf(stderr, "[%s] resync t=%.6f server=%u base=%u path=%s d=%d lead=%.4f "
                     "target=%.2f p0=%u next=%u rtt_ms=%u\n", options.label.c_str(), now,
                     latest.serverTick, base, path, d, latest.inputLead, input.TargetLead(),
                     p0, next, peer->roundTripTime);
        return action != InputClock::ResyncAction::PAUSE;
    }

    bool Reconcile(double now, unsigned oldUnderruns) {
        const auto r = history.Reconcile(latest.serverTick, latest.local, latest.localTeam,
                                         world, current);
        if (!r.ignored && !r.needsResync) {
            ++m.comparable;
            m.maxError = std::max(m.maxError, r.positionError);
            if (r.fireRollback) ++m.rollbacks;
            if (r.corrected) {
                ++m.corrected;
                if (r.positionError >= 0.01f) ++m.large;
                if (m.hitchEnd >= 0) m.recovery = now - m.hitchEnd;
            }
        }
        streak = r.corrected ? streak + 1 : 0;
        m.longest = std::max(m.longest, streak);
        const uint32_t base = history.NewestTick() ? history.NewestTick() : latest.serverTick;
        input.OnSnapshot(latest.serverTick, latest.inputLead, latest.underruns, base);
        interp.OnSnapshot(latest.serverTick, now);
        const bool reset = input.NeedsResync() && Resync(base, now);
        if (r.corrected || m.underruns != oldUnderruns || now >= nextTrace) {
            std::fprintf(stderr, "[%s] trace t=%.6f server=%u lead=%.4f target=%.2f "
                         "underruns=+%u corrected=%d pos_m=%.6f delay_ms=%.3f\n",
                         options.label.c_str(), now, latest.serverTick, latest.inputLead,
                         input.TargetLead(), m.underruns - oldUnderruns, r.corrected,
                         r.positionError, interp.DelayTicks() * 1000 / sim::TICK_RATE);
            nextTrace = now + 1;
        }
        return reset;
    }

    void Predict() {
        InputCmd cmd = script.Next(options.script, current);
        cmd.tick = history.NewestTick() + 1;
        cmd.viewTick = static_cast<uint32_t>(view);
        cmd.viewFrac = static_cast<float>(view - cmd.viewTick);
        if (cmd.viewFrac >= 1) cmd.viewFrac = std::nextafter(1.0f, 0.0f);
        lastReal = cmd;
        if (Record(cmd).fired) {
            ++m.shots;
            if ((cmd.pressed & InputButtons::FIRE) && !(cmd.held & InputButtons::FIRE)) ++m.taps;
        }
        ++m.ticks;
        InputPacket packet{};
        while (packet.count < INPUT_REDUNDANCY && history.Find(cmd.tick - packet.count))
            ++packet.count;
        for (unsigned i = 0; i < packet.count; ++i)
            packet.cmds[i] = history.Find(cmd.tick + 1 - packet.count + i)->cmd;
        uint8_t bytes[1 + sizeof(packet)]{static_cast<uint8_t>(PacketType::INPUT)};
        std::memcpy(bytes + 1, &packet, sizeof(packet));
        Send(bytes, sizeof(bytes), ENET_PACKET_FLAG_UNSEQUENCED);
    }

    bool Frame(double now, double elapsed) {
        const uint32_t previous = latest.serverTick;
        const unsigned oldUnderruns = m.underruns;
        ENetEvent event{};
        int result;
        while ((result = enet_host_service(host, &event, 0)) > 0) {
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
                if (closing) return false;
                throw std::runtime_error(event.data == DisconnectReason::VERSION_MISMATCH
                    ? "version mismatch" : "unexpected disconnect");
            }
            if (event.type == ENET_EVENT_TYPE_RECEIVE) {
                Receive(*event.packet, now);
                enet_packet_destroy(event.packet);
            }
        }
        if (result < 0) throw std::runtime_error("ENet service failed");
        if (closing) {
            // The server may already have freed the slot and lost the final
            // ACK. Bound retries for this exhausted life only.
            if (now - lastReceive < 2) return true;
            std::fprintf(stderr, "[%s] disconnect timeout t=%.6f\n", options.label.c_str(), now);
            enet_peer_reset(peer);
            return false;
        }
        if (!latest.serverTick) return true;
        // A new prediction origin already accounts for the elapsed stall.
        if (previous != latest.serverTick && Reconcile(now, oldUnderruns))
            elapsed = 1.0 / options.hz;
        // Wait for authoritative exhaustion so the last shot can be compared.
        if (!latest.local.ammo && !latest.local.ammoReserve) {
            enet_peer_disconnect(peer, 0);
            enet_host_flush(host);
            closing = true;
            return true;
        }
        if (interp.Advance(now, latest.serverTick, view)) {
            m.delays.push_back(interp.DelayTicks() * 1000 / sim::TICK_RATE);
            for (auto& remote : remotes)
                if (!remote.history.empty()) remote.Render(view, m);
        }
        accumulator += elapsed * sim::TICK_RATE * input.TimeScale();
        for (int i = 0; i < 4 && accumulator >= 1; ++i) {
            accumulator -= 1;
            Predict();
        }
        return true;
    }
};

void Run(const Options& opt, ENetHost* host) {
    mapio::MapData map;
    if (!mapio::Read(opt.map.c_str(), map)) throw std::runtime_error("cannot read map");
    const auto world = sim::CollidersFromMap(map);
    const auto checksum = mapio::CollisionChecksum(map);
    ENetAddress addr{};
    if (enet_address_set_host(&addr, opt.host.c_str()) != 0) throw std::runtime_error("bad host");
    addr.port = opt.port;
    Metrics metrics;
    const auto start = Clock::now();
    double previous = 0;
    uint64_t frame = 0;
    while (previous < opt.seconds) {
        Session session(opt, world, metrics, host, addr, checksum);
        session.lastReceive = previous;
        for (;;) {
            std::this_thread::sleep_until(start + Seconds(double(++frame) / opt.hz));
            const double wall = Seconds(Clock::now() - start).count();
            frame = std::max(frame, static_cast<uint64_t>(wall * opt.hz));
            const double now = double(frame) / opt.hz;
            const double elapsed = now - previous;
            previous = now;
            if (resumed && metrics.hitchEnd < 0) {
                metrics.hitchEnd = now;
                std::fprintf(stderr, "[%s] resumed t=%.6f\n", opt.label.c_str(), now);
            }
            if (!session.Frame(now, elapsed)) break;
            if (now - session.lastReceive > 10) throw std::runtime_error("snapshot timeout");
            if (now >= opt.seconds) {
                enet_peer_disconnect_now(session.peer, 0);
                break;
            }
        }
    }
    if (!metrics.comparable || !metrics.ticks) throw std::runtime_error("no prediction samples");
    metrics.Print(opt.label);
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    if (!options.Parse(argc, argv)) {
        std::fprintf(stderr, "usage: bot_client --port 7900..7999 [--host H] [--secs S] "
                     "[--label L] [--script move|fire|all] [--map path] [--recv-quantize-hz N]\n");
        return 2;
    }
    std::signal(SIGUSR1, [](int) { resumed = 1; });
    if (enet_initialize() != 0) return 1;
    ENetHost* host = enet_host_create(nullptr, 1, 2, 0, 0);
    int result = 0;
    try {
        if (!host) throw std::runtime_error("host creation failed");
        Run(options, host);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[%s] %s\n", options.label.c_str(), error.what());
        result = 1;
    }
    if (host) enet_host_destroy(host);
    enet_deinitialize();
    return result;
}
