#include <algorithm>

#include "signaling/relay.hpp"
#include "wiistero/json.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

namespace {

// Trystero's "@trystero-p2p/ws-relay" strategy: JSON messages over a WebSocket. The server fans a published message out to every
// socket subscribed to the topic (including the publisher), and has no acknowledgements, so a relay is ready as soon as the
// subscriptions have been sent.
class WsRelayRelay : public Relay {
public:
    WsRelayRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect) : Relay(url, tls, autoReconnect) {}

protected:
    void onSocketOpen() override {
        if (topics_.empty()) return;
        sendSubscription();
        // Like Trystero: subscribe first, then replay the last announcement of every subscribed topic.
        auto copy = announcements_;
        for (auto& kv : copy) sendPublish(kv.first, kv.second, true);
    }

    void sendSubscription() override {
        if (topics_.empty() || !socketOpen()) return;
        for (const auto& t : topics_) ws().sendText(message("subscribe", t, nullptr));
        markReady();
    }

    void onSubscriptionsChanged() override {
        for (auto it = announcements_.begin(); it != announcements_.end();) {
            if (std::find(topics_.begin(), topics_.end(), it->first) == topics_.end()) it = announcements_.erase(it);
            else ++it;
        }
    }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (isAnnouncement && std::find(topics_.begin(), topics_.end(), topic) != topics_.end())
            announcements_[topic] = payload;
        if (!socketOpen()) return;
        Json p(payload);
        ws().sendText(message("publish", topic, &p));
    }

    void onSocketMessage(const std::string& data, bool) override {
        Json msg;
        if (!Json::parse(data, msg) || !msg.isObject()) return;
        const Json& topic = msg.get("topic");
        const Json& payload = msg.get("payload");
        if (!topic.isString() || !payload.isString()) return; // Wiistero only exchanges string payloads
        if (handler_ && std::find(topics_.begin(), topics_.end(), topic.asString()) != topics_.end())
            handler_(topic.asString(), payload.asString());
    }

private:
    static std::string message(const char* type, const std::string& topic, const Json* payload) {
        Json j = Json::object();
        j.set("type", Json(type));
        j.set("topic", Json(topic));
        if (payload) j.set("payload", *payload);
        return j.dump();
    }
};

} // namespace

std::unique_ptr<Relay> makeWsRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect) {
    return std::make_unique<WsRelayRelay>(url, tls, autoReconnect);
}

} // namespace signaling
} // namespace wiistero
