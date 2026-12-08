#include <algorithm>
#include <cctype>
#include <map>

#include "signaling/relay.hpp"
#include "utils/util.hpp"
#include "wiistero/json.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

namespace {

// Trystero's "@trystero-p2p/supabase" strategy: Supabase Realtime *broadcast* messages. Realtime speaks Phoenix channels over a
// WebSocket; this client uses the JSON serializer "1.0.0" (objects with topic/event/payload/ref), which every Realtime server
// accepts next to the array-based "2.0.0" that supabase-js prefers, and broadcasts reach both kinds of clients.
//
//   url: wss://<project>.supabase.co/realtime/v1/websocket?apikey=<anon key>&vsn=1.0.0
//   -> {"topic":"realtime:room:<topic>:messages","event":"phx_join","payload":{"config":{"broadcast":{"ack":false,"self":false},...},"access_token":<key>},"ref":..,"join_ref":..}
//   <- {"event":"phx_reply","payload":{"status":"ok",...},"ref":..}
//   -> {"topic":..,"event":"broadcast","payload":{"type":"broadcast","event":"join"|"sdp","payload":<message>},"ref":..,"join_ref":..}
//   <- {"topic":..,"event":"broadcast","payload":{"type":"broadcast","event":"join"|"sdp","payload":<message>}}
//   -> {"topic":"phoenix","event":"heartbeat","payload":{},"ref":..}   every 25 s
//
// One channel per Trystero topic: the room topic carries "join" (announcement) events and each peer's own topic carries "sdp"
// (offer/answer/candidate) events. Announcements travel as JSON objects, signals as the JSON strings Wiistero produces.
constexpr uint64_t kHeartbeatMs = 25000;
constexpr uint64_t kJoinTimeoutMs = 10000;
constexpr uint64_t kIdleChannelMs = 30000;

struct Channel {
    std::string joinRef;
    bool wanted = false;  ///< a subscribed topic (kept joined)
    bool joined = false;
    bool joining = false;
    uint64_t joinSentAt = 0;
    uint64_t lastPublishedAt = 0;
    std::vector<std::string> pending; ///< serialized frames waiting for the join to complete
};

class SupabaseRelay : public Relay {
public:
    SupabaseRelay(const std::string& projectUrl, const std::string& key, const TlsConfig& tls, bool autoReconnect)
        : Relay(buildUrl(projectUrl, key), tls, autoReconnect), key_(key) {}

protected:
    void onSocketOpen() override {
        nextRef_ = 1;
        channels_.clear();
        lastHeartbeatAt_ = util::nowMs();
        heartbeatRef_.clear();
        if (!topics_.empty()) sendSubscription();
    }

    void onSocketClosed() override {
        for (auto& kv : channels_) {
            kv.second.joined = false;
            kv.second.joining = false;
        }
        heartbeatRef_.clear();
    }

    void sendSubscription() override {
        if (topics_.empty() || !socketOpen()) return;
        for (const auto& t : topics_) {
            Channel& c = channels_[t];
            c.wanted = true;
            if (!c.joined && !c.joining) join(t, c);
        }
        checkReady();
    }

    void onSubscriptionsChanged() override {
        for (auto it = announcements_.begin(); it != announcements_.end();) {
            if (std::find(topics_.begin(), topics_.end(), it->first) == topics_.end()) it = announcements_.erase(it);
            else ++it;
        }
        for (auto& kv : channels_) kv.second.wanted = std::find(topics_.begin(), topics_.end(), kv.first) != topics_.end();
    }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (isAnnouncement && std::find(topics_.begin(), topics_.end(), topic) != topics_.end()) announcements_[topic] = payload;
        if (!socketOpen()) return;
        Channel& c = channels_[topic];
        c.lastPublishedAt = util::nowMs();
        std::string frame = broadcastFrame(topic, c, isAnnouncement, payload);
        if (c.joined) ws().sendText(frame);
        else {
            // Announcements are replayed once the channel is joined; only signals need to wait in the queue.
            if (!isAnnouncement && c.pending.size() < 32) c.pending.push_back(std::move(frame));
            if (!c.joining) join(topic, c);
        }
    }

