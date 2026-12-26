#include "protocol/action_wire.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <unordered_map>

#include "utils/util.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace protocol {

namespace {

constexpr size_t kMaxPendingTransfers = 1024;
constexpr size_t kMaxPendingPerPeer = 64;
constexpr size_t kMaxPreListenerMessages = 32;
constexpr uint64_t kPreListenerTtlMs = 10000;
constexpr size_t kMaxControlBuffered = 1024 * 1024;

void putU16(Bytes& b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v >> 8);
    b[off + 1] = static_cast<uint8_t>(v);
}
void putU32(Bytes& b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; i++) b[off + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
}
void putF64(Bytes& b, size_t off, double d) {
    uint64_t u;
    std::memcpy(&u, &d, 8);
    for (int i = 0; i < 8; i++) b[off + i] = static_cast<uint8_t>(u >> (56 - 8 * i));
}
uint16_t getU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
uint32_t getU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}
double getF64(const uint8_t* p) {
    uint64_t u = 0;
    for (int i = 0; i < 8; i++) u = (u << 8) | p[i];
    double d;
    std::memcpy(&d, &u, 8);
    return d;
}

Bytes controlFrame(uint8_t kind, uint32_t id, const std::string& reason = "") {
    std::string text = reason.substr(0, 200);
    Bytes f(kControlHeaderSize + text.size());
    f[0] = kWireVersion;
    f[1] = kind;
    putU32(f, 2, id);
    std::memcpy(f.data() + kControlHeaderSize, text.data(), text.size());
    return f;
}

bool decodePayload(const uint8_t* data, size_t len, uint8_t format, Payload& out) {
    if (format == kBinary) {
        out = Payload::fromBinary(data, len);
        return true;
    }
    const std::string_view s(reinterpret_cast<const char*>(data), len);
    if (format == kJson) {
        Json j;
        if (!Json::parse(s, j)) return false;
        out = Payload::fromJson(std::move(j));
        return true;
    }
    out = Payload::fromText(std::string(s));
    return true;
}

} // namespace

struct ActionWire::Impl {
    Deps deps;
    std::unordered_map<std::string, std::unique_ptr<WireRegistration>> regs;

    // ----- sending
    struct Group {
        WireSend req;
        size_t remaining = 0;
        bool failed = false;
        Status status;
        bool completed = false;
        void finishOne(const Status& s) {
            if (!s.ok && !failed) {
                failed = true;
                status = s;
            }
            if (remaining > 0 && --remaining == 0) complete();
        }
        void complete() {
            if (completed) return;
            completed = true;
            if (req.onComplete) req.onComplete(failed ? status : Status::success());
        }
    };
    struct OutInline {
        Bytes frame;
        std::shared_ptr<Group> group;
    };
    struct BulkOut {
        uint32_t id = 0;
        std::shared_ptr<Group> group;
        Bytes offerFrame;
        std::shared_ptr<const Bytes> source;
        size_t offset = 0;
        size_t chunkSize = 0;
        enum State { OfferQueued, Offering, Streaming } state = OfferQueued;
        uint64_t lastSeen = 0;
        std::optional<Json> meta;
        bool offerSent = false;
    };
    struct PeerTx {
        std::deque<Bytes> control;
        std::deque<OutInline> inlineQ;
        std::map<uint32_t, BulkOut> bulks;
    };
    std::map<std::string, PeerTx> tx;
    uint32_t nextTransferId = 0;

    // ----- receiving
    struct RxBulk {
        WireMessage msg;
        uint32_t id = 0;
        size_t chunkSize = 0;
        enum State { Waiting, Accepted, Receiving, Buffered } state = Waiting;
        Bytes data;
        Bytes seen;
        uint64_t received = 0;
        uint64_t lastSeen = 0;
    };
    struct PeerRx {
        std::map<uint32_t, RxBulk> bulk;
        bool hasActive = false;
        uint32_t activeId = 0;
    };
    std::map<std::string, PeerRx> rx;
    std::deque<std::pair<std::string, uint32_t>> waitingOrder;
    uint64_t reservedBytes = 0;
    size_t pendingCount = 0;

