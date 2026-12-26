// Room-level peer sessions: authenticated handshake, activation, action plumbing, requests, leave.
// Ports Trystero 0.27.0 core/dist/room.mjs + handshake.mjs (handshake manager) behavior.
#include <cstring>

#include "core/room_core.hpp"
#include "protocol/trystero.hpp"
#include "utils/util.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace detail {

namespace {
// How long a peer may take to complete the identity handshake after its data channel opens. The handshake signs and verifies
// with ECDSA, which takes a slow console many seconds, and the *other* side is the one that times out.
#ifndef WIISTERO_PEER_HANDSHAKE_TIMEOUT_MS
#define WIISTERO_PEER_HANDSHAKE_TIMEOUT_MS 30000
#endif
constexpr uint64_t kHandshakeTimeoutMs = WIISTERO_PEER_HANDSHAKE_TIMEOUT_MS;
constexpr uint64_t kLeaveFlushMs = 50;
constexpr int kMaxConcurrentRequestsPerPeer = 64;
} // namespace

class RoomCore::Transport : public protocol::WireTransport {
public:
    explicit Transport(std::shared_ptr<webrtc::Peer> p) : peer(std::move(p)) {}
    bool isOpen() const override { return peer && !peer->isDead() && peer->channelOpen(); }
    size_t bufferedAmount() const override { return peer->bufferedAmount(); }
    size_t maxBulkFrameBytes() const override {
        return peer->maxMessageSize() >= protocol::kMaxBulkFrameBytes ? protocol::kMaxBulkFrameBytes
                                                                      : protocol::kMaxActionFrameBytes;
    }
    bool sendFrame(const Bytes& f) override { return peer->sendData(f); }
    std::shared_ptr<webrtc::Peer> peer;
};

protocol::WireTransport* RoomCore::transportFor(const std::string& id, bool includePending) {
    auto it = entries_.find(id);
    if (it == entries_.end() || !it->second.transport) return nullptr;
    if (!it->second.active && !includePending) return nullptr;
    return it->second.transport.get();
}

std::string RoomCore::userIdOf(const std::string& peerId) const {
    auto it = entries_.find(peerId);
    return it != entries_.end() && !it->second.userId.empty() ? it->second.userId : peerId;
}

size_t RoomCore::countActivePeersForUser(const std::string& uid, const std::string& excludeId) const {
    size_t n = 0;
    for (auto& kv : entries_)
        if (kv.first != excludeId && kv.second.active && kv.second.userId == uid) n++;
    return n;
}

void RoomCore::updateSnapshot() {
    std::vector<PeerInfo> peers;
    for (auto& kv : entries_) {
        if (!kv.second.active) continue;
        PeerInfo info;
        info.peerId = kv.first;
        info.userId = kv.second.userId;
        peers.push_back(std::move(info));
    }
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->peers = std::move(peers);
}

void RoomCore::sendInternal(const std::string& type, Payload data, const std::string& target) {
    protocol::WireSend ws;
    ws.type = type;
    ws.data = std::move(data);
    ws.targets = {target};
    ws.explicitTargets = true;
    wire_->send(std::move(ws));
}

// --------------------------------------------------------------- session setup

