// Signaling state machine: port of Trystero 0.27.0 core/dist/strategy.mjs (announce loop) and
// signal-handler.mjs (offer/answer/candidate exchange, glare resolution, retries, expiry).
#include <cstring>
#include <map>
#include <mutex>
#include "core/room_core.hpp"
#include "protocol/trystero.hpp"
#include "utils/util.hpp"
#include "wiistero/log.hpp"
#include "wiistero/transports/custom.hpp"

namespace wiistero {
namespace detail {

namespace {
constexpr uint64_t kOfferTtlMs = 57333;
// How long a connection attempt may take after the offer/answer exchange before it is abandoned (Trystero uses 23.333 s;
// this is a local timer, not part of the wire format). Slow consoles (the Nintendo DS needs well over 20 s for the DTLS
// handshake) need longer, and the peer that waits for them is often a fast one, so the default is generous.
#ifndef WIISTERO_CONNECT_TTL_MS
#define WIISTERO_CONNECT_TTL_MS 60000
#endif
constexpr uint64_t kOfferPostAnswerTtlMs = WIISTERO_CONNECT_TTL_MS;
constexpr uint64_t kAnsweringTtlMs = WIISTERO_CONNECT_TTL_MS;
constexpr uint64_t kDisconnectedGraceMs = 7533;
constexpr size_t kOfferIdSize = 12;
constexpr size_t kMaxSignalMessageChars = 131072;
constexpr size_t kMaxSignalSdpChars = 65536;
constexpr size_t kMaxSignalCandidateChars = 4096;
constexpr size_t kMaxTrackedPeers = 256;
constexpr uint64_t kSteadyAnnounceMs = 60000;
constexpr uint64_t kAnnounceIntervalMs = 5333;
constexpr uint64_t kWarmupMs[3] = {233, 533, 1333};

bool validSignalId(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (unsigned char c : s) {
        if (!(std::isalnum(c) || c == '_' || c == '.' || c == '~' || c == ':' || c == '!' || c == '-')) return false;
    }
    return true;
}

bool hasUrlScheme(const std::vector<IceServer>& servers, const char* a, const char* b) {
    for (const auto& s : servers)
        for (const auto& u : s.urls) {
            std::string l = u;
            for (auto& c : l) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (l.rfind(a, 0) == 0 || l.rfind(b, 0) == 0) return true;
        }
    return false;
}
} // namespace

// ------------------------------------------------------------------- lifecycle

RoomCore::RoomCore(Engine& engine, WiisteroConfig config, std::string roomId, std::shared_ptr<RoomShared> shared,
                   std::shared_ptr<protocol::EndpointIdentity> endpoint, std::shared_ptr<UserIdentity> user)
    : engine_(engine), cfg_(std::move(config)), roomId_(std::move(roomId)), shared_(std::move(shared)),
      endpoint_(std::move(endpoint)), user_(std::move(user)) {
    selfId_ = endpoint_->peerId;
    rootTopic_ = protocol::rootTopic(cfg_.appId, roomId_);
    selfTopic_ = protocol::peerTopic(cfg_.appId, roomId_, selfId_);
}

RoomCore::~RoomCore() = default;

void RoomCore::start() {
    key_ = protocol::deriveRoomKey(cfg_.password, cfg_.appId, roomId_);
    if (key_.empty()) {
        emitError("identity-failed", "failed to derive room key");
        return;
    }
    std::weak_ptr<RoomCore> weak = weak_from_this();
    protocol::ActionWire::Deps deps;
    deps.resolveTransport = [weak](const std::string& id, bool includePending) -> protocol::WireTransport* {
        auto self = weak.lock();
        return self ? self->transportFor(id, includePending) : nullptr;
    };
    deps.getPeerIds = [weak](bool includePending) {
        std::vector<std::string> ids;
        if (auto self = weak.lock())
            for (auto& kv : self->entries_)
                if (kv.second.active || includePending) ids.push_back(kv.first);
        return ids;
    };
    deps.canReceiveFromPeer = [weak](const std::string& id, bool receiveWhilePending) {
        auto self = weak.lock();
        if (!self) return false;
        auto it = self->entries_.find(id);
        return it != self->entries_.end() && (it->second.active || receiveWhilePending);
    };
    deps.onPeerError = [weak](const std::string& id, const std::string& reason, bool) {
        auto self = weak.lock();
        if (!self) return;
        if (self->entries_.count(id)) self->emitError("peer-error", reason, id);
        self->exitPeer(id, nullptr, reason);
    };
    deps.nowMs = [this] { return engine_.nowMs(); };
    deps.maxReceiveBytes = cfg_.limits.maxReceiveBytes;
    deps.highWaterBytes = cfg_.limits.maxBufferedBytesPerPeer;
    wire_ = std::make_unique<protocol::ActionWire>(deps);
    setupInternalActions();

    if (cfg_.strategy == SignalingStrategy::Torrent) cfg_.trickleIce = false; // offers are advertised complete (Trystero's torrent default)
    if (cfg_.strategy == SignalingStrategy::Nostr) {
        signer_ = std::make_shared<crypto::SchnorrKey>();
        if (!crypto::schnorrKeygen(*signer_)) {
            emitError("identity-failed", "failed to create Nostr signing key");
            return;
        }
    }
    setupRelays();
    tickerId_ = engine_.addTicker([weak] {
        if (auto self = weak.lock()) self->tick();
    });
}

void RoomCore::tick() {
    if (phase_ == Phase::Left) return;
    uint64_t now = engine_.nowMs();
    for (auto& s : slots_) s.relay->poll(now);
    if (wire_) wire_->tick();
    // Cancelled requests.
    std::vector<std::string> cancelled;
    for (auto& kv : waiters_)
        if (kv.second.cancel.cancelled()) cancelled.push_back(kv.first);
    for (auto& id : cancelled) {
        RequestResult r;
        r.status = Status::failure(ErrorKind::Aborted, "operation aborted");
        finishWaiter(id, std::move(r));
    }
    evaluateRelayHealth();
}

void RoomCore::cancelTimer(uint64_t& id) {
    if (id) {
        engine_.cancel(id);
        id = 0;
    }
}

void RoomCore::emitError(const std::string& code, const std::string& message, const std::string& peerId) {
    if (phase_ == Phase::Left) return;
    ErrorInfo e;
    e.code = code;
    e.message = message;
    e.peerId = peerId;
    e.appId = cfg_.appId;
    e.roomId = roomId_;
    e.turnConfigured = hasUrlScheme(webrtc::resolveIceServers(cfg_.ice), "turn:", "turns:");
    shared_->emit(&RoomShared::error, std::move(e));
}

// -------------------------------------------------------------------- relays

void RoomCore::setupRelays() {
    std::vector<std::string> urls = cfg_.relay.urls;
    switch (cfg_.strategy) {
    case SignalingStrategy::Nostr:
        if (urls.empty()) {
            uint32_t n = cfg_.relay.redundancy ? cfg_.relay.redundancy : 5;
            urls = util::shuffleSeeded(defaultNostrRelays(), util::hash32(cfg_.appId));
            if (urls.size() > n) urls.resize(n);
        }
        break;
    case SignalingStrategy::MQTT:
        if (urls.empty()) {
            uint32_t n = cfg_.relay.redundancy ? cfg_.relay.redundancy : 4;
            urls = defaultMqttBrokers();
            if (urls.size() > n) urls.resize(n);
        }
        break;
    case SignalingStrategy::Torrent:
        if (urls.empty()) {
            uint32_t n = cfg_.relay.redundancy ? cfg_.relay.redundancy : 3;
            urls = defaultTorrentTrackers();
            if (urls.size() > n) urls.resize(n);
        }
        break;
    case SignalingStrategy::Supabase:
        // One Realtime connection: the project URL is the appId.
        if (cfg_.relay.supabaseKey.empty()) {
            emitError("relay-failed", "the Supabase strategy needs RelayConfig::supabaseKey (the project's anon key)");
            return;
        }
        urls = {cfg_.appId};
        break;
    case SignalingStrategy::Firebase:
        urls = {cfg_.appId};
        break;
    case SignalingStrategy::Custom:
        if (!cfg_.relay.customFactory) {
            emitError("relay-failed", "the Custom strategy needs RelayConfig::customFactory");
            return;
        }
        if (urls.empty()) urls = {""};
        break;
    case SignalingStrategy::WsRelay:
    default:
        if (urls.empty()) {
            emitError("relay-failed", "this signaling strategy has no default relays: set RelayConfig::urls");
            return;
        }
        break;
    }
    std::weak_ptr<RoomCore> weak = weak_from_this();
    slots_.resize(urls.size());
    for (size_t i = 0; i < urls.size(); i++) {
        auto& slot = slots_[i];
        switch (cfg_.strategy) {
        case SignalingStrategy::Nostr:
            slot.relay = signaling::makeNostrRelay(urls[i], cfg_.tls, cfg_.relay.automaticReconnect, signer_);
            break;
        case SignalingStrategy::WsRelay:
            slot.relay = signaling::makeWsRelay(urls[i], cfg_.tls, cfg_.relay.automaticReconnect);
            break;
        case SignalingStrategy::Supabase:
            slot.relay = signaling::makeSupabaseRelay(cfg_.appId, cfg_.relay.supabaseKey, cfg_.tls, cfg_.relay.automaticReconnect);
            break;
        case SignalingStrategy::Firebase:
            slot.relay = signaling::makeFirebaseRelay(cfg_.appId, cfg_.relay.firebasePath.empty() ? "__trystero__" : cfg_.relay.firebasePath,
                                                      cfg_.relay.firebaseAuth, selfId_, cfg_.tls, cfg_.relay.automaticReconnect);
            break;
        case SignalingStrategy::Torrent:
            slot.relay = signaling::makeTorrentRelay(urls[i], selfId_, cfg_.tls, cfg_.relay.automaticReconnect);
            break;
        case SignalingStrategy::Custom:
            slot.relay = signaling::makeCustomRelay(urls[i], cfg_.relay.customFactory(urls[i]));
            break;
        case SignalingStrategy::MQTT:
        default:
            slot.relay = signaling::makeMqttRelay(urls[i], cfg_.tls, cfg_.relay.automaticReconnect);
            break;
        }
        if (slot.relay->advertisesOffers()) {
            slot.relay->offerSource = [weak](std::function<void(std::vector<signaling::Relay::PooledOffer>)> cb) {
                if (auto self = weak.lock()) self->collectPoolOffers(std::move(cb));
                else cb({});
            };
        }        slot.relay->setWarnOnFailure(cfg_.relay.warnOnRelayFailure);
        std::string url = urls[i];
        slot.relay->onState = [weak, url](RelayState s) {
            if (auto self = weak.lock()) {
                if (self->phase_ == Phase::Left) return;
                RelayStateEvent ev;
                ev.url = url;
                ev.state = s;
                self->shared_->emit(&RoomShared::relayState, std::move(ev));
            }
        };
        slot.relay->onReady = [weak, i](bool reconnect) {
            if (auto self = weak.lock()) self->onRelayReady(i, reconnect);
        };
        slot.relay->subscribe({selfTopic_, rootTopic_}, [weak, i](const std::string& topic, const std::string& payload) {
            if (auto self = weak.lock()) self->onRelayMessage(i, topic, payload);
        });
        slot.relay->start();
    }
}

void RoomCore::evaluateRelayHealth() {
    if (relayFailedReported_ || slots_.empty()) return;
    for (auto& s : slots_)
        if (!s.relay->initialFailure() || s.relay->everOpened()) return;
    relayFailedReported_ = true;
    emitError("relay-failed", "all signaling relays failed");
}

void RoomCore::onRelayReady(size_t i, bool reconnect) {
    if (phase_ != Phase::Active || cfg_.passive) return;
    auto& slot = slots_[i];
    slot.announcing = true;
    slot.attempts = 0;
    cancelTimer(slot.announceTimer);
    queueAnnounce(i, ++slot.gen);
}

void RoomCore::queueAnnounce(size_t i, uint64_t gen) {
    auto& slot = slots_[i];
    if (phase_ != Phase::Active || !slot.announcing || slot.gen != gen) return;
    Json j = Json::object();
    j.set("peerId", selfId_);
    slot.relay->publish(rootTopic_, j.dump(), true);
    int attempt = slot.attempts++;
    uint64_t delay = kSteadyAnnounceMs;
    if (uint64_t serverMs = slot.relay->announceIntervalMs()) {
        // Tracker strategies: the server sets the interval; only the warm-up applies (Trystero's numeric announce result).
        delay = serverMs;
        if (attempt < 3) delay = std::min<uint64_t>(delay, kWarmupMs[attempt]);
    } else {
        if (attempt < 3) delay = std::min<uint64_t>(delay, kWarmupMs[attempt]);
        else if (attempt == 3) delay = std::min<uint64_t>(delay, kAnnounceIntervalMs);
    }
    std::weak_ptr<RoomCore> weak = weak_from_this();
    slot.announceTimer = engine_.schedule(delay, [weak, i, gen] {
        if (auto self = weak.lock()) {
            self->slots_[i].announceTimer = 0;
            self->queueAnnounce(i, gen);
        }
    });
}

void RoomCore::requeueAnnounce() {
    if (phase_ != Phase::Active || cfg_.passive) return;
    for (size_t i = 0; i < slots_.size(); i++) {
        auto& slot = slots_[i];
        if (!slot.announcing || !slot.relay->ready()) continue;
        cancelTimer(slot.announceTimer);
        slot.attempts = 0;
        queueAnnounce(i, ++slot.gen);
    }
}

void RoomCore::scheduleReannounce() {
    if (cfg_.passive || reannounceTimer_ || phase_ != Phase::Active) return;
    bool any = false;
    for (auto& s : slots_) any = any || s.relay->reannounceOnDisconnect();
    if (!any) return;
    std::weak_ptr<RoomCore> weak = weak_from_this();
    reannounceTimer_ = engine_.schedule(0, [weak] {
        if (auto self = weak.lock()) {
            self->reannounceTimer_ = 0;
            self->requeueAnnounce();
        }
    });
}

void RoomCore::sendVia(size_t relayId, const std::string& topic, const std::string& payload) {
    if (relayId < slots_.size()) slots_[relayId].relay->publish(topic, payload, false);
}

const std::string& RoomCore::peerTopicOf(const std::string& peerId) {
    auto it = peerTopicCache_.find(peerId);
    if (it != peerTopicCache_.end()) return it->second;
    if (peerTopicCache_.size() > 512) peerTopicCache_.clear();
    return peerTopicCache_[peerId] = protocol::peerTopic(cfg_.appId, roomId_, peerId);
}

// ------------------------------------------------------------ state helpers

RoomCore::PeerState* RoomCore::findState(const std::string& peerId) {
    auto it = states_.find(peerId);
    return it == states_.end() ? nullptr : &it->second;
}

RoomCore::PeerState& RoomCore::getState(const std::string& peerId) {
    auto it = states_.find(peerId);
    if (it != states_.end()) return it->second;
    if (states_.size() >= kMaxTrackedPeers) {
        std::string evict;
        for (auto& kv : states_) {
            if (isStateIdle(kv.second)) {
                evict = kv.first;
                break;
            }
            if (evict.empty() && !kv.second.connected) evict = kv.first;
        }
        if (!evict.empty()) {
            PeerState& e = states_[evict];
            destroyAlive(e.inPeer);
            resetOfferState(e);
            resetAnsweringState(e);
            states_.erase(evict);
        }
    }
    PeerState& st = states_[peerId];
    st.slots.resize(slots_.size());
    return st;
}

bool RoomCore::hasLiveOutboundOffer(const PeerState& s, const webrtc::Peer* peer, const std::string* offerId) const {
    return (s.out == PeerState::Out::Advertising || s.out == PeerState::Out::Answered) &&
           (!peer || s.outPeer.get() == peer) && (!offerId || s.outOfferId == *offerId);
}

bool RoomCore::hasOutboundActivity(const PeerState& s) const {
    if (s.out == PeerState::Out::Idle) {
        for (auto& slot : s.slots)
            if (slot.phase != RelaySlotState::None) return true;
        return false;
    }
    return true;
}

bool RoomCore::isStateIdle(const PeerState& s) const {
    return !s.connected && s.in == PeerState::In::Idle && !hasOutboundActivity(s);
}

void RoomCore::prunePeerStates() {
    for (auto it = states_.begin(); it != states_.end();) {
        if (isStateIdle(it->second)) it = states_.erase(it);
        else ++it;
    }
}

bool RoomCore::atPendingCap(const std::string& excludePeerId) const {
    size_t count = 0;
    for (auto& kv : states_) {
        const PeerState& s = kv.second;
        if (kv.first == excludePeerId || s.connected) continue;
        if (s.out == PeerState::Out::Allocating || (hasLiveOutboundOffer(s) && s.outPeer && !s.outPeer->isDead())) count++;
        if (s.in == PeerState::In::Answering && s.inPeer && !s.inPeer->isDead()) count++;
    }
    return count >= cfg_.limits.maxPendingConnections;
}

void RoomCore::destroyAlive(const std::shared_ptr<webrtc::Peer>& p) {
    if (p && !p->isDead()) p->destroy();
}

void RoomCore::clearRelaySlots(PeerState& s) {
    for (auto& slot : s.slots) {
        if (slot.phase == RelaySlotState::Retrying) cancelTimer(slot.retryTimer);
        slot = RelaySlotState();
    }
}

void RoomCore::freezeRelayRetries(PeerState& s) {
    for (auto& slot : s.slots) {
        if (slot.phase == RelaySlotState::Reserved) {
            slot = RelaySlotState();
        } else if (slot.phase == RelaySlotState::Retrying) {
            cancelTimer(slot.retryTimer);
            slot.phase = RelaySlotState::Exhausted;
        }
    }
}

void RoomCore::resetOfferState(PeerState& s) {
    s.counterAnnounceAt.clear();
    clearRelaySlots(s);
    if (s.out == PeerState::Out::Advertising || s.out == PeerState::Out::Answered) {
        cancelTimer(s.outExpiry);
        if (s.outPeer != s.connectedPeer) destroyAlive(s.outPeer);
    } else if (s.out == PeerState::Out::Allocating) {
        if (s.outPeer != s.connectedPeer) destroyAlive(s.outPeer);
    }
    s.out = PeerState::Out::Idle;
    s.outPeer.reset();
    s.outOfferId.clear();
    s.outOfferSdp.clear();
    s.buffered.clear();
    s.allocToken++;
    s.didReportFailure = false;
}

void RoomCore::resetAnsweringState(PeerState& s) {
    s.counterAnnounceAt.clear();
    if (s.in == PeerState::In::Answering) cancelTimer(s.inExpiry);
    s.in = PeerState::In::Idle;
    s.inPeer.reset();
    s.inOfferId.clear();
    s.replay.reset();
    s.didSendAnswer = false;
}

void RoomCore::clearAnswering(PeerState& s, const std::shared_ptr<webrtc::Peer>& peer) {
    if (s.in == PeerState::In::Answering && s.inPeer == peer) {
        resetAnsweringState(s);
        if (s.connectedPeer != peer) destroyAlive(peer);
    }
}

void RoomCore::markPeerConnected(PeerState& s, const std::shared_ptr<webrtc::Peer>& peer) {
    if (s.in == PeerState::In::Answering && s.inPeer != peer) destroyAlive(s.inPeer);
    resetAnsweringState(s);
    s.connected = true;
    s.connectedPeer = peer;
    s.unhealthySince = 0;
}

void RoomCore::detachConnectedPeer(PeerState& s, const webrtc::Peer* peer) {
    if (s.connected && s.connectedPeer.get() == peer) {
        s.connected = false;
        s.connectedPeer.reset();
    }
}

void RoomCore::clearConnectedPeer(PeerState& s) {
    if (!s.connected) return;
    auto peer = s.connectedPeer;
    s.connected = false;
    s.connectedPeer.reset();
    destroyAlive(peer);
}

void RoomCore::reportSdpFailure(PeerState& state, const std::string& peerId) {
    if (phase_ != Phase::Active || state.connected || state.didReportFailure) return;
    state.didReportFailure = true;
    bool turn = hasUrlScheme(webrtc::resolveIceServers(cfg_.ice), "turn:", "turns:");
    ErrorInfo e;
    e.code = "peer-connect-failed";
    e.peerId = peerId;
    e.turnConfigured = turn;
    e.message = "could not connect to peer " + peerId + " after exchanging SDP; " +
                (turn ? "verify TURN server URLs and credentials" : "configure TURN via ice.additionalServers");
    e.appId = cfg_.appId;
    e.roomId = roomId_;
    shared_->emit(&RoomShared::error, std::move(e));
}

void RoomCore::reportDecryptErr(const std::string& peerId, const std::string& stage) {
    // A shared, locked map rather than thread_local: not every platform's toolchain supports thread-local storage.
    static std::mutex recentMutex;
    static std::map<std::string, uint64_t> recent;
    std::string key = peerId + ":" + stage;
    uint64_t now = engine_.nowMs();
    {
        std::lock_guard<std::mutex> lock(recentMutex);
        auto it = recent.find(key);
        if (it != recent.end() && util::elapsedMs(now, it->second) < 60000) return;
        if (recent.size() > 512) recent.clear();
        recent[key] = now;
    }
    emitError("decrypt-failed", "failed to decrypt " + stage + " (incorrect password or corrupted signal)", peerId);
}

std::shared_ptr<webrtc::Peer> RoomCore::createPeer(bool initiator, const std::string& remoteId) {
    return createPeer(initiator, std::make_shared<std::string>(remoteId));
}

std::shared_ptr<webrtc::Peer> RoomCore::createPeer(bool initiator, std::shared_ptr<std::string> remoteIdRef) {
    webrtc::PeerOptions o;
    o.rtc.iceServers = webrtc::resolveIceServers(cfg_.ice);
    o.rtc.relayOnly = cfg_.ice.relayOnly;
    o.rtc.dtlsRole = cfg_.ice.dtlsRole;
    o.rtc.verboseLogging = cfg_.ice.verboseLogging;
    o.trickleIce = cfg_.trickleIce;
    o.iceTimeoutMs = cfg_.ice.gatheringTimeoutMs;
    o.expectsTurn = hasUrlScheme(o.rtc.iceServers, "turn:", "turns:");
    o.expectsStun = !o.expectsTurn && hasUrlScheme(o.rtc.iceServers, "stun:", "stuns:");
    auto peer = webrtc::Peer::create(initiator, std::move(o), engine_);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    peer->onConnectionState([weak, remoteIdRef](webrtc::PcState s) {
        auto self = weak.lock();
        if (!self || self->phase_ == Phase::Left) return;
        ConnectionStateEvent ev;
        ev.peerId = *remoteIdRef;
        switch (s) {
        case webrtc::PcState::New: ev.state = ConnectionState::New; break;
        case webrtc::PcState::Connecting: ev.state = ConnectionState::Connecting; break;
        case webrtc::PcState::Connected: ev.state = ConnectionState::Connected; break;
        case webrtc::PcState::Disconnected: ev.state = ConnectionState::Disconnected; break;
        case webrtc::PcState::Failed: ev.state = ConnectionState::Failed; break;
        case webrtc::PcState::Closed: ev.state = ConnectionState::Closed; break;
        }
        self->shared_->emit(&RoomShared::connState, std::move(ev));
    });
    return peer;
}

// ------------------------------------------------------------ message handling

void RoomCore::onRelayMessage(size_t relayId, const std::string& topic, const std::string& msg) {
    if (phase_ != Phase::Active) return;
    if (msg.size() > kMaxSignalMessageChars) return;
    Json payload;
    if (!Json::parse(msg, payload) || !payload.isObject()) return;

    std::string peerId;
    if (payload.has("peerId")) {
        if (!payload.get("peerId").isString() || !protocol::isValidPeerId(payload.get("peerId").asString())) return;
        peerId = payload.get("peerId").asString();
    }
    auto getStr = [&](const char* k, size_t maxLen, std::string& out, bool& present) {
        present = payload.has(k);
        if (!present) return true;
        const Json& v = payload.get(k);
        if (!v.isString() || v.asString().empty() || v.asString().size() > maxLen) return false;
        out = v.asString();
        return true;
    };
    std::string offer, answer, candidate, offerId;
    bool hasOffer, hasAnswer, hasCandidate;
    if (!getStr("offer", kMaxSignalSdpChars, offer, hasOffer) || !getStr("answer", kMaxSignalSdpChars, answer, hasAnswer) ||
        !getStr("candidate", kMaxSignalCandidateChars, candidate, hasCandidate))
        return;
    if (hasOffer || hasAnswer || hasCandidate || payload.has("offerId")) {
        if (!payload.get("offerId").isString() || !validSignalId(payload.get("offerId").asString())) return;
        offerId = payload.get("offerId").asString();
    }
    if (peerId.empty() || peerId == selfId_) return;
    if (topic != rootTopic_ && topic != selfTopic_) return;

    PeerState* st = findState(peerId);
    if (st && st->connected) {
        auto health = st->connectedPeer->health();
        if (health == webrtc::Peer::Health::Live) {
            st->unhealthySince = 0;
            return;
        }
        if (health == webrtc::Peer::Health::Stale) {
            clearConnectedPeer(*st);
        } else {
            uint64_t now = engine_.nowMs();
            if (!st->unhealthySince) st->unhealthySince = now;
            if (now - st->unhealthySince < kDisconnectedGraceMs) return;
            clearConnectedPeer(*st);
        }
    }

    if (!hasOffer && !hasAnswer && !hasCandidate) {
        if (!findState(peerId) && atPendingCap(peerId)) return;
        PeerState& as = getState(peerId);
        if (as.in != PeerState::In::Idle || as.connected || as.out == PeerState::Out::Answered) return;
        if (selfId_ >= peerId && !(hasLiveOutboundOffer(as) && as.outPeer)) {
            // We have the higher ID, so the other side must offer: nudge it with a direct ping.
            if (as.counterAnnounceAt.size() <= relayId) as.counterAnnounceAt.resize(slots_.size(), 0);
            uint64_t now = engine_.nowMs();
            if (as.counterAnnounceAt[relayId] && now - as.counterAnnounceAt[relayId] < 1000) return;
            as.counterAnnounceAt[relayId] = now;
            sendDirectPing(relayId, peerId);
            return;
        }
        auto& slot = as.slots[relayId];
        if (slot.phase == RelaySlotState::None || slot.phase == RelaySlotState::Exhausted) {
            slot = RelaySlotState();
            slot.phase = RelaySlotState::Reserved;
            handleAnnouncement(relayId, peerId, 0);
        }
        return;
    }
    if (hasOffer) {
        handleOffer(relayId, peerId, offer, offerId);
        return;
    }
    if (hasCandidate) {
        handleCandidate(peerId, candidate, offerId);
        return;
    }
    handleAnswer(peerId, answer, offerId);
}

void RoomCore::sendDirectPing(size_t relayId, const std::string& peerId) {
    PeerState* st = findState(peerId);
    if (!st || phase_ != Phase::Active || st->connected || st->in != PeerState::In::Idle ||
        st->out == PeerState::Out::Answered)
        return;
    Json j = Json::object();
    j.set("peerId", selfId_);
    sendVia(relayId, peerTopicOf(peerId), j.dump());
}

void RoomCore::ensureOffer(const std::string& peerId, std::function<void(bool)> cont) {
    PeerState& st = getState(peerId);
    switch (st.out) {
    case PeerState::Out::Advertising: cont(true); return;
    case PeerState::Out::Allocating: st.allocWaiters.push_back(std::move(cont)); return;
    case PeerState::Out::Answered: cont(false); return;
    case PeerState::Out::Idle: break;
    }
    if (atPendingCap(peerId)) {
        cont(false);
        return;
    }
    st.out = PeerState::Out::Allocating;
    uint64_t token = ++st.allocToken;
    st.allocWaiters.push_back(std::move(cont));
    auto peer = createPeer(true, peerId);
    st.outPeer = peer;
    std::string offerId = util::genId(kOfferIdSize);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    std::weak_ptr<webrtc::Peer> weakPeer = peer;
    peer->getOffer([weak, weakPeer, peerId, token, offerId](std::optional<webrtc::Signal> offer) {
        auto self = weak.lock();
        auto peer = weakPeer.lock();
        if (!self) return;
        PeerState* st = self->findState(peerId);
        if (!st) {
            self->destroyAlive(peer);
            return;
        }
        auto waiters = std::move(st->allocWaiters);
        st->allocWaiters.clear();
        auto resolve = [&](bool ok) {
            for (auto& w : waiters) w(ok);
        };
        bool canceled = st->out != PeerState::Out::Allocating || st->allocToken != token ||
                        self->phase_ != Phase::Active || !peer;
        if (canceled) {
            self->destroyAlive(peer);
            if (st->allocToken == token && st->out == PeerState::Out::Allocating) {
                st->out = PeerState::Out::Idle;
                st->outPeer.reset();
            }
            resolve(false);
            return;
        }
        if (!offer || offer->type != "offer") {
            self->destroyAlive(peer);
            st->out = PeerState::Out::Idle;
            st->outPeer.reset();
            self->prunePeerStates();
            resolve(false);
            return;
        }
        std::string enc = protocol::encryptSignal(self->key_, offer->sdp, protocol::signalAad("offer", self->selfId_, offerId));
        st->out = PeerState::Out::Advertising;
        st->outOfferId = offerId;
        st->outOfferSdp = enc;
        st->buffered.clear();
        st->outExpiry = self->engine_.schedule(kOfferTtlMs, [weak, peerId, offerId] {
            auto s = weak.lock();
            if (!s) return;
            PeerState* cur = s->findState(peerId);
            if (!cur) return;
            cur->outExpiry = 0;
            if (cur->connected || !s->hasLiveOutboundOffer(*cur, nullptr, &offerId)) return;
            if (cur->out == PeerState::Out::Answered) s->reportSdpFailure(*cur, peerId);
            s->resetOfferState(*cur);
            s->prunePeerStates();
        });
        self->bindOfferPeerHandlers(peerId, peer, true, offerId);
        resolve(true);
    });
}

void RoomCore::bindOfferPeerHandlers(const std::string& peerId, const std::shared_ptr<webrtc::Peer>& peer, bool withSignal,
                                     const std::string& offerId) {
    std::weak_ptr<RoomCore> weak = weak_from_this();
    std::weak_ptr<webrtc::Peer> wp = peer;
    peer->onConnect([weak, wp, peerId] {
        auto self = weak.lock();
        auto p = wp.lock();
        if (self && p) self->connectPeer(p, peerId);
    });
    if (withSignal) {
        peer->addSignalHandler([weak, wp, peerId, offerId](const webrtc::Signal& s) {
            auto self = weak.lock();
            auto p = wp.lock();
            if (!self || !p) return;
            PeerState* st = self->findState(peerId);
            if (!st || st->connected || !self->hasLiveOutboundOffer(*st, p.get(), &offerId)) return;
            st->buffered.push_back(s);
            for (auto& slot : st->slots)
                if ((slot.phase == RelaySlotState::Retrying || slot.phase == RelaySlotState::Exhausted) && slot.sendCandidate)
                    slot.sendCandidate(s);
        });
    }
    auto closedOrError = [weak, wp, peerId] {
        auto self = weak.lock();
        auto p = wp.lock();
        if (!self || !p) return;
        PeerState* st = self->findState(peerId);
        if (st && st->out != PeerState::Out::Idle && st->outPeer == p && !st->connected) {
            if (st->out == PeerState::Out::Answered) self->reportSdpFailure(*st, peerId);
            self->resetOfferState(*st);
        }
        self->disconnectPeer(p, peerId);
        self->prunePeerStates();
    };
    peer->onClose(closedOrError);
    peer->onError([closedOrError](const std::string& e) {
        WLOG_DEBUG("offer peer error: %s", e.c_str());
        closedOrError();
    });
}

void RoomCore::handleAnnouncement(size_t relayId, const std::string& peerId, int retryAttempt) {
    PeerState* st = findState(peerId);
    auto clearIfReserved = [&](PeerState* s) {
        if (s && s->slots.size() > relayId && s->slots[relayId].phase == RelaySlotState::Reserved)
            s->slots[relayId] = RelaySlotState();
    };
    if (!st || st->connected || st->in != PeerState::In::Idle || st->out == PeerState::Out::Answered) {
        clearIfReserved(st);
        return;
    }
    if (st->slots[relayId].phase != RelaySlotState::Reserved) return;
    std::weak_ptr<RoomCore> weak = weak_from_this();
    ensureOffer(peerId, [weak, relayId, peerId, retryAttempt](bool ok) {
        auto self = weak.lock();
        if (!self) return;
        PeerState* st = self->findState(peerId);
        if (!st) return;
        auto clearIfReserved = [&] {
            if (st->slots[relayId].phase == RelaySlotState::Reserved) st->slots[relayId] = RelaySlotState();
        };
        if (!ok) {
            clearIfReserved();
            self->prunePeerStates();
            return;
        }
        if (self->phase_ != Phase::Active) {
            self->resetOfferState(*st);
            return;
        }
        if (st->connected || st->in != PeerState::In::Idle || st->out != PeerState::Out::Advertising ||
            st->slots[relayId].phase != RelaySlotState::Reserved) {
            clearIfReserved();
            return;
        }
        std::shared_ptr<webrtc::Peer> offerPeer = st->outPeer;
        std::string offerSdp = st->outOfferSdp, offerId = st->outOfferId;
        const std::string topic = self->peerTopicOf(peerId);
        std::weak_ptr<webrtc::Peer> wop = offerPeer;
        auto sendCandidate = [weak, wop, peerId, relayId, offerId, topic](const webrtc::Signal& s) {
            auto self = weak.lock();
            auto op = wop.lock();
            if (!self || !op || self->phase_ != Phase::Active || s.type != "candidate") return;
            PeerState* st = self->findState(peerId);
            if (!st || st->connected || !self->hasLiveOutboundOffer(*st, op.get(), &offerId)) return;
            Json j = Json::object();
            j.set("peerId", self->selfId_);
            j.set("offerId", offerId);
            j.set("candidate", protocol::encryptSignal(self->key_, s.sdp, protocol::signalAad("candidate", self->selfId_, offerId)));
            self->sendVia(relayId, topic, j.dump());
        };
        uint64_t delay = retryAttempt == 0 ? 2000 : static_cast<uint64_t>(kAnnounceIntervalMs * 0.9);
        uint64_t timer = self->engine_.schedule(delay, [weak, wop, peerId, relayId, offerId, retryAttempt, sendCandidate] {
            auto self = weak.lock();
            if (!self) return;
            PeerState* cur = self->findState(peerId);
            if (!cur) return;
            auto op = wop.lock();
            cur->slots[relayId].retryTimer = 0;
            bool stop = retryAttempt >= 2 || self->phase_ != Phase::Active || cur->connected ||
                        cur->in != PeerState::In::Idle || cur->out != PeerState::Out::Advertising || !op ||
                        cur->outPeer != op || cur->outOfferId != offerId;
            if (stop) {
                if (!cur->connected) {
                    if (retryAttempt >= 2 && op && self->hasLiveOutboundOffer(*cur, op.get(), &offerId)) {
                        cur->slots[relayId].phase = RelaySlotState::Exhausted;
                        cur->slots[relayId].sendCandidate = sendCandidate;
                    } else {
                        cur->slots[relayId] = RelaySlotState();
                    }
                    self->prunePeerStates();
                }
                return;
            }
            cur->slots[relayId] = RelaySlotState();
            cur->slots[relayId].phase = RelaySlotState::Reserved;
            self->handleAnnouncement(relayId, peerId, retryAttempt + 1);
        });
        Json j = Json::object();
        j.set("peerId", self->selfId_);
        j.set("offerId", offerId);
        j.set("offer", offerSdp);
        self->sendVia(relayId, topic, j.dump());
        auto& slot = st->slots[relayId];
        slot.phase = RelaySlotState::Retrying;
        slot.retryTimer = timer;
        slot.sendCandidate = sendCandidate;
        auto buffered = st->buffered;
        for (auto& b : buffered) sendCandidate(b);
    });
}

void RoomCore::replayExistingAnswerIfMatch(PeerState& state, size_t relayId, const std::string& peerId,
                                           const std::string& offer, const std::string& offerId) {
    if (state.in != PeerState::In::Answering || !state.inPeer || state.inPeer->isDead() || !state.replay ||
        state.replay->offer != offer || state.replay->offerId != offerId)
        return;
    auto& replay = *state.replay;
    if (replay.lastSentAt.size() <= relayId) replay.lastSentAt.resize(slots_.size(), 0);
    if (replay.relays.size() <= relayId) replay.relays.resize(slots_.size());
    uint64_t now = engine_.nowMs();
    if (replay.lastSentAt[relayId] && now - replay.lastSentAt[relayId] < 1000) return;
    replay.lastSentAt[relayId] = now;
    const std::string topic = peerTopicOf(peerId);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    auto send = [weak, relayId, topic](const std::string& m) {
        if (auto self = weak.lock()) self->sendVia(relayId, topic, m);
    };
    replay.relays[relayId] = send;
    for (auto& m : replay.messages) send(m);
}

void RoomCore::handleOffer(size_t relayId, const std::string& peerId, const std::string& offer,
                           const std::string& offerId) {
    if (offerId.empty()) return;
    PeerState* existing = findState(peerId);
    if (existing && (existing->in == PeerState::In::Answering || existing->out == PeerState::Out::Answered)) {
        replayExistingAnswerIfMatch(*existing, relayId, peerId, offer, offerId);
        return;
    }
    if (existing && hasOutboundActivity(*existing) && selfId_ < peerId) return;
    if (atPendingCap(peerId)) return;

    std::string plainOffer;
    if (!protocol::decryptSignal(key_, offer, protocol::signalAad("offer", peerId, offerId), plainOffer)) {
        reportDecryptErr(peerId, "offer");
        return;
    }
    PeerState& state = getState(peerId);
    if (state.connected) return;
    if (state.in == PeerState::In::Answering || state.out == PeerState::Out::Answered) {
        replayExistingAnswerIfMatch(state, relayId, peerId, offer, offerId);
        return;
    }
    if (hasOutboundActivity(state)) {
        if (selfId_ < peerId) return;
        resetOfferState(state);
    }
    if (atPendingCap(peerId)) {
        prunePeerStates();
        return;
    }

    auto answerPeer = createPeer(false, peerId);
    auto replay = std::make_shared<ReplayState>();
    replay->offer = offer;
    replay->offerId = offerId;
    replay->lastSentAt.assign(slots_.size(), 0);
    replay->relays.assign(slots_.size(), nullptr);
    replay->lastSentAt[relayId] = engine_.nowMs();

    std::weak_ptr<RoomCore> weak = weak_from_this();
    std::weak_ptr<webrtc::Peer> wap = answerPeer;
    state.didReportFailure = false;
    state.in = PeerState::In::Answering;
    state.inPeer = answerPeer;
    state.inOfferId = offerId;
    state.didSendAnswer = false;
    state.replay = replay;
    state.inExpiry = engine_.schedule(kAnsweringTtlMs, [weak, wap, peerId] {
        auto self = weak.lock();
        auto p = wap.lock();
        if (!self || !p) return;
        PeerState* cur = self->findState(peerId);
        if (!cur) return;
        cur->inExpiry = 0;
        if (cur->connected || cur->in != PeerState::In::Answering || cur->inPeer != p) return;
        if (cur->didSendAnswer) self->reportSdpFailure(*cur, peerId);
        self->clearAnswering(*cur, p);
        self->prunePeerStates();
    });

    answerPeer->onConnect([weak, wap, peerId] {
        auto self = weak.lock();
        auto p = wap.lock();
        if (self && p) self->connectPeer(p, peerId);
    });
    auto closedOrError = [weak, wap, peerId] {
        auto self = weak.lock();
        auto p = wap.lock();
        if (!self || !p) return;
        PeerState* cur = self->findState(peerId);
        if (cur && cur->in == PeerState::In::Answering && cur->inPeer == p && !cur->connected && cur->didSendAnswer)
            self->reportSdpFailure(*cur, peerId);
        if (cur) self->clearAnswering(*cur, p);
        self->disconnectPeer(p, peerId);
        self->prunePeerStates();
    };
    answerPeer->onClose(closedOrError);
    answerPeer->onError([closedOrError](const std::string& e) {
        WLOG_DEBUG("answer peer error: %s", e.c_str());
        closedOrError();
    });
    if (answerPeer->isDead()) {
        PeerState* cur = findState(peerId);
        if (cur) clearAnswering(*cur, answerPeer);
        prunePeerStates();
        return;
    }

    replay->relays[relayId] = [weak, relayId, topic = peerTopicOf(peerId)](const std::string& m) {
        if (auto self = weak.lock()) self->sendVia(relayId, topic, m);
    };

    struct AnswerCtx {
        bool preAnswer = true;
        std::vector<webrtc::Signal> queued;
    };
    auto ctx = std::make_shared<AnswerCtx>();
    auto publish = std::make_shared<std::function<void(const webrtc::Signal&)>>();
    *publish = [weak, wap, peerId, offerId, replay, ctx, publishWeak = std::weak_ptr<std::function<void(const webrtc::Signal&)>>(publish)](
                   const webrtc::Signal& s) {
        auto self = weak.lock();
        auto p = wap.lock();
        if (!self || !p) return;
        PeerState* cur = self->findState(peerId);
        if (self->phase_ != Phase::Active || !cur || cur->in != PeerState::In::Answering || cur->inPeer != p || p->isDead())
            return;
        bool isAnswer = s.type == "answer";
        std::string enc = protocol::encryptSignal(self->key_, s.sdp, protocol::signalAad(s.type, self->selfId_, offerId));
        Json j = Json::object();
        j.set("peerId", self->selfId_);
        j.set("offerId", offerId);
        j.set(isAnswer ? "answer" : "candidate", enc);
        std::string message = j.dump();
        uint64_t now = self->engine_.nowMs();
        replay->messages.push_back(message);
        for (size_t i = 0; i < replay->relays.size(); i++) {
            if (replay->relays[i]) {
                replay->lastSentAt[i] = now;
                replay->relays[i](message);
            }
        }
        if (isAnswer && ctx->preAnswer) {
            cur->didSendAnswer = true;
            ctx->preAnswer = false;
            auto queued = std::move(ctx->queued);
            ctx->queued.clear();
            if (auto pub = publishWeak.lock())
                for (auto& q : queued) (*pub)(q);
        }
    };
    answerPeer->addSignalHandler([publish, ctx](const webrtc::Signal& s) {
        if (s.type != "answer" && s.type != "candidate") return;
        if (s.type == "candidate" && ctx->preAnswer) {
            ctx->queued.push_back(s);
            return;
        }
        (*publish)(s);
    });
    // Keep the publish closure alive for the lifetime of the answering peer.
    answerPeer->addSignalHandler([publish](const webrtc::Signal&) {});

    answerPeer->signal({"offer", plainOffer});
}

void RoomCore::handleCandidate(const std::string& peerId, const std::string& candidate, const std::string& offerId) {
    if (offerId.empty()) return;
    PeerState* st = findState(peerId);
    if (!st || (!(hasLiveOutboundOffer(*st)) && st->in != PeerState::In::Answering)) return;
    std::string plain;
    if (!protocol::decryptSignal(key_, candidate, protocol::signalAad("candidate", peerId, offerId), plain)) return;
    st = findState(peerId);
    if (!st) return;
    std::shared_ptr<webrtc::Peer> target;
    if (hasLiveOutboundOffer(*st, nullptr, &offerId)) target = st->outPeer;
    else if (st->in == PeerState::In::Answering && st->inOfferId == offerId) target = st->inPeer;
    if (target && !target->isDead()) target->signal({"candidate", plain});
}

void RoomCore::handleAnswer(const std::string& peerId, const std::string& answer, const std::string& offerId) {
    if (offerId.empty()) return;
    if (handlePooledAnswer(peerId, answer, offerId)) return;
    PeerState* st = findState(peerId);
    if (!st || st->out != PeerState::Out::Advertising || st->outOfferId != offerId || !st->outPeer || st->outPeer->isDead())
        return;
    std::string plain;
    if (!protocol::decryptSignal(key_, answer, protocol::signalAad("answer", peerId, offerId), plain)) {
        reportDecryptErr(peerId, "answer");
        return;
    }
    auto offerPeer = st->outPeer;
    transitionOutboundToAnswered(*st, peerId, offerPeer, offerId);
    offerPeer->signal({"answer", plain});
}

// ---------------------------------------------------------------- advertised offers
// Tracker strategies (Torrent) do not wait for an announcement: every announce carries a freshly prepared SDP offer, and
// whichever peer answers it claims it (Trystero's createStrategy offer pool). The offer is not tied to a peer until then.

namespace {
constexpr size_t kOffersPerAnnounce = 1;
constexpr uint64_t kPoolOfferRetentionMs = 120000;
constexpr size_t kPoolOfferIdSize = 20;
} // namespace

std::vector<signaling::Relay::PooledOffer> RoomCore::poolSnapshot() const {
    std::vector<signaling::Relay::PooledOffer> out;
    for (auto& kv : offerPool_) out.push_back({kv.first, kv.second.encryptedOffer});
    return out;
}

void RoomCore::prunePool() {
    uint64_t now = engine_.nowMs();
    std::vector<std::shared_ptr<webrtc::Peer>> expired;
    for (auto it = offerPool_.begin(); it != offerPool_.end();) {
        if (util::elapsedMs(now, it->second.createdAt) > kPoolOfferRetentionMs || !it->second.peer || it->second.peer->isDead()) {
            expired.push_back(it->second.peer);
            it = offerPool_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& p : expired) destroyAlive(p);
}

void RoomCore::clearPool() {
    std::vector<std::shared_ptr<webrtc::Peer>> peers;
    if (poolPending_) peers.push_back(poolPending_);
    poolPending_.reset();
    for (auto& kv : offerPool_) peers.push_back(kv.second.peer);
    offerPool_.clear();
    auto waiters = std::move(poolWaiters_);
    poolWaiters_.clear();
    for (auto& p : peers) destroyAlive(p);
    for (auto& w : waiters) w({});
}

void RoomCore::collectPoolOffers(std::function<void(std::vector<signaling::Relay::PooledOffer>)> cb) {
    if (phase_ != Phase::Active || cfg_.passive) {
        cb({});
        return;
    }
    prunePool();
    if (offerPool_.size() >= kOffersPerAnnounce) {
        cb(poolSnapshot());
        return;
    }
    poolWaiters_.push_back(std::move(cb));
    if (poolGenerating_) return;
    poolGenerating_ = true;
    auto remote = std::make_shared<std::string>();
    auto peer = createPeer(true, remote);
    poolPending_ = peer;
    std::string offerId = util::genId(kPoolOfferIdSize);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    std::weak_ptr<webrtc::Peer> weakPeer = peer;
    peer->getOffer([weak, weakPeer, remote, offerId](std::optional<webrtc::Signal> offer) {
        auto self = weak.lock();
        auto peer = weakPeer.lock();
        if (!self) return;
        self->poolGenerating_ = false;
        self->poolPending_.reset();
        auto waiters = std::move(self->poolWaiters_);
        self->poolWaiters_.clear();
        if (self->phase_ == Phase::Active && peer && offer && offer->type == "offer") {
            PoolEntry e;
            e.peer = peer;
            e.remoteId = remote;
            e.encryptedOffer = protocol::encryptSignal(self->key_, offer->sdp, protocol::signalAad("offer", self->selfId_, offerId));
            e.createdAt = self->engine_.nowMs();
            self->offerPool_[offerId] = std::move(e);
            auto drop = [weak, weakPeer, offerId] {
                auto s = weak.lock();
                auto p = weakPeer.lock();
                if (!s || !p) return;
                auto it = s->offerPool_.find(offerId);
                if (it != s->offerPool_.end() && it->second.peer == p) s->offerPool_.erase(it);
            };
            peer->onClose(drop);
            peer->onError([drop](const std::string&) { drop(); });
        } else {
            self->destroyAlive(peer);
        }
        auto list = self->poolSnapshot();
        for (auto& w : waiters) w(list);
    });
}

bool RoomCore::handlePooledAnswer(const std::string& peerId, const std::string& answer, const std::string& offerId) {
    auto it = offerPool_.find(offerId);
    if (it == offerPool_.end()) return false;
    PoolEntry entry = std::move(it->second);
    offerPool_.erase(it);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    // Replenish the pool right away so the next announce carries a new offer.
    engine_.schedule(0, [weak] {
        if (auto self = weak.lock()) self->requeueAnnounce();
    });
    auto peer = entry.peer;
    if (!peer || peer->isDead()) return true;
    std::string plain;
    if (!protocol::decryptSignal(key_, answer, protocol::signalAad("answer", peerId, offerId), plain)) {
        destroyAlive(peer);
        reportDecryptErr(peerId, "answer");
        return true;
    }
    PeerState& state = getState(peerId);
    if (state.connected || state.out == PeerState::Out::Answered ||
        (state.in == PeerState::In::Answering && state.inPeer && !state.inPeer->isDead() && selfId_ > peerId)) {
        destroyAlive(peer);
        return true;
    }
    if (state.in == PeerState::In::Answering) clearAnswering(state, state.inPeer);
    resetOfferState(state);
    *entry.remoteId = peerId;
    transitionOutboundToAnswered(state, peerId, peer, offerId);
    bindOfferPeerHandlers(peerId, peer, false, offerId);
    peer->signal({"answer", plain});
    return true;
}
void RoomCore::transitionOutboundToAnswered(PeerState& state, const std::string& peerId,
                                            const std::shared_ptr<webrtc::Peer>& peer, const std::string& offerId) {
    std::vector<webrtc::Signal> buffered;
    if (hasLiveOutboundOffer(state)) {
        cancelTimer(state.outExpiry);
        if (state.outPeer == peer && state.outOfferId == offerId) {
            buffered = state.buffered;
            freezeRelayRetries(state);
        } else {
            clearRelaySlots(state);
            if (state.connectedPeer != state.outPeer) destroyAlive(state.outPeer);
        }
    } else {
        clearRelaySlots(state);
    }
    state.out = PeerState::Out::Answered;
    state.outPeer = peer;
    state.outOfferId = offerId;
    state.buffered = std::move(buffered);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    state.outExpiry = engine_.schedule(kOfferPostAnswerTtlMs, [weak, peerId, offerId] {
        auto s = weak.lock();
        if (!s) return;
        PeerState* cur = s->findState(peerId);
        if (!cur) return;
        cur->outExpiry = 0;
        if (cur->connected || !s->hasLiveOutboundOffer(*cur, nullptr, &offerId)) return;
        if (cur->out == PeerState::Out::Answered) s->reportSdpFailure(*cur, peerId);
        s->resetOfferState(*cur);
        s->prunePeerStates();
    });
}

void RoomCore::connectPeer(const std::shared_ptr<webrtc::Peer>& peer, const std::string& peerId) {
    if (phase_ != Phase::Active) {
        peer->destroy();
        return;
    }
    PeerState& st = getState(peerId);
    if (st.connected && st.connectedPeer != peer) {
        if (st.connectedPeer->health() != webrtc::Peer::Health::Stale) {
            peer->destroy();
            return;
        }
        clearConnectedPeer(st);
    }
    markPeerConnected(st, peer);
    onPeerConnected(peer, peerId);
    PeerState* cur = findState(peerId);
    if (cur) resetOfferState(*cur);
    if (peer->isDead()) {
        cur = findState(peerId);
        if (cur && cur->connectedPeer == peer) {
            detachConnectedPeer(*cur, peer.get());
            prunePeerStates();
        }
    }
}

void RoomCore::disconnectPeer(const std::shared_ptr<webrtc::Peer>& peer, const std::string& peerId) {
    if (phase_ == Phase::Left) return;
    PeerState* st = findState(peerId);
    if (st && st->connectedPeer == peer) {
        clearConnectedPeer(*st);
        prunePeerStates();
        scheduleReannounce();
    }
}

} // namespace detail
} // namespace wiistero
