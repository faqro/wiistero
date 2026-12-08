#include <algorithm>
#include "signaling/relay.hpp"
#include "wiistero/log.hpp"
#include "wiistero/transports/custom.hpp"

namespace wiistero {
namespace signaling {

namespace {

// Adapter between the room core's relay interface and an application-supplied TopicTransport (SignalingStrategy::Custom).
// The transport is not a WebSocket: it is driven from poll() and reports readiness through TopicTransport::ready().
class CustomRelay : public Relay {
public:
    CustomRelay(const std::string& url, std::unique_ptr<TopicTransport> transport)
        : Relay(url, TlsConfig{}, false), transport_(std::move(transport)) {}

    ~CustomRelay() override {
        if (transport_) transport_->close();
    }

protected:
    bool useWebSocket() const override { return false; }

    void startTransport() override {
        if (!transport_) {
            markInitialFailure();
            setState(RelayState::Failed);
            return;
        }
        setState(RelayState::Connecting);
        subscribed_ = false;
        if (!topics_.empty()) sendSubscription();
    }

    void stopTransport() override {
        if (transport_) transport_->close();
        subscribed_ = false;
    }

    void sendSubscription() override {
        if (!transport_ || topics_.empty() || subscribed_ || !started()) return;
        subscribed_ = true;
        transport_->subscribe(topics_, [this](const std::string& topic, const std::string& message) {
            if (handler_ && std::find(topics_.begin(), topics_.end(), topic) != topics_.end()) handler_(topic, message);
        });
    }

    void onSubscriptionsChanged() override {
        for (auto it = announcements_.begin(); it != announcements_.end();) {
            if (std::find(topics_.begin(), topics_.end(), it->first) == topics_.end()) it = announcements_.erase(it);
            else ++it;
        }
        subscribed_ = false;
    }

    void sendPublish(const std::string& topic, const std::string& payload, bool isAnnouncement) override {
        if (!transport_) return;
        if (isAnnouncement) announcements_[topic] = payload;
        transport_->publish(topic, payload, isAnnouncement);
    }

    void onSocketOpen() override {}
    void onSocketMessage(const std::string&, bool) override {}

    void onPoll(uint64_t) override {
        if (!transport_) return;
        if (!subscribed_ && !topics_.empty()) sendSubscription();
        transport_->poll();
        bool up = transport_->ready();
        if (up && !wasReady_) {
            wasReady_ = true;
            markOpened();
            setState(RelayState::Connected);
            markReady();
        } else if (!up && wasReady_) {
            wasReady_ = false;
            markNotReady();
            setState(RelayState::Disconnected);
        } else if (!up && !wasReady_ && transport_->failed()) {
            markInitialFailure();
            if (!reportedFailure_) {
                reportedFailure_ = true;
                setState(RelayState::Failed);
            }
        }
    }

private:
    std::unique_ptr<TopicTransport> transport_;
    bool subscribed_ = false;
    bool wasReady_ = false;
    bool reportedFailure_ = false;
};

} // namespace

std::unique_ptr<Relay> makeCustomRelay(const std::string& url, std::unique_ptr<TopicTransport> transport) {
    return std::make_unique<CustomRelay>(url, std::move(transport));
}

} // namespace signaling
} // namespace wiistero