void RoomCore::onPeerConnected(const std::shared_ptr<webrtc::Peer>& peer, const std::string& id) {
    if (phase_ != Phase::Active) {
        peer->destroy();
        return;
    }
    auto existing = entries_.find(id);
    if (existing == entries_.end() && entries_.size() >= cfg_.limits.maxPeers) {
        WLOG_WARN("dropping connection from %s: maxPeers (%u) reached", id.c_str(), cfg_.limits.maxPeers);
        peer->destroy();
        return;
    }
    if (existing != entries_.end()) {
        if (existing->second.peer == peer) return;
        auto old = existing->second.peer;
        exitPeer(id, nullptr, "peer replaced", false);
        destroyAlive(old);
    }

    PeerEntry& e = entries_[id];
    e.peer = peer;
    e.transport = std::make_shared<Transport>(peer);
    e.isInitiator = selfId_ < id;

    std::weak_ptr<RoomCore> weak = weak_from_this();
    std::weak_ptr<webrtc::Peer> wp = peer;

    protocol::IdentityHandshake::Params params;
    params.appId = cfg_.appId;
    params.roomId = roomId_;
    params.remotePeerId = id;
    params.endpoint = endpoint_;
    params.user = user_;
    params.localDtls = protocol::extractDtlsFingerprints(peer->localSdp());
    params.remoteDtls = protocol::extractDtlsFingerprints(peer->remoteSdp());
    params.initiator = e.isInitiator;
    if (params.localDtls.empty() || params.remoteDtls.empty()) {
        failHandshake(id, "DTLS fingerprint missing");
        return;
    }
    e.hs = std::make_unique<protocol::IdentityHandshake>(params, [weak, id](const Json& m) {
        if (auto self = weak.lock()) self->sendInternal("@_hsdata", Payload::fromJson(m), id);
    });
    e.hs->onVerified = [weak, id](const protocol::VerifiedIdentity& v) {
        if (auto self = weak.lock()) {
            auto it = self->entries_.find(id);
            if (it != self->entries_.end()) it->second.userId = v.userId;
        }
        return true;
    };
    e.hsTimer = engine_.schedule(kHandshakeTimeoutMs, [weak, id, wp] {
        auto self = weak.lock();
        auto p = wp.lock();
        if (!self || !p) return;
        auto it = self->entries_.find(id);
        if (it == self->entries_.end() || it->second.peer != p || it->second.active) return;
        it->second.hsTimer = 0;
        self->failHandshake(id, "handshake timed out after 10000ms");
    });

    peer->onClose([weak, id, wp] {
        auto self = weak.lock();
        auto p = wp.lock();
        if (self && p) self->exitPeer(id, p.get(), "peer disconnected");
    });
    peer->onError([weak, id, wp](const std::string& err) {
        auto self = weak.lock();
        auto p = wp.lock();
        if (!self || !p) return;
        WLOG_DEBUG("peer %s error: %s", id.c_str(), err.c_str());
        auto it = self->entries_.find(id);
        if (it != self->entries_.end() && it->second.peer == p) self->emitError("peer-error", err, id);
        self->exitPeer(id, p.get(), err);
    });

    e.hs->start();
    // Binding the data handler replays frames that arrived before the entry existed.
    peer->onData([weak, id, wp](const Bytes& d) {
        auto self = weak.lock();
        auto p = wp.lock();
        if (!self || !p || self->phase_ == Phase::Left) return;
        auto it = self->entries_.find(id);
        if (it == self->entries_.end() || it->second.peer != p) return;
        self->wire_->handleData(id, d.data(), d.size());
    });
}

void RoomCore::onHandshakeData(const std::string& id, const Json& msg) {
    auto it = entries_.find(id);
    if (it == entries_.end() || !it->second.hs || it->second.phase != PeerEntry::Phase::Running) return;
    auto st = it->second.hs->onMessage(msg);
    afterHandshakeStep(id, st);
}

void RoomCore::afterHandshakeStep(const std::string& id, protocol::IdentityHandshake::State st) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    if (st == protocol::IdentityHandshake::State::Failed) {
        failHandshake(id, it->second.hs->error());
        return;
    }
    if (st != protocol::IdentityHandshake::State::Done) return;
    PeerEntry& e = it->second;
    e.userId = e.hs->verified().userId;
    if (isFullForPeer(id, e.userId)) {
        rejectPeerFull(id);
        return;
    }
    if (cfg_.maxUsers > 0 && !e.isInitiator && !e.remoteReady) {
        e.phase = PeerEntry::Phase::AwaitingRemoteReady;
        return;
    }
    beginPreparingReady(id);
}

bool RoomCore::isFullForPeer(const std::string& id, const std::string& userId) const {
    if (cfg_.maxUsers == 0) return false;
    auto self = entries_.find(id);
    if (self != entries_.end() && self->second.active) return false;
    std::set<std::string> users = {user_->userId()};
    for (auto& kv : entries_)
        if (kv.second.active) users.insert(kv.second.userId);
    for (auto& kv : reservedByPeer_)
        if (kv.first != id) users.insert(kv.second);
    return !users.count(userId) && users.size() >= cfg_.maxUsers;
}

