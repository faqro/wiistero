#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/executor.hpp"
#include "protocol/action_wire.hpp"
#include "protocol/handshake.hpp"
#include "signaling/relay.hpp"
#include "webrtc/peer.hpp"
#include "wiistero/action.hpp"
#include "wiistero/client.hpp"
#include "wiistero/room.hpp"

namespace wiistero {
namespace detail {

using WireMessageAlias = protocol::WireMessage;

// ------------------------------------------------------------------ Engine

/// The networking thread: tasks, timers and per-room tick callbacks.
class Engine : public core::Executor {
public:
    explicit Engine(bool useWorker);
    ~Engine() override;

    void start();
    void stop();
    bool hasWorker() const { return useWorker_; }

    void post(std::function<void()> fn) override;
    uint64_t schedule(uint64_t delayMs, std::function<void()> fn) override;
    void cancel(uint64_t timerId) override;
    uint64_t nowMs() const override;

    /// Runs queued tasks, due timers and tickers once; waits up to waitMs for new work.
    void runOnce(uint32_t waitMs);
    uint64_t addTicker(std::function<void()> fn);
    void removeTicker(uint64_t id);

private:
    void loop();
    bool useWorker_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> tasks_;

    struct Timer {
        uint64_t id;
        uint64_t due;
        std::function<void()> fn;
    };
    std::vector<Timer> timers_;
    uint64_t nextTimerId_ = 1;
    std::vector<std::pair<uint64_t, std::function<void()>>> tickers_;
    uint64_t nextTickerId_ = 1;
    std::mutex runMutex_; // serializes runOnce() between the worker and manual pumping
    std::set<uint64_t> cancelledWhileFiring_;

    // Scratch state reused by every runOnce() (guarded by runMutex_) so an idle pass allocates nothing.
    std::deque<std::function<void()>> taskBatch_;
    std::vector<Timer> due_;
    std::vector<std::function<void()>> tickSnapshot_; // copy of tickers_ taken when tickersVersion_ changes
    uint64_t tickersVersion_ = 1;                     // guarded by mutex_
    uint64_t snapshotVersion_ = 0;
};

// ----------------------------------------------------------------- Shared state

template <typename T>
struct HandlerList {
    std::vector<std::pair<uint64_t, std::function<void(const T&)>>> items;
    uint64_t next = 1;
};

class RoomCore;
struct ActionCore;
struct RequestCore;

/// State shared between the game thread (public Room) and the networking thread (RoomCore).
struct RoomShared : std::enable_shared_from_this<RoomShared> {
    std::mutex mutex;
    struct QueuedEvent {
        bool isMessage;
        std::function<void()> fn;
    };
    std::deque<QueuedEvent> events; ///< ordered; join/leave/errors are never dropped, messages are bounded
    size_t queuedMessages = 0;
    size_t maxQueuedMessages = 256;
    size_t droppedMessages = 0;
    std::atomic<bool> overflowReported{false};

    HandlerList<PeerEvent> peerJoin, peerLeave;
    HandlerList<UserEvent> userJoin, userLeave;
    HandlerList<ErrorInfo> error;
    HandlerList<ConnectionStateEvent> connState;
    HandlerList<RelayStateEvent> relayState;

    std::string roomId;
    SelfInfo self;
    std::vector<PeerInfo> peers;
    std::atomic<bool> joined{false};
    /// Set by Room::join(), cleared by Room::leave(): RoomCore holds a strong reference back to this object, so keeping it
    /// after the room has left would be a reference cycle (the whole room, its relays and the CA-bundle copies would leak).
    std::shared_ptr<RoomCore> core;
    std::shared_ptr<Engine> engine;
    std::map<std::string, std::shared_ptr<ActionCore>> actions;
    std::map<std::string, std::shared_ptr<RequestCore>> requests;

    template <typename T>
    Unsubscribe add(HandlerList<T> RoomShared::*list, std::function<void(const T&)> fn) {
        std::lock_guard<std::mutex> lock(mutex);
        uint64_t id = (this->*list).next++;
        (this->*list).items.emplace_back(id, std::move(fn));
        std::weak_ptr<RoomShared> weak = weak_from_this();
        return [weak, list, id] {
            if (auto s = weak.lock()) {
                std::lock_guard<std::mutex> l(s->mutex);
                auto& v = (s.get()->*list).items;
                v.erase(std::remove_if(v.begin(), v.end(), [id](const auto& p) { return p.first == id; }), v.end());
            }
        };
    }