    void onSocketMessage(const std::string& data, bool) override {
        Json msg;
        if (!Json::parse(data, msg) || !msg.isObject()) return;
        const std::string event = msg.get("event").asString("");
        const std::string chanTopic = msg.get("topic").asString("");
        if (event == "phx_reply") {
            const std::string ref = msg.get("ref").asString("");
            const Json& payload = msg.get("payload");
            if (chanTopic == "phoenix") {
                if (ref == heartbeatRef_) heartbeatRef_.clear();
                return;
            }
            std::string topic = toTopic(chanTopic);
            auto it = channels_.find(topic);
            if (it == channels_.end() || ref != it->second.joinRef) return;
            Channel& c = it->second;
            if (payload.get("status").asString("") != "ok") {
                std::string reason = payload.get("response").get("reason").asString("");
                c.joining = false;
                // A refused join (bad key, channel limit) will not get better by retrying right away; retired from onPoll, because
                // retiring closes the socket that is delivering this message.
                if (c.wanted && refused_.empty()) refused_ = "Supabase refused the channel: " + (reason.empty() ? payload.dump() : reason);
                return;
            }
            c.joining = false;
            c.joined = true;
            std::vector<std::string> pending = std::move(c.pending);
            c.pending.clear();
            for (auto& f : pending) ws().sendText(f);
            auto ann = announcements_.find(topic);
            if (ann != announcements_.end()) ws().sendText(broadcastFrame(topic, c, true, ann->second));
            checkReady();
        } else if (event == "broadcast") {
            const std::string topic = toTopic(chanTopic);
            auto it = channels_.find(topic);
            if (it == channels_.end() || !it->second.joined) return;
            const Json& inner = msg.get("payload");
            const Json& body = inner.get("payload");
            if (!handler_ || std::find(topics_.begin(), topics_.end(), topic) == topics_.end()) return;
            if (body.isString()) handler_(topic, body.asString());
            else if (body.isObject()) handler_(topic, body.dump());
        } else if (event == "phx_error" || event == "phx_close") {
            // The server dropped the channel: reconnect, which re-joins everything.
            if (chanTopic != "phoenix") warn("channel " + chanTopic + " " + event);
            ws().close();
        } else if (event == "system" && msg.get("payload").get("status").asString("") == "error") {
            warn("system message: " + msg.get("payload").dump());
        }
    }

    void onPoll(uint64_t now) override {
        if (!refused_.empty()) {
            std::string why = std::move(refused_);
            refused_.clear();
            retire(why);
            return;
        }
        if (!socketOpen()) return;
        if (now - lastHeartbeatAt_ >= kHeartbeatMs) {
            if (!heartbeatRef_.empty()) {
                warn("heartbeat not answered; reconnecting");
                heartbeatRef_.clear();
                ws().close();
                return;
            }
            lastHeartbeatAt_ = now;
            heartbeatRef_ = nextRef();
            Json hb = Json::object();
            hb.set("topic", Json("phoenix"));
            hb.set("event", Json("heartbeat"));
            hb.set("payload", Json::object());
            hb.set("ref", Json(heartbeatRef_));
            ws().sendText(hb.dump());
        }
        for (auto it = channels_.begin(); it != channels_.end();) {
            Channel& c = it->second;
            if (c.joining && now - c.joinSentAt > kJoinTimeoutMs) {
                warn("joining " + it->first + " timed out; reconnecting");
                ws().close();
                return;
            }
            // Channels opened only to publish (a peer's own topic) are left again after a while.
            if (!c.wanted && c.joined && c.lastPublishedAt && now - c.lastPublishedAt > kIdleChannelMs) {
                leave(it->first, c);
                it = channels_.erase(it);
            } else {
                ++it;
            }
        }
    }

private:
    static std::string buildUrl(const std::string& projectUrl, const std::string& key) {
        std::string base = projectUrl;
        if (base.compare(0, 8, "https://") == 0) base = "wss://" + base.substr(8);
        else if (base.compare(0, 7, "http://") == 0) base = "ws://" + base.substr(7);
        while (!base.empty() && base.back() == '/') base.pop_back();
        return base + "/realtime/v1/websocket?apikey=" + urlEncode(key) + "&vsn=1.0.0";
    }