void RoomCore::beginPreparingReady(const std::string& id) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    PeerEntry& e = it->second;
    if (cfg_.maxUsers > 0) {
        if (isFullForPeer(id, e.userId)) {
            rejectPeerFull(id);
            return;
        }
        reservedByPeer_[id] = e.userId;
    }
    bool remoteReady = e.remoteReady;
    e.phase = remoteReady ? PeerEntry::Phase::Active : PeerEntry::Phase::AwaitingPeerReady;
    sendInternal("@_hsready", Payload::fromText(""), id);
    if (remoteReady) activatePeer(id);
}

void RoomCore::onReadyFrame(const std::string& id, const Payload& payload) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.active) return;
    PeerEntry& e = it->second;
    if (payload.isJson() && payload.json.isObject() && payload.json.has("ok") && !payload.json.get("ok").asBool(true)) {
        std::string err = payload.json.get("err").asString();
        if (err == "room full") {
            emitError("room-full", "room full", id);
            exitPeer(id, nullptr, "room full");
        } else if (err == "peer banned") {
            emitError("banned", "peer banned", id);
            exitPeer(id, nullptr, "peer banned");
        }
        return;
    }
    switch (e.phase) {
    case PeerEntry::Phase::Running:
    case PeerEntry::Phase::PreparingReady: e.remoteReady = true; break;
    case PeerEntry::Phase::AwaitingRemoteReady:
        e.remoteReady = true;
        beginPreparingReady(id);
        break;
    case PeerEntry::Phase::AwaitingPeerReady: activatePeer(id); break;
    case PeerEntry::Phase::Active: break;
    }
}

void RoomCore::activatePeer(const std::string& id) {
    auto it = entries_.find(id);
    if (it == entries_.end() || it->second.active) return;
    PeerEntry& e = it->second;
    cancelTimer(e.hsTimer);
    reservedByPeer_.erase(id);
    if (isFullForPeer(id, e.userId)) {
        rejectPeerFull(id);
        return;
    }
    std::string uid = e.userId;
    bool first = countActivePeersForUser(uid, id) == 0;
    e.active = true;
    e.phase = PeerEntry::Phase::Active;
    updateSnapshot();
    PeerEvent pe;
    pe.peerId = id;
    pe.userId = uid;
    shared_->emit(&RoomShared::peerJoin, std::move(pe));
    if (first && uid != user_->userId()) {
        UserEvent ue;
        ue.userId = uid;
        ue.peerId = id;
        shared_->emit(&RoomShared::userJoin, std::move(ue));
    }
}

void RoomCore::failHandshake(const std::string& id, const std::string& reason) {
    emitError("handshake-failed", reason, id);
    exitPeer(id, nullptr, reason);
}

void RoomCore::rejectPeerFull(const std::string& id) {
    Json j = Json::object();
    j.set("ok", false);
    j.set("err", "room full");
    sendInternal("@_hsready", Payload::fromJson(j), id);
    reservedByPeer_.erase(id);
    std::weak_ptr<RoomCore> weak = weak_from_this();
    engine_.schedule(kLeaveFlushMs, [weak, id] {
        if (auto self = weak.lock()) self->exitPeer(id, nullptr, "room full", false);
    });
    auto it = entries_.find(id);
    if (it != entries_.end()) cancelTimer(it->second.hsTimer);
}