    struct PreEntry {
        WireMessage msg;
        Bytes data;
        uint64_t at;
    };
    std::map<std::string, std::map<std::string, std::deque<PreEntry>>> preListener;
    std::set<std::string> failedPeers;

    explicit Impl(Deps d) : deps(std::move(d)) {}

    uint64_t now() const { return deps.nowMs ? deps.nowMs() : util::nowMs(); }

    void failPeer(const std::string& peerId, const std::string& reason, bool violation = true) {
        if (!failedPeers.insert(peerId).second) return;
        WLOG_WARN("%s; disconnecting peer %s", reason.c_str(), peerId.c_str());
        if (deps.onPeerError) deps.onPeerError(peerId, reason, violation);
    }

    void sendControl(const std::string& peerId, uint8_t kind, uint32_t id, const std::string& reason = "") {
        WireTransport* t = deps.resolveTransport(peerId, true);
        if (!t || !t->isOpen()) return;
        tx[peerId].control.push_back(controlFrame(kind, id, reason));
    }

    void notifyRejected(const WireMessage& msg, const std::string& reason, bool bulk, uint32_t bulkId) {
        auto it = regs.find(msg.type);
        if (it != regs.end() && it->second->onReject) it->second->onReject(msg.peerId, msg.metadata, reason);
        if (bulk) sendControl(msg.peerId, kRejected, bulkId, reason);
    }

    // ---------------------------------------------------------------- sending
    void failOutgoingPeer(const std::string& peerId, ErrorKind kind, const std::string& message) {
        auto it = tx.find(peerId);
        if (it == tx.end()) return;
        PeerTx pt = std::move(it->second);
        tx.erase(it);
        Status st = Status::failure(kind, message);
        for (auto& i : pt.inlineQ) i.group->finishOne(st);
        for (auto& kv : pt.bulks) kv.second.group->finishOne(st);
    }

    bool pumpPeer(const std::string& peerId) {
        auto it = tx.find(peerId);
        if (it == tx.end()) return false;
        PeerTx& pt = it->second;
        WireTransport* t = deps.resolveTransport(peerId, true);
        if (!t || !t->isOpen()) {
            failOutgoingPeer(peerId, ErrorKind::Disconnected, "peer disconnected");
            return false;
        }
        bool progressed = true;
        bool any = false;
        while (progressed && t->bufferedAmount() < deps.highWaterBytes) {
            progressed = false;
            if (!pt.control.empty()) {
                Bytes f = std::move(pt.control.front());
                pt.control.pop_front();
                if (t->bufferedAmount() > kMaxControlBuffered || !t->sendFrame(f)) {
                    failPeer(peerId, "unable to send action control", false);
                    return any;
                }
                progressed = any = true;
                continue;
            }
            if (!pt.inlineQ.empty()) {
                OutInline item = std::move(pt.inlineQ.front());
                pt.inlineQ.pop_front();
                if (item.group->req.cancel.cancelled()) {
                    item.group->finishOne(Status::failure(ErrorKind::Aborted, "operation aborted"));
                } else if (!t->sendFrame(item.frame)) {
                    item.group->finishOne(Status::failure(ErrorKind::Disconnected, "peer disconnected"));
                } else {
                    if (item.group->req.onProgress) item.group->req.onProgress(peerId, 1.0);
                    item.group->finishOne(Status::success());
                }
                progressed = any = true;
                continue;
            }
            for (auto bit = pt.bulks.begin(); bit != pt.bulks.end();) {
                BulkOut& b = bit->second;
                if (b.group->req.cancel.cancelled()) {
                    if (b.offerSent) pt.control.push_back(controlFrame(kCancelled, b.id));
                    b.group->finishOne(Status::failure(ErrorKind::Aborted, "operation aborted"));
                    bit = pt.bulks.erase(bit);
                    progressed = any = true;
                    continue;
                }
                if (b.state == BulkOut::OfferQueued) {
                    if (!t->sendFrame(b.offerFrame)) {
                        b.group->finishOne(Status::failure(ErrorKind::Disconnected, "peer disconnected"));
                        bit = pt.bulks.erase(bit);
                        continue;
                    }
                    b.state = BulkOut::Offering;
                    b.offerSent = true;
                    b.lastSeen = now();
                    progressed = any = true;
                } else if (b.state == BulkOut::Streaming) {
                    size_t size = b.source->size();
                    size_t len = std::min(b.chunkSize, size - b.offset);
                    Bytes f(kChunkHeaderSize + len);
                    f[0] = kWireVersion;
                    f[1] = kChunk;
                    putU32(f, 2, b.id);
                    putF64(f, kControlHeaderSize, static_cast<double>(b.offset));
                    std::memcpy(f.data() + kChunkHeaderSize, b.source->data() + b.offset, len);
                    if (!t->sendFrame(f)) {
                        b.group->finishOne(Status::failure(ErrorKind::Disconnected, "peer disconnected"));
                        bit = pt.bulks.erase(bit);
                        continue;
                    }
                    b.offset += len;
                    progressed = any = true;
                    if (b.group->req.onProgress)
                        b.group->req.onProgress(peerId, static_cast<double>(b.offset) / static_cast<double>(size));
                    if (b.offset >= size) {
                        b.group->finishOne(Status::success());
                        bit = pt.bulks.erase(bit);
                        continue;
                    }
                }
                ++bit;
                if (t->bufferedAmount() >= deps.highWaterBytes) break;
            }
        }
        if (pt.control.empty() && pt.inlineQ.empty() && pt.bulks.empty()) tx.erase(peerId);
        return any;
    }

