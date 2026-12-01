#include "webrtc/peer.hpp"

#include <algorithm>

#include "protocol/action_wire.hpp"
#include "wiistero/json.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace webrtc {

namespace {
constexpr uint32_t kIceCandidateSettleMs = 150;
constexpr uint32_t kDisconnectedCloseDelayMs = 5000;
constexpr size_t kMaxPendingRemoteCandidates = 128;
constexpr size_t kMaxRemoteCandidateLen = 8192;
constexpr size_t kMaxPendingFrames = 64;

bool isDeadState(PcState s) { return s == PcState::Failed || s == PcState::Closed; }

std::string extractAttr(const std::string& sdp, const std::string& attr) {
    size_t pos = sdp.find("a=" + attr + ":");
    if (pos == std::string::npos) return {};
    pos += attr.size() + 3;
    size_t end = sdp.find_first_of("\r\n", pos);
    return sdp.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

bool matchesTarget(const std::string& text, bool expectsTurn, bool expectsStun) {
    if (expectsTurn) return text.find(" typ relay") != std::string::npos;
    if (expectsStun)
        return text.find(" typ srflx") != std::string::npos || text.find(" typ relay") != std::string::npos ||
               text.find(" typ prflx") != std::string::npos;
    return text.find(" typ host") != std::string::npos || text.find(" typ srflx") != std::string::npos ||
           text.find(" typ relay") != std::string::npos || text.find(" typ prflx") != std::string::npos;
}
} // namespace

std::shared_ptr<Peer> Peer::create(bool initiator, PeerOptions options, core::Executor& exec) {
    std::shared_ptr<Peer> p(new Peer(initiator, std::move(options), exec));
    p->init();
    return p;
}

Peer::Peer(bool initiator, PeerOptions options, core::Executor& exec)
    : initiator_(initiator), opt_(std::move(options)), exec_(exec) {}

Peer::~Peer() {
    if (conn_) conn_->close();
}

void Peer::cancelTimer(uint64_t& id) {
    if (id) {
        exec_.cancel(id);
        id = 0;
    }
}

void Peer::init() {
    conn_ = opt_.factory ? opt_.factory(opt_.rtc) : makeDefaultConnection(opt_.rtc);
    if (!conn_) {
        closed_ = true;
        // report asynchronously so callers can attach handlers first
        auto self = shared_from_this();
        exec_.post([self] {
            if (self->errorHandler_) self->errorHandler_("could not create peer connection");
            if (self->closeHandler_) self->closeHandler_();
        });
        return;
    }
    bindBackend();
    if (initiator_) {
        conn_->createDataChannel("data");
        if (!conn_->setLocalDescription("offer")) {
            emitClose();
        }
    }
}

void Peer::bindBackend() {
    std::weak_ptr<Peer> weak = shared_from_this();
    core::Executor* exec = &exec_;
    auto on = [weak, exec](std::function<void(Peer&)> fn) {
        exec->post([weak, fn]() {
            if (auto p = weak.lock())
                if (!p->closed_) fn(*p);
        });
    };
    RtcConnection::Callbacks cb;
    cb.onLocalDescription = [on](const std::string& type, const std::string& sdp) {
        on([type, sdp](Peer& p) { p.onLocalDescription(type, sdp); });
    };
    cb.onLocalCandidate = [on](const std::string& c, const std::string& mid) {
        on([c, mid](Peer& p) { p.onLocalCandidate(c, mid); });
    };
    cb.onGatheringState = [on](GatheringState s) {
        on([s](Peer& p) { p.onGathering(s); });
    };
    cb.onState = [on](PcState) {
        on([](Peer& p) { p.onPcState(); });
    };
    cb.onIceState = [on](PcState) {
        on([](Peer& p) { p.onPcState(); });
    };
    cb.onChannelOpen = [on] {
        on([](Peer& p) { p.onChannelOpen(); });
    };
    cb.onChannelClosed = [on] {
        on([](Peer& p) { p.onChannelClosed(); });
    };
    cb.onChannelError = [on](const std::string& e) {
        on([e](Peer& p) {
            if (e.find("User-Initiated Abort") != std::string::npos) return;
            if (p.errorHandler_) p.errorHandler_(e.empty() ? "data channel error" : e);
        });
    };
    cb.onMessage = [on](Bytes&& d) {
        auto shared = std::make_shared<Bytes>(std::move(d));
        on([shared](Peer& p) { p.onMessage(std::move(*shared)); });
    };
    conn_->setCallbacks(std::move(cb));
}

std::string Peer::localUfrag() const { return conn_ ? extractAttr(conn_->localSdp(), "ice-ufrag") : std::string(); }
std::string Peer::remoteUfrag() const { return conn_ ? extractAttr(conn_->remoteSdp(), "ice-ufrag") : std::string(); }

void Peer::settleInitialOffer(const std::optional<Signal>& s) {
    if (!initialOfferPending_) return;
    initialOfferPending_ = false;
    settledOffer_ = s;
    auto waiters = std::move(offerWaiters_);
    offerWaiters_.clear();
    for (auto& w : waiters) w(s);
}

void Peer::getOffer(std::function<void(std::optional<Signal>)> cb) {
    if (!initiator_) {
        cb(std::nullopt);
        return;
    }
    if (!initialOfferPending_ || closed_) {
        cb(settledOffer_);
        return;
    }
    offerWaiters_.push_back(std::move(cb));
}

void Peer::emitSignal(const Signal& s) {
    if (closed_) return;
    if (s.type == "offer") {
        bool wasPending = initialOfferPending_;
        settleInitialOffer(s);
        if (wasPending && signalHandlers_.empty() && !hasRemoteDescription_) return;
    }
    if (signalHandlers_.empty()) {
        pendingSignals_.push_back(s);
        return;
    }
    auto handlers = signalHandlers_;
    for (auto& h : handlers) h(s);
}

void Peer::addSignalHandler(std::function<void(const Signal&)> fn) {
    if (closed_) return;
    bool first = signalHandlers_.empty();
    signalHandlers_.push_back(std::move(fn));
    if (first) {
        while (!pendingSignals_.empty() && !closed_) {
            Signal s = std::move(pendingSignals_.front());
            pendingSignals_.pop_front();
            auto handlers = signalHandlers_;
            for (auto& h : handlers) h(s);
        }
    }
}

void Peer::onLocalDescription(const std::string& type, const std::string& sdp) {
    hasLocalDescription_ = true;
    if (opt_.trickleIce) {
        emitSignal({type, sdp});
        return;
    }
    gatherPending_ = true;
    gatherType_ = type;
    cancelTimer(gatherTimeoutTimer_);
    std::weak_ptr<Peer> weak = shared_from_this();
    gatherTimeoutTimer_ = exec_.schedule(opt_.iceTimeoutMs, [weak] {
        if (auto p = weak.lock()) {
            p->gatherTimeoutTimer_ = 0;
            p->finishGathering();
        }
    });
    if (conn_->gatheringState() == GatheringState::Complete) {
        finishGathering();
        return;
    }
    if (matchesTarget(conn_->localSdp(), opt_.expectsTurn, opt_.expectsStun)) {
        cancelTimer(gatherSettleTimer_);
        gatherSettleTimer_ = exec_.schedule(kIceCandidateSettleMs, [weak] {
            if (auto p = weak.lock()) {
                p->gatherSettleTimer_ = 0;
                p->finishGathering();
            }
        });
    }
}

void Peer::onLocalCandidate(const std::string& candidate, const std::string& mid) {
    if (candidate.empty()) return;
    if (opt_.trickleIce) {
        Json j = Json::object();
        j.set("candidate", candidate);
        j.set("sdpMid", mid);
        j.set("sdpMLineIndex", 0);
        std::string ufrag = localUfrag();
        if (!ufrag.empty()) j.set("usernameFragment", ufrag);
        emitSignal({"candidate", j.dump()});
        return;
    }
    if (gatherPending_ && matchesTarget(candidate, opt_.expectsTurn, opt_.expectsStun)) {
        cancelTimer(gatherSettleTimer_);
        std::weak_ptr<Peer> weak = shared_from_this();
        gatherSettleTimer_ = exec_.schedule(kIceCandidateSettleMs, [weak] {
            if (auto p = weak.lock()) {
                p->gatherSettleTimer_ = 0;
                p->finishGathering();
            }
        });
    }
}

void Peer::onGathering(GatheringState s) {
    if (s == GatheringState::Complete && gatherPending_) finishGathering();
}

void Peer::finishGathering() {
    if (!gatherPending_ || closed_) return;
    gatherPending_ = false;
    cancelTimer(gatherTimeoutTimer_);
    cancelTimer(gatherSettleTimer_);
    emitSignal({gatherType_, conn_->localSdp()});
}

void Peer::signal(const Signal& s) {
    if (closed_ || !conn_) return;
    std::string err;
    if (s.type == "candidate") {
        if (s.sdp.size() > kMaxRemoteCandidateLen) return;
        Json j;
        if (!Json::parse(s.sdp, j) || !j.isObject()) {
            WLOG_DEBUG("ignoring malformed remote candidate");
            return;
        }
        RemoteCandidate rc;
        rc.candidate = j.get("candidate").asString();
        rc.mid = j.get("sdpMid").isString() ? j.get("sdpMid").asString() : "0";
        rc.ufrag = j.get("usernameFragment").isString() ? j.get("usernameFragment").asString() : "";
        if (rc.candidate.empty()) return; // end-of-candidates marker
        if (!hasRemoteDescription_ || !candidateApplicable(rc.ufrag)) {
            if (pendingRemote_.size() >= kMaxPendingRemoteCandidates) pendingRemote_.pop_front();
            pendingRemote_.push_back(rc);
            return;
        }
        if (!conn_->addRemoteCandidate(rc.candidate, rc.mid, err)) WLOG_DEBUG("addRemoteCandidate: %s", err.c_str());
        return;
    }
    if (conn_->channelOpen()) return; // no renegotiation for data-only sessions
    if (s.type == "offer") {
        if (initiator_) return; // glare is resolved by peer-ID ordering upstream
        if (!conn_->setRemoteDescription("offer", s.sdp, err)) {
            if (errorHandler_) errorHandler_("failed to apply remote signal: " + err);
            return;
        }
        hasRemoteDescription_ = true;
        flushRemoteCandidates();
        if (!conn_->setLocalDescription("answer") && errorHandler_) errorHandler_("failed to create answer");
    } else if (s.type == "answer") {
        if (!initiator_) return;
        if (!conn_->setRemoteDescription("answer", s.sdp, err)) {
            if (errorHandler_) errorHandler_("failed to apply remote signal: " + err);
            return;
        }
        hasRemoteDescription_ = true;
        flushRemoteCandidates();
    }
}

bool Peer::candidateApplicable(const std::string& ufrag) const {
    if (ufrag.empty()) return true;
    std::string remote = remoteUfrag();
    return remote.empty() || remote == ufrag;
}

void Peer::flushRemoteCandidates() {
    std::string remote = remoteUfrag();
    std::deque<RemoteCandidate> keep;
    std::string err;
    while (!pendingRemote_.empty()) {
        RemoteCandidate rc = std::move(pendingRemote_.front());
        pendingRemote_.pop_front();
        if (!rc.ufrag.empty() && !remote.empty() && rc.ufrag != remote) continue; // stale
        if (!conn_->addRemoteCandidate(rc.candidate, rc.mid, err)) WLOG_DEBUG("addRemoteCandidate: %s", err.c_str());
    }
}

void Peer::onPcState() {
    if (closed_) return;
    PcState cs = conn_->state(), is = conn_->iceState();
    if (stateHandler_ && (!reportedAny_ || lastReportedState_ != cs)) {
        reportedAny_ = true;
        lastReportedState_ = cs;
        auto h = stateHandler_;
        h(cs);
        if (closed_) return;
    }
    if (isDeadState(cs) || isDeadState(is)) {
        emitClose();
        return;
    }
    if (cs == PcState::Connected || cs == PcState::Connecting || is == PcState::Connected ||
        is == PcState::Connecting) {
        cancelTimer(graceTimer_);
        return;
    }
    if ((cs == PcState::Disconnected || is == PcState::Disconnected) && graceTimer_ == 0) {
        std::weak_ptr<Peer> weak = shared_from_this();
        graceTimer_ = exec_.schedule(kDisconnectedCloseDelayMs, [weak] {
            auto p = weak.lock();
            if (!p || p->closed_) return;
            p->graceTimer_ = 0;
            if (p->conn_->state() == PcState::Disconnected || p->conn_->iceState() == PcState::Disconnected)
                p->emitClose();
        });
    }
}

void Peer::onChannelOpen() {
    channelOpenSeen_ = true;
    if (!closed_ && connectHandler_) connectHandler_();
}

void Peer::onChannelClosed() { emitClose(); }

void Peer::failData() {
    WLOG_WARN("excessive pre-handler data; disconnecting peer");
    emitClose();
}

void Peer::onMessage(Bytes&& data) {
    if (closed_) return;
    size_t maxFrame = dataHandler_ ? protocol::kMaxBulkFrameBytes : protocol::kMaxRoomFrameBytes;
    if (data.size() > maxFrame) {
        failData();
        return;
    }
    if (dataHandler_) {
        auto h = dataHandler_;
        h(data);
        return;
    }
    if (pendingData_.empty()) {
        std::weak_ptr<Peer> weak = shared_from_this();
        pendingDataTimer_ = exec_.schedule(protocol::kPendingDataTimeoutMs, [weak] {
            if (auto p = weak.lock()) {
                p->pendingDataTimer_ = 0;
                p->failData();
            }
        });
    } else if (pendingData_.size() >= kMaxPendingFrames) {
        failData();
        return;
    }
    pendingData_.push_back(std::move(data));
}

void Peer::onData(std::function<void(const Bytes&)> fn) {
    if (closed_) return;
    cancelTimer(pendingDataTimer_);
    dataHandler_ = std::move(fn);
    while (!pendingData_.empty() && dataHandler_ && !closed_) {
        Bytes f = std::move(pendingData_.front());
        pendingData_.pop_front();
        auto h = dataHandler_;
        h(f);
    }
}

bool Peer::sendData(const Bytes& frame) {
    if (closed_ || !conn_) return false;
    return conn_->sendMessage(frame);
}

void Peer::destroy() {
    cancelTimer(graceTimer_);
    emitClose();
}

void Peer::emitClose() {
    if (closed_) return;
    closed_ = true;
    cancelTimer(graceTimer_);
    cancelTimer(gatherTimeoutTimer_);
    cancelTimer(gatherSettleTimer_);
    cancelTimer(pendingDataTimer_);
    settleInitialOffer(std::nullopt);
    pendingData_.clear();
    pendingSignals_.clear();
    signalHandlers_.clear();
    pendingRemote_.clear();
    dataHandler_ = nullptr;
    if (conn_) conn_->close();
    if (stateHandler_) {
        auto sh = std::move(stateHandler_);
        stateHandler_ = nullptr;
        if (!reportedAny_ || (lastReportedState_ != PcState::Closed && lastReportedState_ != PcState::Failed))
            sh(PcState::Closed);
    }
    auto ch = std::move(closeHandler_);
    closeHandler_ = nullptr;
    if (ch) ch();
}

bool Peer::channelOpen() const { return !closed_ && conn_ && conn_->channelOpen(); }
size_t Peer::bufferedAmount() const { return (!closed_ && conn_) ? conn_->bufferedAmount() : 0; }
size_t Peer::maxMessageSize() const { return (!closed_ && conn_) ? conn_->maxMessageSize() : 0; }
std::string Peer::localSdp() const { return (!closed_ && conn_) ? conn_->localSdp() : std::string(); }
std::string Peer::remoteSdp() const { return (!closed_ && conn_) ? conn_->remoteSdp() : std::string(); }
PcState Peer::state() const { return conn_ ? conn_->state() : PcState::Closed; }
PcState Peer::iceState() const { return conn_ ? conn_->iceState() : PcState::Closed; }

Peer::Health Peer::health() const {
    if (closed_ || isDeadState(state()) || isDeadState(iceState()) || (channelOpenSeen_ && !channelOpen()))
        return Health::Stale;
    return channelOpen() ? Health::Live : Health::Transient;
}

} // namespace webrtc
} // namespace wiistero