void RoomCore::exitPeer(const std::string& id, const webrtc::Peer* peer, const std::string& reason, bool reannounce) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    if (peer && it->second.peer.get() != peer) return;
    PeerEntry entry = std::move(it->second);
    entries_.erase(it);
    cancelTimer(entry.hsTimer);
    reservedByPeer_.erase(id);

    wire_->clearPeer(id, reason);
    std::vector<std::string> failed;
    for (auto& kv : waiters_)
        if (kv.second.peerId == id) failed.push_back(kv.first);
    for (auto& rid : failed) {
        RequestResult r;
        r.status = Status::failure(ErrorKind::Disconnected, reason.empty() ? "peer disconnected" : reason);
        finishWaiter(rid, std::move(r));
    }
    activeRequests_.erase(id);

    if (entry.active && phase_ == Phase::Active) {
        updateSnapshot();
        PeerEvent pe;
        pe.peerId = id;
        pe.userId = entry.userId;
        shared_->emit(&RoomShared::peerLeave, std::move(pe));
        if (countActivePeersForUser(entry.userId, id) == 0 && entry.userId != user_->userId()) {
            UserEvent ue;
            ue.userId = entry.userId;
            ue.peerId = id;
            shared_->emit(&RoomShared::userLeave, std::move(ue));
        }
    } else if (entry.active) {
        updateSnapshot();
    }
    auto p = entry.peer;
    if (p) {
        p->onClose(nullptr);
        p->onError(nullptr);
        destroyAlive(p);
    }
    PeerState* st = findState(id);
    if (st && st->connectedPeer == p) {
        detachConnectedPeer(*st, p.get());
        prunePeerStates();
        if (reannounce) scheduleReannounce();
    }
}

// -------------------------------------------------------------- internal actions

void RoomCore::setupInternalActions() {
    std::weak_ptr<RoomCore> weak = weak_from_this();

    auto* hsdata = wire_->registerAction("@_hsdata", true, true, 65536);
    hsdata->receiver = [weak](const std::string& id, Payload&& p, std::optional<Json>&&) {
        auto self = weak.lock();
        if (self && p.isJson()) self->onHandshakeData(id, p.json);
    };
    auto* hsready = wire_->registerAction("@_hsready", true, true, 131072);
    hsready->receiver = [weak](const std::string& id, Payload&& p, std::optional<Json>&&) {
        if (auto self = weak.lock()) self->onReadyFrame(id, p);
    };
    auto* leave = wire_->registerAction("@_leave", true, true);
    leave->receiver = [weak](const std::string& id, Payload&&, std::optional<Json>&&) {
        if (auto self = weak.lock()) self->exitPeer(id, nullptr, "peer left room");
    };

    // Ping: request action answered natively.
    auto* ping = wire_->registerAction("@_ping");
    ping->receiver = [weak](const std::string& id, Payload&&, std::optional<Json>&& meta) {
        auto self = weak.lock();
        if (!self || !meta || !meta->get("r").isString()) return;
        int& n = self->activeRequests_[id];
        if (n >= kMaxConcurrentRequestsPerPeer) {
            self->respond(id, meta->get("r").asString(), std::nullopt, "too many concurrent requests");
            return;
        }
        n++;
        self->respond(id, meta->get("r").asString(), Payload::fromText(""), "");
    };

    // Responses to our requests.
    auto* resp = wire_->registerAction("@_response");
    resp->acceptScope = [weak](const std::string& id, const std::optional<Json>& meta) {
        auto self = weak.lock();
        if (!self || !meta || !meta->get("r").isString()) return false;
        auto it = self->waiters_.find(meta->get("r").asString());
        return it != self->waiters_.end() && it->second.peerId == id;
    };
    resp->receiveGate = [weak](const WireMessageAlias& m) {
        auto self = weak.lock();
        if (!self || !m.metadata) return false;
        auto it = self->waiters_.find(m.metadata->get("r").asString());
        if (it == self->waiters_.end()) return false;
        if (m.metadata->get("e").isString()) return true; // error responses carry no payload to gate
        auto rc = self->requestCores_.find(it->second.type);
        if (rc == self->requestCores_.end()) return true;
        Action::ReceiveGate gate;
        {
            std::lock_guard<std::mutex> l(rc->second->mutex);
            gate = rc->second->gate;
        }
        if (!gate) return true;
        ReceiveContext ctx;
        ctx.peerId = m.peerId;
        ctx.userId = self->userIdOf(m.peerId);
        ctx.byteLength = m.size;
        ctx.metadata = std::nullopt;
        return gate(ctx);
    };
    resp->receiver = [weak](const std::string& id, Payload&& p, std::optional<Json>&& meta) {
        auto self = weak.lock();
        if (!self || !meta || !meta->get("r").isString()) return;
        std::string rid = meta->get("r").asString();
        auto it = self->waiters_.find(rid);
        if (it == self->waiters_.end() || it->second.peerId != id) return;
        RequestResult r;
        if (meta->get("e").isString()) {
            r.status = Status::failure(ErrorKind::Rejected, meta->get("e").asString());
        } else {
            r.payload = std::move(p);
        }
        self->finishWaiter(rid, std::move(r));
    };
    resp->onReject = [weak](const std::string& id, const std::optional<Json>& meta, const std::string& reason) {
        auto self = weak.lock();
        if (!self || !meta || !meta->get("r").isString()) return;
        std::string rid = meta->get("r").asString();
        auto it = self->waiters_.find(rid);
        if (it == self->waiters_.end() || it->second.peerId != id) return;
        RequestResult r;
        r.status = Status::failure(ErrorKind::Rejected, reason);
        self->finishWaiter(rid, std::move(r));
    };
}