    template <typename T>
    void emit(HandlerList<T> RoomShared::*list, T value) {
        // Weak: the queue lives in this object, so a strong capture would be a reference cycle (leak) for events still queued when the Room is destroyed.
        std::weak_ptr<RoomShared> weakSelf = weak_from_this();
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back({false, [weakSelf, list, value = std::move(value)] {
                              auto self = weakSelf.lock();
                              if (!self) return;
                              std::vector<std::function<void(const T&)>> fns;
                              {
                                  std::lock_guard<std::mutex> l(self->mutex);
                                  for (auto& p : (self.get()->*list).items) fns.push_back(p.second);
                              }
                              for (auto& f : fns) f(value);
                          }});
    }

    void pushControl(std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back({false, std::move(fn)});
    }
    bool pushMessage(std::function<void()> fn) {
        std::lock_guard<std::mutex> lock(mutex);
        if (queuedMessages >= maxQueuedMessages) {
            droppedMessages++;
            return false;
        }
        queuedMessages++;
        events.push_back({true, std::move(fn)});
        return true;
    }
};

// ----------------------------------------------------------------- Actions

struct ActionCore {
    std::string name;
    /// Weak: RoomShared owns its actions, so a strong back-reference would be a cycle that keeps a left room alive forever.
    std::weak_ptr<RoomShared> shared;
    std::mutex mutex;
    std::vector<std::pair<uint64_t, Action::MessageHandler>> handlers;
    std::vector<std::pair<uint64_t, Action::RawHandler>> rawHandlers;
    std::vector<std::pair<uint64_t, Action::ProgressHandler>> progressHandlers;
    Action::ReceiveGate gate;
    Action::PayloadFilter filter;
    uint64_t nextId = 1;
    bool hasListeners() {
        std::lock_guard<std::mutex> l(mutex);
        return !handlers.empty() || !rawHandlers.empty();
    }
};

struct RequestCore {
    std::string name;
    std::weak_ptr<RoomShared> shared; ///< weak for the same reason as ActionCore::shared
    std::mutex mutex;
    RequestAction::RequestHandler handler;
    Action::ReceiveGate gate;
};

// ----------------------------------------------------------------- Room core

/// Everything that runs on the networking thread for one joined room.
class RoomCore : public std::enable_shared_from_this<RoomCore> {
public:
    RoomCore(Engine& engine, WiisteroConfig config, std::string roomId, std::shared_ptr<RoomShared> shared,
             std::shared_ptr<protocol::EndpointIdentity> endpoint, std::shared_ptr<UserIdentity> user);
    ~RoomCore();

    /// Derives keys, starts relays and begins announcing. Engine thread.
    void start();
    /// Graceful leave (announces @_leave, then closes everything); `done` runs on the engine thread.
    void leave(std::function<void()> done);
    bool isLeft() const { return phase_ == Phase::Left; }

    // ---- API used by the public handles; engine thread only
    void registerAction(const std::shared_ptr<ActionCore>& core);
    void refreshAction(const std::shared_ptr<ActionCore>& core);
    void registerRequest(const std::shared_ptr<RequestCore>& core);
    void refreshRequest(const std::shared_ptr<RequestCore>& core);
    void sendWire(protocol::WireSend request);
    void ping(const std::string& peerId, uint32_t timeoutMs, std::function<void(const Status&, uint32_t)> cb);
    void sendRequest(const std::string& type, Payload data, RequestOptions options,
                     std::function<void(const RequestResult&)> cb);

private:
    enum class Phase { Active, Leaving, Left };

    // -------- signaling state (port of signal-handler.ts)
    struct RelaySlotState {
        enum Phase { None, Reserved, Retrying, Exhausted } phase = None;
        uint64_t retryTimer = 0;
        std::function<void(const webrtc::Signal&)> sendCandidate;
    };
    struct ReplayState {
        std::string offer, offerId;
        std::vector<std::string> messages;
        std::vector<uint64_t> lastSentAt;
        std::vector<std::function<void(const std::string&)>> relays;
    };
    struct PeerState {
        enum class Out { Idle, Allocating, Advertising, Answered } out = Out::Idle;
        std::shared_ptr<webrtc::Peer> outPeer;
        std::string outOfferId, outOfferSdp;
        uint64_t outExpiry = 0;
        std::vector<webrtc::Signal> buffered;
        std::vector<std::function<void(bool)>> allocWaiters;
        uint64_t allocToken = 0;

