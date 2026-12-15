#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "server/server_transport.h"

// Test transport: one ordered queue for events and inputs, with every outbound
// packet kept so a test can assert on what the server sent.
class FakeTransport final : public IServerTransport {
public:
    struct SentSnapshot {
        uint8_t playerId;
        Snapshot snapshot;
    };
    struct SentMapInfo {
        uint8_t playerId;
        MapInfo info;
    };

    void PushEvent(uint8_t playerId, PlayerEventType type) {
        TransportItem item{};
        item.isEvent = true;
        item.event.playerId = playerId;
        item.event.type = type;
        queue.push_back(item);
    }

    void PushInput(uint8_t playerId, const InputPacket& packet) {
        TransportItem item{};
        item.isEvent = false;
        item.input.playerId = playerId;
        item.input.packet = packet;
        queue.push_back(item);
    }

    bool Pop(TransportItem& out) override {
        if (queue.empty()) {
            return false;
        }
        out = queue.front();
        queue.pop_front();
        return true;
    }

    void SendSnapshot(uint8_t playerId, const Snapshot& snapshot) override {
        snapshots.push_back({playerId, snapshot});
    }

    void SendMapInfo(uint8_t playerId, const MapInfo& info) override {
        mapInfos.push_back({playerId, info});
    }

    void Flush() override { ++flushes; }

    const Snapshot* LastSnapshot(uint8_t playerId) const {
        for (std::size_t i = snapshots.size(); i > 0; --i) {
            if (snapshots[i - 1].playerId == playerId) {
                return &snapshots[i - 1].snapshot;
            }
        }
        return nullptr;
    }

    std::size_t CountSnapshots(uint8_t playerId) const {
        std::size_t count = 0;
        for (const SentSnapshot& sent : snapshots) {
            if (sent.playerId == playerId) {
                ++count;
            }
        }
        return count;
    }

    std::deque<TransportItem> queue;
    std::vector<SentSnapshot> snapshots;
    std::vector<SentMapInfo> mapInfos;
    int flushes = 0;
};