void RoomCore::respond(const std::string& peerId, const std::string& requestId, std::optional<Payload> response,
                       const std::string& error) {
    auto it = activeRequests_.find(peerId);
    if (it != activeRequests_.end() && it->second > 0 && --it->second == 0) activeRequests_.erase(it);
    if (!entries_.count(peerId) || !entries_[peerId].active) return;
    protocol::WireSend ws;
    ws.type = "@_response";
    ws.targets = {peerId};
    ws.explicitTargets = true;
    Json meta = Json::object();
    meta.set("r", requestId);
    if (!response || !error.empty()) {
        ws.data = Payload::fromJson(Json(nullptr));
        meta.set("e", (error.empty() ? std::string("request failed") : error).substr(0, 512));
    } else {
        ws.data = std::move(*response);
    }
    ws.metadata = std::move(meta);
    wire_->send(std::move(ws));
}

void RoomCore::finishWaiter(const std::string& id, RequestResult result) {
    auto it = waiters_.find(id);
    if (it == waiters_.end()) return;
    Waiter w = std::move(it->second);
    waiters_.erase(it);
    cancelTimer(w.timer);
    if (w.cb) w.cb(result);
}

void RoomCore::sendRequest(const std::string& type, Payload data, RequestOptions options,
                           std::function<void(const RequestResult&)> cb) {
    auto fail = [&](ErrorKind k, const std::string& m) {
        RequestResult r;
        r.status = Status::failure(k, m);
        if (cb) cb(r);
    };
    if (phase_ != Phase::Active) return fail(ErrorKind::Disconnected, "room left");
    if (options.cancel.cancelled()) return fail(ErrorKind::Aborted, "operation aborted");
    auto it = entries_.find(options.target);
    if (it == entries_.end() || !it->second.active)
        return fail(ErrorKind::Disconnected, "no active peer with id " + options.target);
    std::string requestId = util::randomUuid();
    Waiter w;
    w.peerId = options.target;
    w.type = type;
    w.cb = std::move(cb);
    w.cancel = options.cancel;
    std::weak_ptr<RoomCore> weak = weak_from_this();
    if (options.timeoutMs > 0) {
        w.timer = engine_.schedule(options.timeoutMs, [weak, requestId] {
            auto self = weak.lock();
            if (!self) return;
            auto it = self->waiters_.find(requestId);
            if (it != self->waiters_.end()) it->second.timer = 0;
            RequestResult r;
            r.status = Status::failure(ErrorKind::Timeout, "request timed out");
            self->finishWaiter(requestId, std::move(r));
        });
    }
    waiters_[requestId] = std::move(w);
    Json meta = Json::object();
    meta.set("r", requestId);
    if (options.metadata) meta.set("m", *options.metadata);
    protocol::WireSend ws;
    ws.type = type;
    ws.data = std::move(data);
    ws.targets = {options.target};
    ws.explicitTargets = true;
    ws.metadata = std::move(meta);
    ws.cancel = options.cancel;
    if (options.onProgress) {
        auto shared = shared_;
        auto prog = options.onProgress;
        std::string target = options.target;
        ws.onProgress = [shared, prog, target](const std::string&, double p) {
            PeerContext ctx;
            ctx.peerId = target;
            shared->pushControl([prog, ctx, p] { prog(p, ctx); });
        };
    }
    ws.onComplete = [weak, requestId](const Status& s) {
        if (s.ok) return;
        auto self = weak.lock();
        if (!self) return;
        RequestResult r;
        r.status = s;
        self->finishWaiter(requestId, std::move(r));
    };
    wire_->send(std::move(ws));
}