        enum class In { Idle, Answering } in = In::Idle;
        std::shared_ptr<webrtc::Peer> inPeer;
        std::string inOfferId;
        uint64_t inExpiry = 0;
        bool didSendAnswer = false;
        std::shared_ptr<ReplayState> replay;

        bool connected = false;
        std::shared_ptr<webrtc::Peer> connectedPeer;
        uint64_t unhealthySince = 0;

        std::vector<RelaySlotState> slots;
        std::vector<uint64_t> counterAnnounceAt;
        bool didReportFailure = false;
    };

    struct RelaySlot {
        std::unique_ptr<signaling::Relay> relay;
        bool announcing = false;
        uint64_t announceTimer = 0;
        int attempts = 0;
        uint64_t gen = 0;
    };

    // -------- room-level peer sessions (port of room.ts direct sessions + handshake manager)
    class Transport;
    struct PeerEntry {
        std::shared_ptr<webrtc::Peer> peer;
        std::shared_ptr<Transport> transport;
        std::unique_ptr<protocol::IdentityHandshake> hs;
        enum class Phase { Running, AwaitingRemoteReady, PreparingReady, AwaitingPeerReady, Active } phase = Phase::Running;
        bool isInitiator = false;
        bool remoteReady = false;
        bool active = false;
        std::string userId;
        uint64_t hsTimer = 0;
    };

    // ---- relays & announcing
    void setupRelays();
    void onRelayReady(size_t i, bool reconnect);
    void queueAnnounce(size_t i, uint64_t gen);
    void requeueAnnounce();
    void scheduleReannounce();
    void evaluateRelayHealth();
    void sendVia(size_t relayId, const std::string& topic, const std::string& payload);
    const std::string& peerTopicOf(const std::string& peerId);

    // ---- signal handler
    void onRelayMessage(size_t relayId, const std::string& topic, const std::string& msg);
    void handleAnnouncement(size_t relayId, const std::string& peerId, int retryAttempt);
    void handleOffer(size_t relayId, const std::string& peerId, const std::string& offer, const std::string& offerId);
    void handleCandidate(const std::string& peerId, const std::string& candidate, const std::string& offerId);
    void handleAnswer(const std::string& peerId, const std::string& answer, const std::string& offerId);
    void sendDirectPing(size_t relayId, const std::string& peerId);
    void replayExistingAnswerIfMatch(PeerState& state, size_t relayId, const std::string& peerId,
                                     const std::string& offer, const std::string& offerId);
    void ensureOffer(const std::string& peerId, std::function<void(bool)> cont);
    void bindOfferPeerHandlers(const std::string& peerId, const std::shared_ptr<webrtc::Peer>& peer, bool withSignal,
                               const std::string& offerId);
    void transitionOutboundToAnswered(PeerState& state, const std::string& peerId,
                                      const std::shared_ptr<webrtc::Peer>& peer, const std::string& offerId);
    void connectPeer(const std::shared_ptr<webrtc::Peer>& peer, const std::string& peerId);
    void disconnectPeer(const std::shared_ptr<webrtc::Peer>& peer, const std::string& peerId);
    void reportSdpFailure(PeerState& state, const std::string& peerId);
    void reportDecryptErr(const std::string& peerId, const std::string& stage);
    std::shared_ptr<webrtc::Peer> createPeer(bool initiator, const std::string& remoteId);
    std::shared_ptr<webrtc::Peer> createPeer(bool initiator, std::shared_ptr<std::string> remoteIdRef);

    // ---- advertised offers (tracker strategies: Trystero's createStrategy offer pool, see Torrent)
    struct PoolEntry {
        std::shared_ptr<webrtc::Peer> peer;
        std::shared_ptr<std::string> remoteId; ///< filled in when an answer claims the offer
        std::string encryptedOffer;
        uint64_t createdAt = 0;
    };
    void collectPoolOffers(std::function<void(std::vector<signaling::Relay::PooledOffer>)> cb);
    std::vector<signaling::Relay::PooledOffer> poolSnapshot() const;
    void prunePool();
    void clearPool();
    bool handlePooledAnswer(const std::string& peerId, const std::string& answer, const std::string& offerId);