    // -------------------------------------------------------------- receiving
    uint64_t payloadLimit(const WireRegistration* r) const {
        return std::min<uint64_t>(deps.maxReceiveBytes, r ? r->maxPayloadBytes : UINT64_MAX);
    }

    void deliver(WireRegistration& reg, const WireMessage& msg, const uint8_t* data, size_t len) {
        if (reg.payloadFilter && !reg.payloadFilter(msg.peerId, data, len)) return;
        Payload p;
        if (!decodePayload(data, len, msg.format, p)) {
            failPeer(msg.peerId, "invalid action payload");
            return;
        }
        if (reg.onProgress) reg.onProgress(msg.peerId, msg.metadata, 1.0);
        if (reg.receiver) {
            std::optional<Json> meta = msg.metadata;
            reg.receiver(msg.peerId, std::move(p), std::move(meta));
        }
    }

    void bufferPreListener(const WireMessage& msg, const uint8_t* data, size_t len) {
        auto& ring = preListener[msg.peerId][msg.type];
        uint64_t t = now();
        while (!ring.empty() && t - ring.front().at > kPreListenerTtlMs) ring.pop_front();
        if (ring.size() >= kMaxPreListenerMessages) ring.pop_front();
        ring.push_back({msg, Bytes(data, data + len), t});
    }

    void flushPreListener(const std::string& type, WireRegistration& reg) {
        if (!reg.receiver) return;
        uint64_t t = now();
        std::vector<std::string> peerIds;
        for (auto& kv : preListener) peerIds.push_back(kv.first);
        for (const auto& peerId : peerIds) {
            for (;;) {
                auto pit = preListener.find(peerId);
                if (pit == preListener.end()) break;
                auto tit = pit->second.find(type);
                if (tit == pit->second.end() || tit->second.empty()) {
                    if (tit != pit->second.end()) pit->second.erase(tit);
                    if (pit->second.empty()) preListener.erase(pit);
                    break;
                }
                PreEntry e = std::move(tit->second.front());
                tit->second.pop_front();
                if (t - e.at > kPreListenerTtlMs) continue;
                if (e.msg.size > payloadLimit(&reg)) {
                    notifyRejected(e.msg, "payload exceeds receiver size limit", false, 0);
                    continue;
                }
                if (reg.receiveGate && !reg.receiveGate(e.msg)) {
                    notifyRejected(e.msg, "payload rejected by receiver", false, 0);
                    continue;
                }
                deliver(reg, e.msg, e.data.data(), e.data.size());
                if (!reg.receiver) break;
            }
        }
    }

