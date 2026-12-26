#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "wiistero/types.hpp"

namespace wiistero {
namespace protocol {

// Trystero 0.27.0 action wire constants (core/dist/action-wire.mjs, data-limits.mjs).
constexpr uint8_t kWireVersion = 3;
constexpr size_t kMaxActionFrameBytes = 16384;
constexpr size_t kMaxBulkFrameBytes = 65536;
constexpr size_t kMaxRoomFrameBytes = 17408;
constexpr uint64_t kTransferTimeoutMs = 120000;
constexpr uint64_t kPendingDataTimeoutMs = 10000;

enum FrameKind : uint8_t { kInline = 0, kOffer = 1, kChunk = 2, kAccepted = 3, kRejected = 4, kCancelled = 5 };
enum PayloadFormat : uint8_t { kText = 0, kJson = 1, kBinary = 2 };

constexpr size_t kInlineHeaderSize = 36;
constexpr size_t kOfferHeaderSize = 48;
constexpr size_t kControlHeaderSize = 6;
constexpr size_t kChunkHeaderSize = 14;
constexpr uint8_t kWideBulkFlag = 64;

/// Per-peer sending abstraction implemented by the core over a data channel.
class WireTransport {
public:
    virtual ~WireTransport() = default;
    virtual bool isOpen() const = 0;
    virtual size_t bufferedAmount() const = 0;
    /// 65536 if the SCTP association accepts 64 KiB messages, else 16384.
    virtual size_t maxBulkFrameBytes() const = 0;
    virtual bool sendFrame(const Bytes& frame) = 0;
};

struct WireMessage {
    std::string peerId;
    std::string type;
    uint8_t format = kText;
    uint64_t size = 0;
    std::optional<Json> metadata;
};

/// Registration for an action type (receive side).
struct WireRegistration {
    /// Delivers a fully received payload. Empty = no listener yet (messages are buffered).
    std::function<void(const std::string& peerId, Payload&& payload, std::optional<Json>&& metadata)> receiver;
    /// Return false to refuse a message before its payload is accepted.
    std::function<bool(const WireMessage&)> receiveGate;
    /// Return false to drop a received payload before it is decoded.
    std::function<bool(const std::string& peerId, const uint8_t* data, size_t len)> payloadFilter;
    /// Called when an incoming message is rejected locally (size limit, gate, timeout, cancel).
    std::function<void(const std::string& peerId, const std::optional<Json>& metadata, const std::string& reason)>
        onReject;
    std::function<void(const std::string& peerId, const std::optional<Json>& metadata, double progress)> onProgress;
    /// Optional filter for scoped actions (responses): return false to drop the message.
    std::function<bool(const std::string& peerId, const std::optional<Json>& metadata)> acceptScope;
    uint64_t maxPayloadBytes = UINT64_MAX;
    bool sendToPending = false;
    bool receiveWhilePending = false;
};

struct WireSend {
    std::string type;
    Payload data;
    std::vector<std::string> targets;
    bool explicitTargets = false;
    std::optional<Json> metadata;
    std::function<void(const std::string& peerId, double progress)> onProgress;
    std::function<void(const Status&)> onComplete;
    CancelToken cancel;
};

class ActionWire {
public:
    struct Deps {
        std::function<WireTransport*(const std::string& peerId, bool includePending)> resolveTransport;
        std::function<std::vector<std::string>(bool includePending)> getPeerIds;
        std::function<bool(const std::string& peerId, bool receiveWhilePending)> canReceiveFromPeer;
        std::function<void(const std::string& peerId, const std::string& reason, bool protocolViolation)> onPeerError;
        std::function<uint64_t()> nowMs;
        uint64_t maxReceiveBytes = 4ull * 1024 * 1024;
        size_t highWaterBytes = 256 * 1024;
    };

    explicit ActionWire(Deps deps);
    ~ActionWire();

    /// Registers (or fetches) the receive registration for an action type. Validates the name.
    /// Returns nullptr for invalid names or conflicting redefinitions.
    WireRegistration* registerAction(const std::string& type, bool sendToPending = false,
                                     bool receiveWhilePending = false, uint64_t maxPayloadBytes = UINT64_MAX);
    WireRegistration* find(const std::string& type);
    /// Call after changing `receiver` or `receiveGate` to flush buffered messages and queued bulk transfers.
    void registrationChanged(const std::string& type);

    static bool validType(const std::string& type);

    /// Starts sending; completion is reported through WireSend::onComplete (always called once).
    void send(WireSend request);

    /// Handles one data channel message.
    void handleData(const std::string& peerId, const uint8_t* data, size_t len);

    /// Drops all state for a peer; outgoing transfers fail as disconnected.
    void clearPeer(const std::string& peerId, const std::string& reason);

    /// Drives queued sends and timeouts. Call regularly (every few ms).
    void tick();
    bool hasPendingWork() const;

    /// Extracts the (type, metadata) of an action frame header without delivering it.
    static bool inspectHeader(const Bytes& frame, std::string& type);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace protocol
} // namespace wiistero