void RoomCore::ping(const std::string& peerId, uint32_t timeoutMs, std::function<void(const Status&, uint32_t)> cb) {
    uint64_t start = engine_.nowMs();
    RequestOptions o;
    o.target = peerId;
    o.timeoutMs = timeoutMs;
    auto engine = &engine_;
    sendRequest("@_ping", Payload::fromText(""), o, [cb, start, engine](const RequestResult& r) {
        if (cb) cb(r.status, static_cast<uint32_t>(engine->nowMs() - start));
    });
}

// ----------------------------------------------------------- public action plumbing

void RoomCore::reportQueueOverflow() {
    // Messages are dropped when update() is not called often enough; never silently. One error per
    // overflow episode (the flag is cleared when the game thread drains the queue).
    if (shared_->overflowReported.exchange(true)) return;
    emitError("message-queue-full",
              "incoming action messages were dropped: update() is not draining fast enough "
              "(raise limits.maxQueuedMessages or call update() more often)");
}

void RoomCore::installRegistration(const std::shared_ptr<ActionCore>& core) {
    protocol::WireRegistration* reg = wire_->find(core->name);
    if (!reg) return;
    std::weak_ptr<RoomCore> weak = weak_from_this();
    if (core->hasListeners()) {
        reg->receiver = [weak, core](const std::string& peerId, Payload&& p, std::optional<Json>&& meta) {
            auto self = weak.lock();
            if (!self) return;
            PeerContext ctx;
            ctx.peerId = peerId;
            ctx.userId = self->userIdOf(peerId);
            ctx.metadata = std::move(meta);
            auto shared = core->shared.lock();
            if (!shared) return;
            bool queued = shared->pushMessage([core, p = std::move(p), ctx = std::move(ctx)]() mutable {
                std::vector<Action::MessageHandler> hs;
                std::vector<Action::RawHandler> raws;
                {
                    std::lock_guard<std::mutex> l(core->mutex);
                    for (auto& h : core->handlers) hs.push_back(h.second);
                    for (auto& h : core->rawHandlers) raws.push_back(h.second);
                }
                for (auto& h : hs) h(p, ctx);
                if (!raws.empty()) {
                    Bytes b = p.toBytes();
                    for (auto& h : raws) h(ctx.peerId, b.data(), b.size());
                }
            });
            if (!queued) self->reportQueueOverflow();
        };
    } else {
        reg->receiver = nullptr;
    }
    bool hasGate;
    {
        std::lock_guard<std::mutex> l(core->mutex);
        hasGate = static_cast<bool>(core->gate);
        reg->payloadFilter = core->filter;
    }
    if (hasGate) {
        reg->receiveGate = [weak, core](const WireMessageAlias& m) {
            auto self = weak.lock();
            Action::ReceiveGate gate;
            {
                std::lock_guard<std::mutex> l(core->mutex);
                gate = core->gate;
            }
            if (!gate) return true;
            ReceiveContext ctx;
            ctx.peerId = m.peerId;
            ctx.userId = self ? self->userIdOf(m.peerId) : m.peerId;
            ctx.byteLength = m.size;
            ctx.metadata = m.metadata;
            return gate(ctx);
        };
    } else {
        reg->receiveGate = nullptr;
    }
    reg->onProgress = [core](const std::string& peerId, const std::optional<Json>& meta, double progress) {
        std::vector<Action::ProgressHandler> hs;
        {
            std::lock_guard<std::mutex> l(core->mutex);
            for (auto& h : core->progressHandlers) hs.push_back(h.second);
        }
        if (hs.empty()) return;
        PeerContext ctx;
        ctx.peerId = peerId;
        ctx.metadata = meta;
        auto shared = core->shared.lock();
        if (!shared) return;
        shared->pushControl([hs, ctx, progress] {
            for (auto& h : hs) h(progress, ctx);
        });
    };
}