    static std::string urlEncode(const std::string& s) {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        for (unsigned char c : s) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out.push_back(static_cast<char>(c));
            else {
                out.push_back('%');
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 15]);
            }
        }
        return out;
    }

    static std::string channelName(const std::string& topic) { return "realtime:room:" + topic + ":messages"; }
    static std::string toTopic(const std::string& chanTopic) {
        static const std::string prefix = "realtime:room:", suffix = ":messages";
        if (chanTopic.size() <= prefix.size() + suffix.size() || chanTopic.compare(0, prefix.size(), prefix) != 0 ||
            chanTopic.compare(chanTopic.size() - suffix.size(), suffix.size(), suffix) != 0)
            return {};
        return chanTopic.substr(prefix.size(), chanTopic.size() - prefix.size() - suffix.size());
    }

    std::string nextRef() { return std::to_string(nextRef_++); }

    void join(const std::string& topic, Channel& c) {
        c.joinRef = nextRef();
        c.joining = true;
        c.joined = false;
        c.joinSentAt = util::nowMs();
        Json broadcast = Json::object();
        broadcast.set("ack", Json(false));
        broadcast.set("self", Json(false));
        Json presence = Json::object();
        presence.set("key", Json(""));
        presence.set("enabled", Json(false));
        Json config = Json::object();
        config.set("broadcast", broadcast);
        config.set("presence", presence);
        config.set("postgres_changes", Json::array());
        config.set("private", Json(false));
        Json payload = Json::object();
        payload.set("config", config);
        payload.set("access_token", Json(key_));
        Json frame = Json::object();
        frame.set("topic", Json(channelName(topic)));
        frame.set("event", Json("phx_join"));
        frame.set("payload", payload);
        frame.set("ref", Json(c.joinRef));
        frame.set("join_ref", Json(c.joinRef));
        ws().sendText(frame.dump());
    }

    void leave(const std::string& topic, Channel& c) {
        Json frame = Json::object();
        frame.set("topic", Json(channelName(topic)));
        frame.set("event", Json("phx_leave"));
        frame.set("payload", Json::object());
        frame.set("ref", Json(nextRef()));
        frame.set("join_ref", Json(c.joinRef));
        ws().sendText(frame.dump());
    }

    std::string broadcastFrame(const std::string& topic, const Channel& c, bool isAnnouncement, const std::string& payload) {
        Json body;
        if (isAnnouncement) {
            // Announcements are JSON objects on the wire (Trystero parses its own message before sending).
            if (!Json::parse(payload, body) || !body.isObject()) body = Json(payload);
        } else {
            body = Json(payload);
        }
        Json inner = Json::object();
        inner.set("type", Json("broadcast"));
        inner.set("event", Json(isAnnouncement ? "join" : "sdp"));
        inner.set("payload", body);
        Json frame = Json::object();
        frame.set("topic", Json(channelName(topic)));
        frame.set("event", Json("broadcast"));
        frame.set("payload", inner);
        frame.set("ref", Json(nextRef()));
        frame.set("join_ref", Json(c.joinRef));
        return frame.dump();
    }

    void checkReady() {
        if (topics_.empty()) return;
        for (const auto& t : topics_) {
            auto it = channels_.find(t);
            if (it == channels_.end() || !it->second.joined) return;
        }
        markReady();
    }

    std::string key_;
    uint64_t nextRef_ = 1;
    uint64_t lastHeartbeatAt_ = 0;
    std::string heartbeatRef_;
    std::string refused_;
    std::map<std::string, Channel> channels_;
};

} // namespace

std::unique_ptr<Relay> makeSupabaseRelay(const std::string& projectUrl, const std::string& key, const TlsConfig& tls,
                                         bool autoReconnect) {
    return std::make_unique<SupabaseRelay>(projectUrl, key, tls, autoReconnect);
}

} // namespace signaling
} // namespace wiistero