    void releaseBulk(const std::string& peerId, uint32_t id) {
        auto pit = rx.find(peerId);
        if (pit == rx.end()) return;
        auto bit = pit->second.bulk.find(id);
        if (bit == pit->second.bulk.end()) return;
        RxBulk& b = bit->second;
        if (b.state == RxBulk::Accepted || b.state == RxBulk::Receiving || b.state == RxBulk::Buffered)
            reservedBytes -= b.msg.size;
        if (pit->second.hasActive && pit->second.activeId == id) pit->second.hasActive = false;
        waitingOrder.erase(std::remove(waitingOrder.begin(), waitingOrder.end(), std::make_pair(peerId, id)),
                           waitingOrder.end());
        pit->second.bulk.erase(bit);
        if (pendingCount) pendingCount--;
        if (pit->second.bulk.empty()) rx.erase(pit);
    }

    void tryAcceptBulks() {
        for (auto it = waitingOrder.begin(); it != waitingOrder.end();) {
            auto [peerId, id] = *it;
            auto pit = rx.find(peerId);
            if (pit == rx.end() || !pit->second.bulk.count(id)) {
                it = waitingOrder.erase(it);
                continue;
            }
            RxBulk& b = pit->second.bulk[id];
            auto rit = regs.find(b.msg.type);
            if (rit == regs.end() || !rit->second->receiver) {
                ++it;
                continue;
            }
            if (pit->second.hasActive || reservedBytes + b.msg.size > deps.maxReceiveBytes) {
                ++it;
                continue;
            }
            b.state = RxBulk::Accepted;
            b.lastSeen = now();
            reservedBytes += b.msg.size;
            pit->second.hasActive = true;
            pit->second.activeId = id;
            sendControl(peerId, kAccepted, id);
            it = waitingOrder.erase(it);
        }
    }

    void completeBulk(const std::string& peerId, uint32_t id) {
        auto pit = rx.find(peerId);
        if (pit == rx.end()) return;
        auto bit = pit->second.bulk.find(id);
        if (bit == pit->second.bulk.end()) return;
        auto rit = regs.find(bit->second.msg.type);
        if (rit == regs.end() || !rit->second->receiver) {
            bit->second.state = RxBulk::Buffered;
            return;
        }
        WireMessage msg = bit->second.msg;
        Bytes data = std::move(bit->second.data);
        releaseBulk(peerId, id);
        deliver(*rit->second, msg, data.data(), data.size());
        tryAcceptBulks();
    }