    PeerState& getState(const std::string& peerId);
    PeerState* findState(const std::string& peerId);
    void prunePeerStates();
    bool isStateIdle(const PeerState& s) const;
    bool hasOutboundActivity(const PeerState& s) const;
    bool hasLiveOutboundOffer(const PeerState& s, const webrtc::Peer* peer = nullptr,
                              const std::string* offerId = nullptr) const;
    bool atPendingCap(const std::string& excludePeerId) const;
    void resetOfferState(PeerState& s);
    void resetAnsweringState(PeerState& s);
    void clearAnswering(PeerState& s, const std::shared_ptr<webrtc::Peer>& peer);
    void clearConnectedPeer(PeerState& s);
    void detachConnectedPeer(PeerState& s, const webrtc::Peer* peer);
    void markPeerConnected(PeerState& s, const std::shared_ptr<webrtc::Peer>& peer);
    void clearRelaySlots(PeerState& s);
    void freezeRelayRetries(PeerState& s);
    void destroyAlive(const std::shared_ptr<webrtc::Peer>& p);
    void cancelTimer(uint64_t& id);

    // ---- sessions & handshake
    void onPeerConnected(const std::shared_ptr<webrtc::Peer>& peer, const std::string& id);
    void onHandshakeData(const std::string& id, const Json& msg);
    void afterHandshakeStep(const std::string& id, protocol::IdentityHandshake::State st);
    void beginPreparingReady(const std::string& id);
    void onReadyFrame(const std::string& id, const Payload& payload);
    void activatePeer(const std::string& id);
    void failHandshake(const std::string& id, const std::string& reason);
    void exitPeer(const std::string& id, const webrtc::Peer* peer, const std::string& reason, bool reannounce = true);
    void rejectPeerFull(const std::string& id);
    bool isFullForPeer(const std::string& id, const std::string& userId) const;
    size_t countActivePeersForUser(const std::string& uid, const std::string& excludeId) const;
    std::string userIdOf(const std::string& peerId) const;
    void updateSnapshot();
    void emitError(const std::string& code, const std::string& message, const std::string& peerId = "");
    void sendInternal(const std::string& type, Payload data, const std::string& target);

    // ---- actions
    void setupInternalActions();
    void deliverRequest(const std::shared_ptr<RequestCore>& rc, const std::string& peerId, Payload&& payload,
                        std::optional<Json>&& meta);
    void respond(const std::string& peerId, const std::string& requestId, std::optional<Payload> response,
                 const std::string& error);
    void tick();
    protocol::WireTransport* transportFor(const std::string& id, bool includePending);

    struct Waiter {
        std::string peerId;
        std::string type;
        std::function<void(const RequestResult&)> cb;
        uint64_t timer = 0;
        CancelToken cancel;
    };
    void finishWaiter(const std::string& id, RequestResult result);
    void installRegistration(const std::shared_ptr<ActionCore>& core);
    void reportQueueOverflow();

    Engine& engine_;
    WiisteroConfig cfg_;
    std::string roomId_;
    std::shared_ptr<RoomShared> shared_;
    std::shared_ptr<protocol::EndpointIdentity> endpoint_;
    std::shared_ptr<UserIdentity> user_;
    std::string selfId_;
    std::string rootTopic_, selfTopic_;
    Bytes key_;
    std::shared_ptr<crypto::SchnorrKey> signer_;
    Phase phase_ = Phase::Active;
    uint64_t tickerId_ = 0;
    uint64_t reannounceTimer_ = 0;
    bool relayFailedReported_ = false;

    std::vector<RelaySlot> slots_;
    std::map<std::string, PeerState> states_;
    std::map<std::string, PoolEntry> offerPool_;
    bool poolGenerating_ = false;
    std::shared_ptr<webrtc::Peer> poolPending_; // keeps the offer being prepared alive
    std::vector<std::function<void(std::vector<signaling::Relay::PooledOffer>)>> poolWaiters_;
    std::map<std::string, PeerEntry> entries_;
    std::map<std::string, std::string> peerTopicCache_;
    std::map<std::string, std::string> reservedByPeer_;

    std::unique_ptr<protocol::ActionWire> wire_;
    std::map<std::string, std::shared_ptr<ActionCore>> actionCores_;
    std::map<std::string, std::shared_ptr<RequestCore>> requestCores_;
    std::map<std::string, Waiter> waiters_;
    std::map<std::string, int> activeRequests_;
    std::set<std::string> pendingRequestIds_;
    std::vector<std::function<void()>> leaveDone_;
};

} // namespace detail
} // namespace wiistero
