#include <algorithm>
#include <set>

#include "signaling/relay.hpp"
#include "utils/util.hpp"
#include "wiistero/json.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

int nostrTopicToKind(const std::string& topic) {
    uint32_t h = 2166136261u;
    for (unsigned char c : topic) h = (h ^ c) * 16777619u; // topics are ASCII (base64url hashes)
    return static_cast<int>(h % 10000u) + 20000;
}

namespace {

constexpr uint64_t kSteadyAnnounceMs = 60000;
constexpr uint64_t kSubscriptionRetryMs = 5333;
constexpr int kSubscribeClockSkewSeconds = 60;

class NostrRelay : public Relay {
public:
    NostrRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect,
               std::shared_ptr<crypto::SchnorrKey> signer)
        : Relay(url, tls, autoReconnect), signer_(std::move(signer)) {}

protected:
    void onSocketOpen() override {
        if (!topics_.empty()) {
            sendSubscription();
            replayAnnouncements();
        }
    }

    void onSocketClosed() override { subId_.clear(); }

    void sendSubscription() override {
        if (topics_.empty() || !socketOpen()) return;
        if (subId_.empty()) subId_ = util::genId(64);
        std::set<int> kinds;
        Json topics = Json::array();
        for (const auto& t : topics_) {
            kinds.insert(nostrTopicToKind(t));
            topics.push(Json(t));
        }
        Json kindArr = Json::array();
        for (int k : kinds) kindArr.push(Json(k));
        Json filter = Json::object();
        filter.set("kinds", kindArr);
        filter.set("since", static_cast<int64_t>(std::max<int64_t>(0, util::unixSeconds() - kSubscribeClockSkewSeconds)));
        filter.set("#x", topics);
        Json req = Json::array();
        req.push(Json("REQ"));
        req.push(Json(subId_));
        req.push(filter);
        ws().sendText(req.dump());
        subscribedAt_ = util::nowMs();
        retryAt_ = 0;
        markReady();
    }

    void onSubscriptionsChanged() override {
        // Drop announcements for topics we no longer subscribe to.
        for (auto it = announcements_.begin(); it != announcements_.end();) {
            if (std::find(topics_.begin(), topics_.end(), it->first) == topics_.end()) it = announcements_.erase(it);
            else ++it;
        }
    }

    void onPoll(uint64_t now) override {
        if (retryAt_ && now >= retryAt_ && socketOpen()) {
            retryAt_ = 0;
            sendSubscription();
        }
    }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (isAnnouncement && std::find(topics_.begin(), topics_.end(), topic) != topics_.end())
            announcements_[topic] = payload;
        if (!socketOpen() || util::nowMs() < cooldownUntil_) return;
        std::string content = payload;
        if (isAnnouncement) {
            Json j;
            if (Json::parse(payload, j) && j.isObject()) {
                j.set("nonce", util::genId(8));
                content = j.dump();
            }
        }
        ws().sendText(buildEvent(topic, content));
    }

    void onSocketMessage(const std::string& data, bool) override {
        Json msg;
        if (!Json::parse(data, msg) || !msg.isArray()) return;
        const std::string type = msg.at(0).asString();
        if (type == "EVENT") {
            if (msg.at(1).asString() != subId_) return;
            const Json& ev = msg.at(2);
            if (!ev.isObject() || !ev.get("content").isString()) return;
            for (const auto& tag : ev.get("tags").items()) {
                if (tag.isArray() && tag.at(0).asString() == "x" && tag.at(1).isString()) {
                    const std::string& topic = tag.at(1).asString();
                    if (handler_ && std::find(topics_.begin(), topics_.end(), topic) != topics_.end())
                        handler_(topic, ev.get("content").asString());
                    break;
                }
            }
            return;
        }
        std::string reason;
        if (type == "CLOSED") {
            if (msg.at(1).asString() != subId_) return;
            reason = msg.at(2).asString();
        } else if (type == "OK") {
            reason = msg.at(3).asString();
        } else if (type == "NOTICE") {
            warn("NOTICE " + msg.at(1).asString());
            return;
        } else if (type == "EOSE") {
            if (msg.at(1).asString() == subId_ && util::nowMs() - subscribedAt_ >= 1000) replayAnnouncements();
            return;
        } else {
            return;
        }
        bool rejected = (type == "OK" && !msg.at(2).asBool(true)) || type == "CLOSED";
        if (!rejected) return;
        bool terminal = reason.rfind("blocked:", 0) == 0 || reason.rfind("restricted:", 0) == 0 ||
                        reason.rfind("auth-required:", 0) == 0 || reason.rfind("pow:", 0) == 0;
        if (terminal) {
            retire(reason);
            return;
        }
        if (reason.rfind("rate-limited:", 0) == 0) {
            cooldownMs_ = std::min<uint64_t>(std::max<uint64_t>(kSteadyAnnounceMs, cooldownMs_ * 2), 900000);
            cooldownUntil_ = util::nowMs() + cooldownMs_;
            if (type == "CLOSED") scheduleSubRetry(cooldownMs_);
            return;
        }
        if (type == "CLOSED") scheduleSubRetry(kSubscriptionRetryMs);
        if (reason.rfind("duplicate:", 0) != 0) warn(reason);
    }

private:
    void scheduleSubRetry(uint64_t delay) { retryAt_ = util::nowMs() + std::max<uint64_t>(delay, kSubscriptionRetryMs); }

    void replayAnnouncements() {
        auto copy = announcements_;
        for (auto& kv : copy) sendPublish(kv.first, kv.second, true);
    }

    std::string buildEvent(const std::string& topic, const std::string& content) {
        int64_t created = util::unixSeconds();
        int kind = nostrTopicToKind(topic);
        std::string pubkey = util::toHex(signer_->pub);
        Json tags = Json::array();
        Json tag = Json::array();
        tag.push(Json("x"));
        tag.push(Json(topic));
        tags.push(tag);
        Json pre = Json::array();
        pre.push(Json(0));
        pre.push(Json(pubkey));
        pre.push(Json(created));
        pre.push(Json(kind));
        pre.push(tags);
        pre.push(Json(content));
        Bytes id = crypto::sha256(pre.dump());
        Bytes sig = crypto::schnorrSign(*signer_, id);
        Json ev = Json::object();
        ev.set("kind", kind);
        ev.set("tags", tags);
        ev.set("created_at", created);
        ev.set("content", content);
        ev.set("pubkey", pubkey);
        ev.set("id", util::toHex(id));
        ev.set("sig", util::toHex(sig));
        Json out = Json::array();
        out.push(Json("EVENT"));
        out.push(ev);
        return out.dump();
    }

    std::shared_ptr<crypto::SchnorrKey> signer_;
    std::string subId_;
    uint64_t subscribedAt_ = 0;
    uint64_t retryAt_ = 0;
    uint64_t cooldownUntil_ = 0;
    uint64_t cooldownMs_ = 0;
};

} // namespace

std::unique_ptr<Relay> makeNostrRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect,
                                      std::shared_ptr<crypto::SchnorrKey> signer) {
    return std::make_unique<NostrRelay>(url, tls, autoReconnect, std::move(signer));
}

} // namespace signaling
} // namespace wiistero
