#pragma once

#include <cstddef>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <enet/enet.h>

#include "net_limits.h"
#include "server/server_transport.h"

// The only ENet code in the server. Single-threaded: the game loop polls, the
// game server drains, and no lock is needed in between.
class ENetServerNetwork final : public IServerTransport {
public:
    ENetServerNetwork();
    ~ENetServerNetwork() override;

    bool Initialize(uint16_t port);
    void Finalize();

    void PollEvents(int timeoutMs);
    void RefillRecvBudgets();
    void ReportRecvStatsAndReset();
    size_t ConnectedCount() const { return m_ConnectedPeers.size(); }

    bool Pop(TransportItem& item) override;
    void SendSnapshot(uint8_t playerId, const Snapshot& snapshot) override;
    void SendMapInfo(uint8_t playerId, const MapInfo& info) override;
    void Flush() override;

private:
    void HandleEvent(ENetEvent& event);
    uint8_t AllocatePlayerId();

    ENetHost* m_pHost = nullptr;
    std::vector<ENetPeer*> m_ConnectedPeers;

    uint16_t m_Port = 7777;

    // A playerId is reserved on CONNECT so the peer can be sent MAP_INFO;
    // being in these maps is not the same as being in the match.
    std::unordered_map<ENetPeer*, uint8_t> m_PeerToPlayerId;
    std::unordered_map<uint8_t, ENetPeer*> m_PlayerIdToPeer;
    std::unordered_set<ENetPeer*> m_JoinedPeers;

    std::queue<TransportItem> m_Queue;

    uint32_t m_TotalSnapshotsSent = 0;

    // Diagnostic counters for the current report window (nothing is dropped
    // here); the token bucket is the limiter.
    std::unordered_map<ENetPeer*, uint32_t> m_PeerRecvCount;
    size_t m_QueueHighWater = 0;

    struct PeerBudget {
        float tokens = NetLimits::INPUT_BUCKET_DEPTH;
        uint32_t dropped = 0;
    };
    std::unordered_map<ENetPeer*, PeerBudget> m_PeerBudget;
};