    void handleControlOrChunk(const std::string& peerId, const uint8_t* p, size_t len, uint8_t kind) {
        if (len < kControlHeaderSize || ((kind == kAccepted || kind == kCancelled) && len != kControlHeaderSize) ||
            (kind == kRejected && len > 206)) {
            failPeer(peerId, "invalid action control");
            return;
        }
        uint32_t id = getU32(p + 2);
        if (kind == kAccepted) {
            auto it = tx.find(peerId);
            if (it != tx.end()) {
                auto b = it->second.bulks.find(id);
                if (b != it->second.bulks.end() && b->second.state == BulkOut::Offering && b->second.offerSent) {
                    b->second.state = BulkOut::Streaming;
                    for (auto& kv : it->second.bulks) kv.second.lastSeen = now();
                }
            }
            return;
        }
        if (kind == kRejected) {
            auto it = tx.find(peerId);
            if (it != tx.end()) {
                auto b = it->second.bulks.find(id);
                if (b != it->second.bulks.end()) {
                    std::string reason(reinterpret_cast<const char*>(p + kControlHeaderSize), len - kControlHeaderSize);
                    b->second.group->finishOne(Status::failure(ErrorKind::Rejected, reason));
                    it->second.bulks.erase(b);
                }
            }
            return;
        }
        if (kind == kCancelled) {
            auto pit = rx.find(peerId);
            if (pit != rx.end() && pit->second.bulk.count(id)) {
                WireMessage msg = pit->second.bulk[id].msg;
                releaseBulk(peerId, id);
                auto rit = regs.find(msg.type);
                if (rit != regs.end() && rit->second->onReject)
                    rit->second->onReject(peerId, msg.metadata, "response cancelled by sender");
            }
            tryAcceptBulks();
            return;
        }
        // chunk
        auto pit = rx.find(peerId);
        if (pit == rx.end()) return;
        auto bit = pit->second.bulk.find(id);
        if (bit == pit->second.bulk.end()) return;
        RxBulk& b = bit->second;
        double offsetD = len >= kChunkHeaderSize ? getF64(p + kControlHeaderSize) : NAN;
        const uint8_t* chunk = p + kChunkHeaderSize;
        size_t chunkLen = len > kChunkHeaderSize ? len - kChunkHeaderSize : 0;
        uint64_t total = b.msg.size;
        bool active = b.state == RxBulk::Accepted || b.state == RxBulk::Receiving;
        if (!active || !std::isfinite(offsetD) || offsetD < 0 || std::floor(offsetD) != offsetD || offsetD >= total ||
            std::fmod(offsetD, static_cast<double>(b.chunkSize)) != 0 || chunkLen == 0 ||
            chunkLen != std::min<uint64_t>(b.chunkSize, total - static_cast<uint64_t>(offsetD))) {
            failPeer(peerId, "invalid action chunk");
            return;
        }
        uint64_t offset = static_cast<uint64_t>(offsetD);
        if (b.state == RxBulk::Accepted) {
            b.data.assign(static_cast<size_t>(total), 0);
            b.seen.assign((static_cast<size_t>((total + b.chunkSize - 1) / b.chunkSize) + 7) / 8, 0);
            b.state = RxBulk::Receiving;
        }
        size_t idx = static_cast<size_t>(offset / b.chunkSize);
        if (b.seen[idx >> 3] & (1 << (idx & 7))) {
            failPeer(peerId, "invalid action chunk");
            return;
        }
        b.seen[idx >> 3] |= static_cast<uint8_t>(1 << (idx & 7));
        std::memcpy(b.data.data() + offset, chunk, chunkLen);
        b.received += chunkLen;
        b.lastSeen = now();
        for (auto& wo : waitingOrder) {
            auto wp = rx.find(wo.first);
            if (wp != rx.end()) {
                auto wb = wp->second.bulk.find(wo.second);
                if (wb != wp->second.bulk.end()) wb->second.lastSeen = b.lastSeen;
            }
        }
        if (b.received == total) {
            completeBulk(peerId, id);
        } else {
            auto rit = regs.find(b.msg.type);
            if (rit != regs.end() && rit->second->onProgress)
                rit->second->onProgress(peerId, b.msg.metadata,
                                        static_cast<double>(b.received) / static_cast<double>(total));
        }
    }
};

ActionWire::ActionWire(Deps deps) : impl_(new Impl(std::move(deps))) {}
ActionWire::~ActionWire() = default;

bool ActionWire::validType(const std::string& type) {
    return !type.empty() && type.size() <= 32 && type.find('\0') == std::string::npos;
}

WireRegistration* ActionWire::registerAction(const std::string& type, bool sendToPending, bool receiveWhilePending,
                                             uint64_t maxPayloadBytes) {
    if (!validType(type)) return nullptr;
    auto it = impl_->regs.find(type);
    if (it != impl_->regs.end()) {
        WireRegistration* r = it->second.get();
        if (r->sendToPending != sendToPending || r->receiveWhilePending != receiveWhilePending ||
            r->maxPayloadBytes != maxPayloadBytes)
            return nullptr;
        return r;
    }
    auto reg = std::make_unique<WireRegistration>();
    reg->sendToPending = sendToPending;
    reg->receiveWhilePending = receiveWhilePending;
    reg->maxPayloadBytes = maxPayloadBytes;
    WireRegistration* raw = reg.get();
    impl_->regs[type] = std::move(reg);
    return raw;
}

WireRegistration* ActionWire::find(const std::string& type) {
    auto it = impl_->regs.find(type);
    return it == impl_->regs.end() ? nullptr : it->second.get();
}

void ActionWire::registrationChanged(const std::string& type) {
    auto it = impl_->regs.find(type);
    if (it == impl_->regs.end()) return;
    impl_->flushPreListener(type, *it->second);
    // Buffered bulk transfers can now be delivered; waiting ones accepted.
    std::vector<std::pair<std::string, uint32_t>> ready;
    for (auto& pr : impl_->rx)
        for (auto& br : pr.second.bulk)
            if (br.second.state == Impl::RxBulk::Buffered && br.second.msg.type == type && it->second->receiver)
                ready.emplace_back(pr.first, br.first);
    for (auto& r : ready) impl_->completeBulk(r.first, r.second);
    impl_->tryAcceptBulks();
}

