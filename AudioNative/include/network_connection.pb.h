#pragma once

// Minimal enum stub required by alliedmodders/s2sdk headers (inetchannel.h / ivengineserver2.h)
// without needing to compile protoc or generate full CS2 protobuf sources.
enum ENetworkDisconnectionReason : int {
    NETWORK_DISCONNECT_INVALID = 0,
};
