#include <algorithm>
#include <map>

#include "protocol/trystero.hpp"
#include "signaling/relay.hpp"
#include "utils/util.hpp"
#include "wiistero/json.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

namespace {

// Trystero's "@trystero-p2p/torrent" strategy: WebTorrent tracker announces over a WebSocket. There is no topic pub/sub:
// a peer announces itself on the room's info hash together with a ready-made SDP offer, the tracker hands the offer to other
// peers of the swarm, and an answer travels back through the tracker addressed to the offering peer.
//
//   -> {"action":"announce","info_hash":<20 chars>,"peer_id":<own id>,"numwant":3,"offers":[{"offer_id":..,"offer":{"type":"offer","sdp":..}}]}
//   -> {"action":"announce","info_hash":..,"peer_id":..,"answer":{"type":"answer","sdp":..},"offer_id":..,"to_peer_id":..}
//   <- {"action":"announce","info_hash":..,"offer_id":..,"peer_id":<offering peer>,"offer":{..}}        (an offer for us)
//   <- {"action":"announce","info_hash":..,"offer_id":..,"peer_id":<answering peer>,"answer":{..}}      (an answer to our offer)
//   <- {"action":"announce","interval":<seconds>,...}  or {"failure reason":..} / {"warning message":..}
//
// The room core drives it like every other relay: subscribe({selfTopic, rootTopic}) (the last topic is the room topic, whose hash
// is the info hash), a periodic announce through publish(rootTopic, .., true) and answers through publish(.., false). The offers
// come from Relay::offerSource, and incoming offers/answers are handed to the room as the same JSON messages the topic strategies
// carry ({"peerId","offerId","offer"|"answer"}), so the signaling state machine is shared with them.
constexpr uint64_t kDefaultAnnounceMs = 10000;
constexpr uint64_t kMaxAnnounceMs = 120000;
constexpr uint64_t kDedupeWindowMs = 4000;
constexpr int kRequestedPeers = 3;
constexpr size_t kInfoHashChars = 20;
constexpr size_t kMaxRemembered = 256;

class TorrentRelay : public Relay {
public:
    TorrentRelay(const std::string& url, std::string selfPeerId, const TlsConfig& tls, bool autoReconnect)
        : Relay(url, tls, autoReconnect), selfId_(std::move(selfPeerId)), alive_(std::make_shared<bool>(true)) {}
    ~TorrentRelay() override { *alive_ = false; }

    uint64_t announceIntervalMs() const override { return announceMs_; }
    bool reannounceOnDisconnect() const override { return false; }
    bool advertisesOffers() const override { return true; }

protected:
    void onSocketOpen() override {
        if (!topics_.empty()) sendSubscription();
    }

    void sendSubscription() override {
        if (topics_.empty() || !socketOpen()) return;
        infoHash_ = protocol::hashTopic(topics_.back()).substr(0, kInfoHashChars);
        markReady();
    }

    void onSubscriptionsChanged() override { infoHash_.clear(); }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (!socketOpen() || infoHash_.empty()) return;
        if (isAnnouncement) {
            announce();
            return;
        }
        // An answer (candidates are never sent: offers are advertised complete).
        Json msg;
        if (!Json::parse(payload, msg) || !msg.isObject() || !msg.get("answer").isString() || !msg.get("offerId").isString()) return;
        auto it = origins_.find(msg.get("offerId").asString());
        if (it == origins_.end()) return;
        Json answer = Json::object();
        answer.set("type", Json("answer"));
        answer.set("sdp", msg.get("answer"));
        Json out = base();
        out.set("answer", answer);
        out.set("offer_id", msg.get("offerId"));
        out.set("to_peer_id", Json(it->second));
        ws().sendText(out.dump());
    }

    void onSocketMessage(const std::string& data, bool) override {
        Json msg;
        if (!Json::parse(data, msg) || !msg.isObject()) return;
        if (msg.get("failure reason").isString()) {
            warn("tracker failure - " + msg.get("failure reason").asString());
            return;
        }
        if (msg.get("warning message").isString()) warn("tracker warning - " + msg.get("warning message").asString());
        if (msg.get("info_hash").asString("") != infoHash_) return;
        if (msg.get("interval").isNumber()) {
            uint64_t ms = static_cast<uint64_t>(std::max<int64_t>(0, msg.get("interval").asInt(0))) * 1000;
            announceMs_ = std::min(std::max(ms, kDefaultAnnounceMs), kMaxAnnounceMs);
        }
        const Json& peer = msg.get("peer_id");
        const Json& offerId = msg.get("offer_id");
        if (!peer.isString() || !offerId.isString() || peer.asString() == selfId_) return;
        const std::string toPeer = msg.get("to_peer_id").asString("");
        if (!toPeer.empty() && toPeer != selfId_) return;

        const char* kind = msg.get("offer").isObject() ? "offer" : msg.get("answer").isObject() ? "answer" : nullptr;
        if (!kind) return;
        const Json& sdp = msg.get(kind).get("sdp");
        if (!sdp.isString()) return;

        // The tracker repeats offers on every announce of their sender: pass each one on only once per window.
        uint64_t now = util::nowMs();
        std::string key = std::string(kind) + ":" + offerId.asString() + ":" + peer.asString();
        for (auto it = handled_.begin(); it != handled_.end();)
            it = now - it->second > kDedupeWindowMs * 6 ? handled_.erase(it) : std::next(it);
        auto seen = handled_.find(key);
        if (seen != handled_.end() && now - seen->second < kDedupeWindowMs) return;
        if (handled_.size() >= kMaxRemembered) handled_.clear();
        handled_[key] = now;

        if (std::string(kind) == "offer") {
            if (origins_.size() >= kMaxRemembered) origins_.clear();
            origins_[offerId.asString()] = peer.asString();
        }
        Json out = Json::object();
        out.set("peerId", peer);
        out.set("offerId", offerId);
        out.set(kind, sdp);
        if (handler_ && !topics_.empty()) handler_(topics_.back(), out.dump());
    }

private:
    Json base() const {
        Json j = Json::object();
        j.set("action", Json("announce"));
        j.set("info_hash", Json(infoHash_));
        j.set("peer_id", Json(selfId_));
        return j;
    }

    void announce() {
        if (!offerSource) return;
        std::weak_ptr<bool> alive = alive_;
        offerSource([this, alive](std::vector<PooledOffer> offers) {
            auto token = alive.lock();
            if (!token || !*token || !socketOpen() || infoHash_.empty()) return;
            Json list = Json::array();
            for (auto& o : offers) {
                Json offer = Json::object();
                offer.set("type", Json("offer"));
                offer.set("sdp", Json(o.sdp));
                Json entry = Json::object();
                entry.set("offer_id", Json(o.offerId));
                entry.set("offer", offer);
                list.push(entry);
            }
            Json out = base();
            out.set("numwant", Json(kRequestedPeers));
            out.set("offers", list);
            ws().sendText(out.dump());
        });
    }

    std::string selfId_;
    std::shared_ptr<bool> alive_;
    std::string infoHash_;
    uint64_t announceMs_ = kDefaultAnnounceMs;
    std::map<std::string, uint64_t> handled_;
    std::map<std::string, std::string> origins_; ///< offer ID -> peer that sent the offer (where its answer goes)
};

} // namespace

std::unique_ptr<Relay> makeTorrentRelay(const std::string& url, const std::string& selfPeerId, const TlsConfig& tls,
                                        bool autoReconnect) {
    return std::make_unique<TorrentRelay>(url, selfPeerId, tls, autoReconnect);
}

} // namespace signaling
} // namespace wiistero