void ActionWire::send(WireSend request) {
    auto group = std::make_shared<Impl::Group>();
    group->req = std::move(request);
    WireSend& req = group->req;

    if (req.cancel.cancelled()) {
        if (req.onComplete) req.onComplete(Status::failure(ErrorKind::Aborted, "operation aborted"));
        return;
    }
    WireRegistration* reg = find(req.type);
    if (!reg) {
        if (req.onComplete) req.onComplete(Status::failure(ErrorKind::Failed, "invalid action type"));
        return;
    }

    std::string metaJson = req.metadata ? req.metadata->dump() : std::string();
    if (metaJson.size() > kMaxActionFrameBytes - kOfferHeaderSize) {
        if (req.onComplete) req.onComplete(Status::failure(ErrorKind::Failed, "action metadata is too large"));
        return;
    }
    uint8_t format = static_cast<uint8_t>(req.data.kind);
    auto source = std::make_shared<Bytes>(req.data.toBytes());
    size_t size = source->size();
    bool isSmall = kInlineHeaderSize + metaJson.size() + size <= kMaxActionFrameBytes;
    uint32_t transferId = isSmall ? 0 : impl_->nextTransferId++;
    size_t headerSize = isSmall ? kInlineHeaderSize : kOfferHeaderSize;

    Bytes frame(headerSize + metaJson.size() + (isSmall ? size : 0), 0);
    frame[0] = kWireVersion;
    frame[1] = static_cast<uint8_t>((isSmall ? kInline : kOffer) | (format << 4));
    std::memcpy(frame.data() + 2, req.type.data(), req.type.size());
    putU16(frame, 34, static_cast<uint16_t>(metaJson.size()));
    if (!isSmall) {
        putU32(frame, 36, transferId);
        putF64(frame, 40, static_cast<double>(size));
    }
    if (!metaJson.empty()) std::memcpy(frame.data() + headerSize, metaJson.data(), metaJson.size());
    if (isSmall && size) std::memcpy(frame.data() + headerSize + metaJson.size(), source->data(), size);

    std::vector<std::string> ids;
    if (req.explicitTargets) {
        for (const auto& id : req.targets)
            if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        if (ids.empty()) {
            if (req.onComplete)
                req.onComplete(Status::failure(ErrorKind::Disconnected, "target peer list must not be empty"));
            return;
        }
    } else {
        ids = impl_->deps.getPeerIds(reg->sendToPending);
    }

    std::vector<std::pair<std::string, WireTransport*>> targets;
    for (const auto& id : ids) {
        WireTransport* t = impl_->deps.resolveTransport(id, reg->sendToPending);
        if (!t || !t->isOpen()) {
            if (req.explicitTargets) {
                if (req.onComplete)
                    req.onComplete(Status::failure(ErrorKind::Disconnected, "no active peer with id " + id));
                return;
            }
            continue;
        }
        targets.emplace_back(id, t);
    }
    if (targets.empty()) {
        if (req.onComplete) req.onComplete(Status::success());
        return;
    }
    group->remaining = targets.size();
    for (auto& [id, t] : targets) {
        auto& pt = impl_->tx[id];
        if (isSmall) {
            pt.inlineQ.push_back({frame, group});
        } else {
            Impl::BulkOut b;
            b.id = transferId;
            b.group = group;
            b.source = source;
            b.lastSeen = impl_->now();
            bool wide = t->maxBulkFrameBytes() >= kMaxBulkFrameBytes;
            b.chunkSize = (wide ? kMaxBulkFrameBytes : kMaxActionFrameBytes) - kChunkHeaderSize;
            b.offerFrame = frame;
            if (wide) b.offerFrame[1] |= kWideBulkFlag;
            b.meta = req.metadata;
            pt.bulks[transferId] = std::move(b);
        }
    }
    for (auto& [id, t] : targets) impl_->pumpPeer(id);
}

