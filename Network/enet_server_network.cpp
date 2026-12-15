#include "enet_server_network.h"

#include <algorithm>
#include <cstring>

#include "input_decode.h"
#include "../server_log.h"

namespace {

TransportItem EventItem(uint8_t playerId, PlayerEventType type) {
    TransportItem item{};
    item.isEvent = true;
    item.event.playerId = playerId;
    item.event.type = type;
    return item;
}

} // namespace

ENetServerNetwork::ENetServerNetwork() = default;

ENetServerNetwork::~ENetServerNetwork() { Finalize(); }

bool ENetServerNetwork::Initialize(uint16_t port) {
    m_Port = port;
    if (enet_initialize() != 0) {
        SLOG_ERROR("Failed to initialize ENet.");
        return false;
    }

    ENetAddress address;
    address.host = ENET_HOST_ANY;
    address.port = m_Port;

    // One extra handshake slot lets a full room return SERVER_FULL.
    m_pHost = enet_host_create(&address, MAX_PLAYERS + 1, 2, 0, 0);
    if (m_pHost == nullptr) {
        SLOG_ERROR("Failed to create ENet server host on port %u.",
                   static_cast<unsigned>(m_Port));
        enet_deinitialize();
        return false;
    }

    // The cap also gates outbound sends, so it must hold the largest packet
    // we send (a Snapshot); net_limits.h guards that.
    m_pHost->maximumPacketSize = NetLimits::MAX_PACKET_BYTES;
    m_TotalSnapshotsSent = 0;
    SLOG_INFO("Listening on port %u.", static_cast<unsigned>(m_Port));
    return true;
}

void ENetServerNetwork::Finalize() {
    if (m_pHost == nullptr) {
        return;
    }
    for (ENetPeer* peer : m_ConnectedPeers) {
        enet_peer_disconnect_now(peer, DisconnectReason::SHUTDOWN);
    }
    m_ConnectedPeers.clear();
    m_PeerToPlayerId.clear();
    m_PlayerIdToPeer.clear();
    m_JoinedPeers.clear();
    m_PeerRecvCount.clear();
    m_PeerBudget.clear();
    while (!m_Queue.empty()) {
        m_Queue.pop();
    }
    enet_host_destroy(m_pHost);
    m_pHost = nullptr;
    enet_deinitialize();
    SLOG_INFO("Shut down.");
}

uint8_t ENetServerNetwork::AllocatePlayerId() {
    for (uint8_t id = 0; id < MAX_PLAYERS; ++id) {
        if (m_PlayerIdToPeer.find(id) == m_PlayerIdToPeer.end()) {
            return id;
        }
    }
    return 0xFF;
}

void ENetServerNetwork::PollEvents(int timeoutMs) {
    if (m_pHost == nullptr) {
        return;
    }
    if (timeoutMs < 0) {
        timeoutMs = 0;
    }

    ENetEvent event;
    int processed = 0;
    if (enet_host_service(m_pHost, &event,
                          static_cast<enet_uint32>(timeoutMs)) > 0) {
        HandleEvent(event);
        ++processed;
    }
    while (processed < NetLimits::MAX_EVENTS_PER_POLL &&
           enet_host_service(m_pHost, &event, 0) > 0) {
        HandleEvent(event);
        ++processed;
    }
}

void ENetServerNetwork::HandleEvent(ENetEvent& event) {
    switch (event.type) {
    case ENET_EVENT_TYPE_CONNECT: {
        if (event.data != PROTOCOL_VERSION) {
            SLOG_WARN("Rejecting connection from %x:%u: protocol %u, expected "
                      "%u",
                      event.peer->address.host, event.peer->address.port,
                      static_cast<unsigned>(event.data),
                      static_cast<unsigned>(PROTOCOL_VERSION));
            enet_peer_disconnect(event.peer, DisconnectReason::VERSION_MISMATCH);
            break;
        }
        const uint8_t playerId = AllocatePlayerId();
        if (playerId == 0xFF) {
            SLOG_WARN("Server full, rejecting connection.");
            enet_peer_disconnect(event.peer, DisconnectReason::SERVER_FULL);
            break;
        }
        m_ConnectedPeers.push_back(event.peer);
        m_PeerToPlayerId[event.peer] = playerId;
        m_PlayerIdToPeer[playerId] = event.peer;
        m_Queue.push(EventItem(playerId, PlayerEventType::CONNECTED));
        SLOG_INFO("Client connected as Player %u from %x:%u (not joined). "
                  "Total clients: %u",
                  static_cast<unsigned>(playerId), event.peer->address.host,
                  event.peer->address.port,
                  static_cast<unsigned>(m_ConnectedPeers.size()));
        break;
    }

    case ENET_EVENT_TYPE_DISCONNECT: {
        m_PeerRecvCount.erase(event.peer);
        m_PeerBudget.erase(event.peer);
        m_JoinedPeers.erase(event.peer);
        m_ConnectedPeers.erase(
            std::remove(m_ConnectedPeers.begin(), m_ConnectedPeers.end(),
                        event.peer),
            m_ConnectedPeers.end());
        const auto it = m_PeerToPlayerId.find(event.peer);
        if (it != m_PeerToPlayerId.end()) {
            const uint8_t playerId = it->second;
            m_PlayerIdToPeer.erase(playerId);
            m_PeerToPlayerId.erase(it);
            m_Queue.push(EventItem(playerId, PlayerEventType::DISCONNECTED));
            SLOG_INFO("Player %u disconnected. Total clients: %u",
                      static_cast<unsigned>(playerId),
                      static_cast<unsigned>(m_ConnectedPeers.size()));
        } else {
            SLOG_INFO("Unknown peer disconnected. Total clients: %u",
                      static_cast<unsigned>(m_ConnectedPeers.size()));
        }
        break;
    }

    case ENET_EVENT_TYPE_RECEIVE: {
        m_PeerRecvCount[event.peer]++;

        // Token bucket first: an over-budget packet is dropped before any
        // parsing or queueing, which is what bounds the app-side work.
        PeerBudget& budget = m_PeerBudget[event.peer];
        if (budget.tokens < 1.0f) {
            budget.dropped++;
            enet_packet_destroy(event.packet);
            break;
        }
        budget.tokens -= 1.0f;

        const auto peerIt = m_PeerToPlayerId.find(event.peer);
        if (peerIt != m_PeerToPlayerId.end() && event.packet->dataLength >= 1) {
            const uint8_t playerId = peerIt->second;
            const PacketType type =
                static_cast<PacketType>(event.packet->data[0]);

            if (type == PacketType::INPUT &&
                event.packet->dataLength == 1 + sizeof(InputPacket)) {
                InputPacket decoded{};
                if (DecodeInputPacket(event.packet->data + 1,
                                      event.packet->dataLength - 1, decoded)) {
                    TransportItem item{};
                    item.isEvent = false;
                    item.input.playerId = playerId;
                    item.input.packet = decoded;
                    m_Queue.push(item);
                    if (m_Queue.size() > m_QueueHighWater) {
                        m_QueueHighWater = m_Queue.size();
                    }
                }
            } else if (type == PacketType::JOIN_REQUEST &&
                       event.packet->dataLength == 1) {
                // Once per connection: a repeated request must not respawn a
                // live player or re-trigger the ENDED rearm.
                if (m_JoinedPeers.insert(event.peer).second) {
                    m_Queue.push(EventItem(playerId, PlayerEventType::JOINED));
                }
            }
        }
        enet_packet_destroy(event.packet);
        break;
    }

    default:
        break;
    }
}