void RoomCore::registerAction(const std::shared_ptr<ActionCore>& core) {
    if (phase_ != Phase::Active || !wire_) return;
    actionCores_[core->name] = core;
    if (!wire_->registerAction(core->name, false, false, cfg_.limits.maxMessageBytes)) return;
    installRegistration(core);
    wire_->registrationChanged(core->name);
}

void RoomCore::refreshAction(const std::shared_ptr<ActionCore>& core) {
    if (phase_ != Phase::Active || !wire_) return;
    installRegistration(core);
    wire_->registrationChanged(core->name);
}

void RoomCore::registerRequest(const std::shared_ptr<RequestCore>& core) {
    if (phase_ != Phase::Active || !wire_) return;
    requestCores_[core->name] = core;
    wire_->registerAction(core->name, false, false, cfg_.limits.maxMessageBytes);
    refreshRequest(core);
}

void RoomCore::refreshRequest(const std::shared_ptr<RequestCore>& core) {
    if (phase_ != Phase::Active || !wire_) return;
    protocol::WireRegistration* reg = wire_->find(core->name);
    if (!reg) return;
    std::weak_ptr<RoomCore> weak = weak_from_this();
    bool hasHandler, hasGate;
    {
        std::lock_guard<std::mutex> l(core->mutex);
        hasHandler = static_cast<bool>(core->handler);
        hasGate = static_cast<bool>(core->gate);
    }
    if (hasHandler) {
        reg->receiver = [weak, core](const std::string& peerId, Payload&& p, std::optional<Json>&& meta) {
            if (auto self = weak.lock()) self->deliverRequest(core, peerId, std::move(p), std::move(meta));
        };
    } else {
        reg->receiver = nullptr;
    }
    if (hasGate) {
        reg->receiveGate = [weak, core](const WireMessageAlias& m) {
            auto self = weak.lock();
            Action::ReceiveGate gate;
            {
                std::lock_guard<std::mutex> l(core->mutex);
                gate = core->gate;
            }
            if (!gate) return true;
            ReceiveContext ctx;
            ctx.peerId = m.peerId;
            ctx.userId = self ? self->userIdOf(m.peerId) : m.peerId;
            ctx.byteLength = m.size;
            if (m.metadata && m.metadata->has("m")) ctx.metadata = m.metadata->get("m");
            return gate(ctx);
        };
    } else {
        reg->receiveGate = nullptr;
    }
    // A rejected request is answered with an error response.
    reg->onReject = [weak](const std::string& peerId, const std::optional<Json>& meta, const std::string& reason) {
        auto self = weak.lock();
        if (self && meta && meta->get("r").isString()) self->respond(peerId, meta->get("r").asString(), std::nullopt, reason);
    };
    wire_->registrationChanged(core->name);
}

void RoomCore::deliverRequest(const std::shared_ptr<RequestCore>& rc, const std::string& peerId, Payload&& payload,
                              std::optional<Json>&& meta) {
    if (!meta || !meta->get("r").isString()) return;
    std::string requestId = meta->get("r").asString();
    int& n = activeRequests_[peerId];
    if (n >= kMaxConcurrentRequestsPerPeer) {
        respond(peerId, requestId, std::nullopt, "too many concurrent requests");
        return;
    }
    n++;
    PeerContext ctx;
    ctx.peerId = peerId;
    ctx.userId = userIdOf(peerId);
    if (meta->has("m")) ctx.metadata = meta->get("m");
    std::weak_ptr<RoomCore> weak = weak_from_this();
    Engine* engine = &engine_;
    auto shared = rc->shared.lock();
    bool queued = shared && shared->pushMessage([rc, weak, engine, payload = std::move(payload), ctx, requestId]() mutable {
        RequestAction::RequestHandler handler;
        {
            std::lock_guard<std::mutex> l(rc->mutex);
            handler = rc->handler;
        }
        std::optional<Payload> response;
        std::string error;
        if (!handler) {
            error = "no active request handler";
        } else {
            response = handler(payload, ctx);
            if (!response) error = "request handler returned undefined";
        }
        engine->post([weak, ctx, requestId, response = std::move(response), error]() mutable {
            if (auto self = weak.lock()) self->respond(ctx.peerId, requestId, std::move(response), error);
        });
    });
    if (!queued) respond(peerId, requestId, std::nullopt, "request queue full");
}