void ActionWire::handleData(const std::string& peerId, const uint8_t* p, size_t len) {
    Impl& I = *impl_;
    if (len < 2 || len > kMaxBulkFrameBytes) {
        I.failPeer(peerId, "invalid action frame");
        return;
    }
    if (p[0] != kWireVersion) {
        I.failPeer(peerId, "incompatible action protocol version");
        return;
    }
    uint8_t kind = p[1] & 15;
    uint8_t format = (p[1] >> 4) & 3;
    uint8_t flags = p[1] >> 6;
    if (kind > kCancelled || format > kBinary || flags > (kind == kOffer ? 1 : 0) || (kind > kOffer && format != kText) ||
        (kind != kChunk && len > kMaxActionFrameBytes)) {
        I.failPeer(peerId, "invalid action frame");
        return;
    }
    if (kind >= kChunk) {
        I.handleControlOrChunk(peerId, p, len, kind);
        return;
    }
    size_t headerSize = kind == kInline ? kInlineHeaderSize : kOfferHeaderSize;
    if (len < headerSize) {
        I.failPeer(peerId, "invalid action header");
        return;
    }
    std::string type(reinterpret_cast<const char*>(p + 2), 32);
    type.erase(std::remove(type.begin(), type.end(), '\0'), type.end());
    auto rit = I.regs.find(type);
    WireRegistration* reg = rit == I.regs.end() ? nullptr : rit->second.get();
    if (!I.deps.canReceiveFromPeer(peerId, reg && reg->receiveWhilePending)) return;
    size_t metaLen = getU16(p + 34);
    size_t payloadIndex = headerSize + metaLen;
    double sizeD = kind == kInline ? static_cast<double>(len - std::min(len, payloadIndex)) : getF64(p + 40);
    uint32_t transferId = kind == kOffer ? getU32(p + 36) : 0;
    if (type.empty() || payloadIndex > len || !std::isfinite(sizeD) || sizeD < 0 || std::floor(sizeD) != sizeD ||
        sizeD > 9007199254740991.0 || (kind == kOffer && (sizeD == 0 || payloadIndex != len))) {
        I.failPeer(peerId, "invalid action proposal");
        return;
    }
    WireMessage msg;
    msg.peerId = peerId;
    msg.type = type;
    msg.format = format;
    msg.size = static_cast<uint64_t>(sizeD);
    if (metaLen) {
        Json m;
        if (!Json::parse(std::string_view(reinterpret_cast<const char*>(p + headerSize), metaLen), m)) {
            I.failPeer(peerId, "invalid action metadata");
            return;
        }
        msg.metadata = std::move(m);
    }
    bool bulk = kind == kOffer;
    // resolveAdmission
    if (!reg) {
        if (bulk) I.sendControl(peerId, kRejected, transferId, "unregistered action");
        return;
    }
    if (reg->acceptScope && !reg->acceptScope(peerId, msg.metadata)) {
        if (bulk) I.sendControl(peerId, kRejected, transferId, "unexpected response");
        return;
    }
    if (msg.size > I.payloadLimit(reg)) {
        I.notifyRejected(msg, "payload exceeds receiver size limit", bulk, transferId);
        return;
    }
    if (!bulk) {
        const uint8_t* data = p + payloadIndex;
        if (!reg->receiver && !reg->receiveGate) {
            I.bufferPreListener(msg, data, static_cast<size_t>(msg.size));
            return;
        }
        if (reg->receiveGate && !reg->receiveGate(msg)) {
            I.notifyRejected(msg, "payload rejected by receiver", false, 0);
            return;
        }
        if (!reg->receiver) {
            I.bufferPreListener(msg, data, static_cast<size_t>(msg.size));
            return;
        }
        I.deliver(*reg, msg, data, static_cast<size_t>(msg.size));
        return;
    }
    auto& peerRx = I.rx[peerId];
    if (peerRx.bulk.count(transferId)) {
        I.failPeer(peerId, "duplicate action offer");
        return;
    }
    if (I.pendingCount >= kMaxPendingTransfers || peerRx.bulk.size() >= kMaxPendingPerPeer) {
        I.notifyRejected(msg, "too many pending transfers", true, transferId);
        if (peerRx.bulk.empty()) I.rx.erase(peerId);
        return;
    }
    if (reg->receiveGate && !reg->receiveGate(msg)) {
        I.notifyRejected(msg, "payload rejected by receiver", true, transferId);
        if (peerRx.bulk.empty()) I.rx.erase(peerId);
        return;
    }
    Impl::RxBulk b;
    b.msg = msg;
    b.id = transferId;
    b.chunkSize = (flags == 1 ? kMaxBulkFrameBytes : kMaxActionFrameBytes) - kChunkHeaderSize;
    b.lastSeen = I.now();
    peerRx.bulk[transferId] = std::move(b);
    I.pendingCount++;
    I.waitingOrder.emplace_back(peerId, transferId);
    I.tryAcceptBulks();
}

