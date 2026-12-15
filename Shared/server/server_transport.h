#pragma once

#include <cstdint>

#include "../protocol.h"

enum class PlayerEventType : uint8_t { CONNECTED, JOINED, DISCONNECTED };

struct PlayerEvent {
    uint8_t playerId;
    PlayerEventType type;
};

struct TaggedInput {
    uint8_t playerId;
    InputPacket packet;
};

// One ordered queue carries both events and inputs. An input only applies to a
// slot that is joined at its position in the queue, so a command queued for a
// peer that then disconnected cannot reach the slot's next occupant.
struct TransportItem {
    bool isEvent;
    PlayerEvent event;
    TaggedInput input;
};

class IServerTransport {
public:
    virtual ~IServerTransport() = default;
    virtual bool Pop(TransportItem& item) = 0;
    virtual void SendSnapshot(uint8_t playerId, const Snapshot& snapshot) = 0;
    virtual void SendMapInfo(uint8_t playerId, const MapInfo& info) = 0;
    virtual void Flush() = 0;
};