void RoomCore::sendWire(protocol::WireSend request) {
    if (phase_ != Phase::Active || !wire_) {
        if (request.onComplete) request.onComplete(Status::failure(ErrorKind::Disconnected, "room left"));
        return;
    }
    if (request.data.byteLength() > cfg_.limits.maxMessageBytes) {
        if (request.onComplete)
            request.onComplete(Status::failure(ErrorKind::Failed, "payload exceeds limits.maxMessageBytes"));
        return;
    }
    wire_->send(std::move(request));
}

// ------------------------------------------------------------------------ leave

void RoomCore::leave(std::function<void()> done) {
    if (phase_ == Phase::Left) {
        if (done) done();
        return;
    }
    if (done) leaveDone_.push_back(std::move(done));
    if (phase_ == Phase::Leaving) return;
    phase_ = Phase::Leaving;
    for (auto& s : slots_) {
        s.announcing = false;
        cancelTimer(s.announceTimer);
    }
    cancelTimer(reannounceTimer_);

    std::vector<std::string> ids;
    for (auto& kv : entries_) ids.push_back(kv.first);
    if (!ids.empty() && wire_) {
        protocol::WireSend ws;
        ws.type = "@_leave";
        ws.data = Payload::fromText("");
        ws.targets = ids;
        ws.explicitTargets = true;
        wire_->send(std::move(ws));
        wire_->tick();
    }
    // Strong capture: Room::leave() drops RoomShared::core right after this task is queued (to break the RoomShared <-> RoomCore cycle),
    // so the core has to keep itself alive until the teardown below has run. The lambda (and with it this reference) is destroyed after it runs.
    auto keepAlive = shared_from_this();
    engine_.schedule(ids.empty() ? 0 : kLeaveFlushMs, [keepAlive] {
        auto self = keepAlive;
        std::vector<std::shared_ptr<webrtc::Peer>> peers;
        for (auto& kv : self->entries_) {
            self->cancelTimer(kv.second.hsTimer);
            if (kv.second.peer) {
                kv.second.peer->onClose(nullptr);
                kv.second.peer->onError(nullptr);
                peers.push_back(kv.second.peer);
            }
        }
        self->entries_.clear();
        for (auto& kv : self->states_) {
            PeerState& s = kv.second;
            if (s.connectedPeer) s.connectedPeer->onClose(nullptr);
            self->destroyAlive(s.connectedPeer);
            self->destroyAlive(s.inPeer);
            self->destroyAlive(s.outPeer);
            self->cancelTimer(s.inExpiry);
            self->cancelTimer(s.outExpiry);
            self->clearRelaySlots(s);
        }
        self->states_.clear();
        self->clearPool();
        for (auto& p : peers) self->destroyAlive(p);
        for (auto& s : self->slots_) {
            self->cancelTimer(s.announceTimer);
            s.relay->onState = nullptr;
            s.relay->onReady = nullptr;
            s.relay->stop();
        }
        std::vector<std::string> ids;
        for (auto& kv : self->waiters_) ids.push_back(kv.first);
        for (auto& id : ids) {
            RequestResult r;
            r.status = Status::failure(ErrorKind::Disconnected, "room left");
            self->finishWaiter(id, std::move(r));
        }
        if (self->tickerId_) {
            self->engine_.removeTicker(self->tickerId_);
            self->tickerId_ = 0;
        }
        self->phase_ = Phase::Left;
        {
            std::lock_guard<std::mutex> lock(self->shared_->mutex);
            self->shared_->peers.clear();
        }
        auto done = std::move(self->leaveDone_);
        self->leaveDone_.clear();
        for (auto& d : done) d();
    });
}

} // namespace detail
} // namespace wiistero