void ActionWire::clearPeer(const std::string& peerId, const std::string& reason) {
    Impl& I = *impl_;
    I.failOutgoingPeer(peerId, ErrorKind::Disconnected, reason.empty() ? "peer disconnected" : reason);
    I.preListener.erase(peerId);
    auto pit = I.rx.find(peerId);
    if (pit != I.rx.end()) {
        std::vector<uint32_t> ids;
        for (auto& kv : pit->second.bulk) ids.push_back(kv.first);
        for (auto id : ids) I.releaseBulk(peerId, id);
    }
    I.failedPeers.erase(peerId);
    I.tryAcceptBulks();
}

void ActionWire::tick() {
    Impl& I = *impl_;
    uint64_t now = I.now();
    std::vector<std::string> peers;
    for (auto& kv : I.tx) peers.push_back(kv.first);
    for (const auto& id : peers) I.pumpPeer(id);

    // Offer timeouts (sender side).
    for (auto& pr : I.tx) {
        for (auto it = pr.second.bulks.begin(); it != pr.second.bulks.end();) {
            if (it->second.state == Impl::BulkOut::Offering && util::elapsedMs(now, it->second.lastSeen) > kTransferTimeoutMs) {
                it->second.group->finishOne(Status::failure(ErrorKind::Timeout, "action offer timed out"));
                it = pr.second.bulks.erase(it);
            } else {
                ++it;
            }
        }
    }
    // Receive idle timeouts.
    std::vector<std::pair<std::string, uint32_t>> expired;
    for (auto& pr : I.rx)
        for (auto& br : pr.second.bulk)
            if (br.second.state != Impl::RxBulk::Buffered && util::elapsedMs(now, br.second.lastSeen) > kTransferTimeoutMs)
                expired.emplace_back(pr.first, br.first);
    for (auto& e : expired) {
        auto pit = I.rx.find(e.first);
        if (pit == I.rx.end() || !pit->second.bulk.count(e.second)) continue;
        WireMessage msg = pit->second.bulk[e.second].msg;
        I.releaseBulk(e.first, e.second);
        I.notifyRejected(msg, "action transfer timed out", true, e.second);
    }
    if (!expired.empty()) I.tryAcceptBulks();
    // Pre-listener TTL sweep.
    for (auto pit = I.preListener.begin(); pit != I.preListener.end();) {
        for (auto tit = pit->second.begin(); tit != pit->second.end();) {
            while (!tit->second.empty() && util::elapsedMs(now, tit->second.front().at) > kPreListenerTtlMs) tit->second.pop_front();
            tit = tit->second.empty() ? pit->second.erase(tit) : std::next(tit);
        }
        pit = pit->second.empty() ? I.preListener.erase(pit) : std::next(pit);
    }
}

bool ActionWire::hasPendingWork() const { return !impl_->tx.empty(); }

bool ActionWire::inspectHeader(const Bytes& frame, std::string& type) {
    if (frame.size() < kInlineHeaderSize || frame[0] != kWireVersion) return false;
    std::string t(reinterpret_cast<const char*>(frame.data() + 2), 32);
    t.erase(std::remove(t.begin(), t.end(), '\0'), t.end());
    type = t;
    return !t.empty();
}

} // namespace protocol
} // namespace wiistero
