#include "signaling/relay.hpp"

#include "utils/util.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

Relay::Relay(std::string url, TlsConfig tls, bool autoReconnect)
    : url_(std::move(url)), tls_(std::move(tls)), autoReconnect_(autoReconnect) {}

Relay::~Relay() = default;

void Relay::setState(RelayState s) {
    if (onState) onState(s);
}

void Relay::warn(const std::string& message) {
    if (warnOnFailure_) WLOG_WARN("relay %s: %s", url_.c_str(), message.c_str());
}

void Relay::start() {
    if (started_) return;
    started_ = true;
    retired_ = false;
    if (useWebSocket()) openSocket();
    else startTransport();
}

void Relay::stop() {
    started_ = false;
    ready_ = false;
    retryAt_ = 0;
    if (ws_) {
        ws_->onClose = nullptr;
        ws_->close();
        ws_.reset();
    }
    if (!useWebSocket()) stopTransport();
}

void Relay::retire(const std::string& reason) {
    warn("retiring relay: " + reason);
    retired_ = true;
    stop();
    setState(RelayState::Failed);
}

void Relay::openSocket() {
    ws_ = std::make_unique<WsClient>(url_, tls_, subprotocols());
    ws_->onOpen = [this] {
        everOpened_ = true;
        retryMs_ = 3333;
        setState(RelayState::Connected);
        onSocketOpen();
    };
    ws_->onMessage = [this](const std::string& d, bool bin) { onSocketMessage(d, bin); };
    ws_->onClose = [this](const std::string& why) {
        bool wasReady = ready_;
        ready_ = false;
        if (!everOpened_) initialFailure_ = true;
        if (!why.empty() && why != "closed") warn(why);
        onSocketClosed();
        setState(everOpened_ ? RelayState::Disconnected : RelayState::Failed);
        reconnecting_ = wasReady || everOpened_;
        if (autoReconnect_ && started_ && !retired_) {
            retryAt_ = util::nowMs() + retryMs_;
            retryMs_ = std::min<uint32_t>(retryMs_ * 2, 60000);
        }
    };
    setState(RelayState::Connecting);
    ws_->connect();
    if (ws_->state() == WsClient::State::Failed) {
        // invalid URL
        initialFailure_ = true;
        warn(ws_->error());
        setState(RelayState::Failed);
        started_ = false;
    }
}

void Relay::poll(uint64_t now) {
    if (!started_ || retired_) return;
    if (retryAt_ && now >= retryAt_) {
        retryAt_ = 0;
        openSocket();
    }
    if (ws_) ws_->poll();
    onPoll(now);
}

void Relay::subscribe(const std::vector<std::string>& topics, MessageHandler handler) {
    topics_ = topics;
    handler_ = std::move(handler);
    onSubscriptionsChanged();
    if (socketOpen()) sendSubscription();
}

void Relay::publish(const std::string& topic, const std::string& payload, bool isAnnouncement) {
    if (retired_) return;
    sendPublish(topic, payload, isAnnouncement);
}

void Relay::markReady() {
    if (ready_) return;
    ready_ = true;
    bool re = reconnecting_;
    reconnecting_ = false;
    if (onReady) onReady(re);
}

void Relay::markNotReady() { ready_ = false; }

void Relay::markOpened() {
    everOpened_ = true;
    retryMs_ = 3333;
}

void Relay::markInitialFailure() {
    if (!everOpened_) initialFailure_ = true;
}

} // namespace signaling
} // namespace wiistero