bool ENetServerNetwork::Pop(TransportItem& item) {
    if (m_Queue.empty()) {
        return false;
    }
    item = m_Queue.front();
    m_Queue.pop();
    return true;
}

void ENetServerNetwork::SendSnapshot(uint8_t playerId,
                                     const Snapshot& snapshot) {
    const auto it = m_PlayerIdToPeer.find(playerId);
    if (it == m_PlayerIdToPeer.end() || m_pHost == nullptr) {
        return;
    }

    uint8_t buffer[1 + sizeof(Snapshot)];
    buffer[0] = static_cast<uint8_t>(PacketType::SNAPSHOT);
    std::memcpy(buffer + 1, &snapshot, sizeof(Snapshot));

    ENetPacket* packet = enet_packet_create(buffer, sizeof(buffer),
                                            ENET_PACKET_FLAG_UNSEQUENCED);
    if (packet == nullptr) {
        return;
    }
    if (enet_peer_send(it->second, 1, packet) != 0) {
        enet_packet_destroy(packet);
        return;
    }
    ++m_TotalSnapshotsSent;
}

void ENetServerNetwork::SendMapInfo(uint8_t playerId, const MapInfo& info) {
    const auto it = m_PlayerIdToPeer.find(playerId);
    if (it == m_PlayerIdToPeer.end() || m_pHost == nullptr) {
        return;
    }

    uint8_t buffer[1 + sizeof(MapInfo)];
    buffer[0] = static_cast<uint8_t>(PacketType::MAP_INFO);
    std::memcpy(buffer + 1, &info, sizeof(MapInfo));

    ENetPacket* packet =
        enet_packet_create(buffer, sizeof(buffer), ENET_PACKET_FLAG_RELIABLE);
    if (packet == nullptr) {
        return;
    }
    if (enet_peer_send(it->second, 1, packet) != 0) {
        enet_packet_destroy(packet);
        return;
    }
}

void ENetServerNetwork::Flush() {
    if (m_pHost != nullptr) {
        enet_host_flush(m_pHost);
    }
}

void ENetServerNetwork::RefillRecvBudgets() {
    for (auto& pair : m_PeerBudget) {
        const float tokens =
            pair.second.tokens + NetLimits::INPUT_BUCKET_REFILL_PER_TICK;
        pair.second.tokens = tokens > NetLimits::INPUT_BUCKET_DEPTH
                                 ? NetLimits::INPUT_BUCKET_DEPTH
                                 : tokens;
    }
}

void ENetServerNetwork::ReportRecvStatsAndReset() {
    uint32_t maxCount = 0;
    uint8_t maxPlayer = 0xFF;
    for (const auto& pair : m_PeerRecvCount) {
        if (pair.second > maxCount) {
            maxCount = pair.second;
            const auto it = m_PeerToPlayerId.find(pair.first);
            maxPlayer = (it != m_PeerToPlayerId.end()) ? it->second : 0xFF;
        }
    }

    SLOG_INFO("Net: queuePeak=%zu | maxRecv/peer=%u (Player %u)",
              m_QueueHighWater, maxCount, static_cast<unsigned>(maxPlayer));

    for (auto& pair : m_PeerBudget) {
        if (pair.second.dropped > 0) {
            const auto it = m_PeerToPlayerId.find(pair.first);
            const uint8_t playerId =
                (it != m_PeerToPlayerId.end()) ? it->second : 0xFF;
            SLOG_WARN("Peer throttled: Player %u dropped %u over-budget packets "
                      "(~1s)",
                      static_cast<unsigned>(playerId), pair.second.dropped);
            pair.second.dropped = 0;
        }
    }

    m_PeerRecvCount.clear();
    m_QueueHighWater = 0;
}
