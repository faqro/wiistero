#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "crypto/crypto.hpp"
#include "signaling/ws_client.hpp"
#include "wiistero/config.hpp"
#include "wiistero/types.hpp"

namespace wiistero {
namespace signaling {

/// One signaling relay/broker connection (Nostr relay or MQTT broker). Single-threaded: poll() drives it.
class Relay {
public:
    using MessageHandler = std::function<void(const std::string& topic, const std::string& payload)>;

    Relay(std::string url, TlsConfig tls, bool autoReconnect);
    virtual ~Relay();

    const std::string& url() const { return url_; }

    void start();
    void stop();
    void poll(uint64_t nowMs);

    /// Subscribes to `topics` (replaces earlier subscriptions of this relay).
    void subscribe(const std::vector<std::string>& topics, MessageHandler handler);
    /// Publishes a signaling message. Announcements are replayed after reconnects.
    void publish(const std::string& topic, const std::string& payload, bool isAnnouncement);

    /// True once connected and the subscription request has been issued.
    bool ready() const { return ready_; }
    /// True once the first connection attempt failed before ever opening.
    bool initialFailure() const { return initialFailure_; }
    bool everOpened() const { return everOpened_; }
    bool retired() const { return retired_; }

    std::function<void(RelayState)> onState;
    /// Fired each time the relay becomes ready (first connection and after reconnects).
    std::function<void(bool reconnect)> onReady;

protected:
    virtual std::vector<std::string> subprotocols() const { return {}; }
    virtual void onSocketOpen() = 0;
    virtual void onSocketMessage(const std::string& data, bool binary) = 0;
    virtual void onSocketClosed() {}
    virtual void onPoll(uint64_t nowMs) {}
    virtual void sendSubscription() = 0;
    virtual void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) = 0;
    virtual void onSubscriptionsChanged() {}

    void markReady();
    void markNotReady();
    void retire(const std::string& reason);
    void warn(const std::string& message);

    WsClient& ws() { return *ws_; }
    bool socketOpen() const { return ws_ && ws_->isOpen(); }
    void setState(RelayState s);

    std::string url_;
    TlsConfig tls_;
    bool autoReconnect_;
    std::vector<std::string> topics_;
    MessageHandler handler_;
    std::map<std::string, std::string> announcements_; ///< last announcement payload per topic
    bool warnOnFailure_ = true;

private:
    void openSocket();
    std::unique_ptr<WsClient> ws_;
    bool started_ = false;
    bool ready_ = false;
    bool everOpened_ = false;
    bool initialFailure_ = false;
    bool retired_ = false;
    uint64_t retryAt_ = 0;
    uint32_t retryMs_ = 3333;
    bool reconnecting_ = false;

    friend class RelayAccess;

public:
    void setWarnOnFailure(bool v) { warnOnFailure_ = v; }
};

std::unique_ptr<Relay> makeNostrRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect,
                                      std::shared_ptr<crypto::SchnorrKey> signer);
std::unique_ptr<Relay> makeMqttRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect);
std::unique_ptr<Relay> makeWsRelay(const std::string& url, const TlsConfig& tls, bool autoReconnect);

/// Nostr: kind = 20000 + FNV-1a(topic) % 10000 (Trystero's topicToKind).
int nostrTopicToKind(const std::string& topic);

} // namespace signaling
} // namespace wiistero
