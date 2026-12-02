#include <algorithm>

#include "signaling/relay.hpp"
#include "utils/util.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

namespace {

constexpr uint16_t kKeepAliveSeconds = 60;

void putString(Bytes& b, const std::string& s) {
    b.push_back(static_cast<uint8_t>(s.size() >> 8));
    b.push_back(static_cast<uint8_t>(s.size()));
    b.insert(b.end(), s.begin(), s.end());
}

Bytes packet(uint8_t header, const Bytes& body) {
    Bytes p;
    p.push_back(header);
    size_t len = body.size();
    do {
        uint8_t d = len % 128;
        len /= 128;
        if (len > 0) d |= 0x80;
        p.push_back(d);
    } while (len > 0);
    p.insert(p.end(), body.begin(), body.end());
    return p;
}

class MqttRelay : public Relay {
public:
    MqttRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect) : Relay(url, tls, autoReconnect) {}

protected:
    std::vector<std::string> subprotocols() const override { return {"mqtt"}; }

    void onSocketOpen() override {
        connected_ = false;
        subscribed_ = false;
        rx_.clear();
        // mqtt.js defaults: clean session, protocol level 4 (3.1.1), keepalive 60 s.
        Bytes body;
        putString(body, "MQTT");
        body.push_back(4);
        uint8_t flags = 0x02;
        const ParsedUrl& u = ws().url();
        if (u.hasUserInfo) {
            flags |= 0x80;
            if (!u.password.empty()) flags |= 0x40;
        }
        body.push_back(flags);
        body.push_back(kKeepAliveSeconds >> 8);
        body.push_back(kKeepAliveSeconds & 0xFF);
        putString(body, "mqttjs_" + util::toHex(crypto::randomBytes(4)));
        if (u.hasUserInfo) {
            putString(body, u.username);
            if (!u.password.empty()) putString(body, u.password);
        }
        sendPacket(packet(0x10, body));
        lastRx_ = lastTx_ = util::nowMs();
    }

    void onSocketClosed() override {
        connected_ = false;
        subscribed_ = false;
    }

    void sendSubscription() override {
        if (!connected_ || topics_.empty()) return;
        Bytes body;
        pendingSubId_ = nextId_++;
        if (nextId_ == 0) nextId_ = 1;
        body.push_back(pendingSubId_ >> 8);
        body.push_back(pendingSubId_ & 0xFF);
        for (const auto& t : topics_) {
            putString(body, t);
            body.push_back(0); // QoS 0, like mqtt.js's default
        }
        sendPacket(packet(0x82, body));
        subscribed_ = false;
    }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (isAnnouncement && std::find(topics_.begin(), topics_.end(), topic) != topics_.end())
            announcements_[topic] = payload;
        if (!connected_) return;
        Bytes body;
        putString(body, topic);
        body.insert(body.end(), payload.begin(), payload.end());
        sendPacket(packet(0x30, body));
    }

    void onSubscriptionsChanged() override {
        for (auto it = announcements_.begin(); it != announcements_.end();) {
            if (std::find(topics_.begin(), topics_.end(), it->first) == topics_.end()) it = announcements_.erase(it);
            else ++it;
        }
    }

    void onPoll(uint64_t now) override {
        if (!connected_) return;
        if (util::elapsedMs(now, lastTx_) >= kKeepAliveSeconds * 500u) {
            sendPacket(Bytes{0xC0, 0x00});
        }
        if (util::elapsedMs(now, lastRx_) > kKeepAliveSeconds * 1500u) {
            warn("keepalive timeout");
            ws().close(); // triggers the reconnect path
        }
    }

    void onSocketMessage(const std::string& data, bool) override {
        rx_.insert(rx_.end(), data.begin(), data.end());
        lastRx_ = util::nowMs();
        size_t off = 0;
        while (rx_.size() - off >= 2) {
            size_t pos = off + 1;
            size_t mult = 1, len = 0;
            bool complete = false;
            for (int i = 0; i < 4 && pos < rx_.size(); i++) {
                uint8_t d = rx_[pos++];
                len += (d & 0x7F) * mult;
                mult *= 128;
                if (!(d & 0x80)) {
                    complete = true;
                    break;
                }
            }
            if (!complete) break;
            if (rx_.size() - pos < len) break;
            handlePacket(rx_[off], &rx_[pos], len);
            off = pos + len;
            if (!ws().isOpen()) return;
        }
        rx_.erase(rx_.begin(), rx_.begin() + off);
    }

private:
    void sendPacket(const Bytes& p) {
        ws().sendBinary(p.data(), p.size());
        lastTx_ = util::nowMs();
    }

    void handlePacket(uint8_t header, const uint8_t* p, size_t len) {
        switch (header >> 4) {
        case 2: // CONNACK
            if (len >= 2 && p[1] == 0) {
                connected_ = true;
                if (!topics_.empty()) sendSubscription();
            } else {
                warn("MQTT connection refused (code " + std::to_string(len >= 2 ? p[1] : -1) + ")");
                ws().close();
            }
            break;
        case 9: { // SUBACK
            bool ok = len >= 3;
            for (size_t i = 2; i < len; i++)
                if (p[i] == 0x80) ok = false;
            if (!ok) {
                warn("MQTT subscribe failed");
                break;
            }
            subscribed_ = true;
            bool reconnect = hasSubscribedBefore_;
            hasSubscribedBefore_ = true;
            markReady();
            if (reconnect) {
                auto copy = announcements_;
                for (auto& kv : copy) sendPublish(kv.first, kv.second, true);
            }
            break;
        }
        case 3: { // PUBLISH
            if (len < 2) break;
            size_t tl = (p[0] << 8) | p[1];
            size_t pos = 2;
            if (pos + tl > len) break;
            std::string topic(reinterpret_cast<const char*>(p + pos), tl);
            pos += tl;
            uint8_t qos = (header >> 1) & 3;
            if (qos > 0) {
                if (pos + 2 > len) break;
                uint16_t id = static_cast<uint16_t>((p[pos] << 8) | p[pos + 1]);
                pos += 2;
                if (qos == 1) sendPacket(Bytes{0x40, 0x02, static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id)});
            }
            std::string payload(reinterpret_cast<const char*>(p + pos), len - pos);
            if (handler_ && std::find(topics_.begin(), topics_.end(), topic) != topics_.end()) handler_(topic, payload);
            break;
        }
        default: break; // PINGRESP, PUBACK, UNSUBACK
        }
    }

    bool connected_ = false;
    bool subscribed_ = false;
    bool hasSubscribedBefore_ = false;
    uint16_t nextId_ = 1;
    uint16_t pendingSubId_ = 0;
    Bytes rx_;
    uint64_t lastRx_ = 0, lastTx_ = 0;
};

} // namespace

std::unique_ptr<Relay> makeMqttRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect) {
    return std::make_unique<MqttRelay>(url, tls, autoReconnect);
}

} // namespace signaling
} // namespace wiistero
