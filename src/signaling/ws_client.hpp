#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "wiistero/config.hpp"

namespace wiistero {
namespace signaling {

struct ParsedUrl {
    bool secure = false;
    std::string host;
    uint16_t port = 0;
    std::string path = "/";
    std::string username;
    std::string password;
    bool hasUserInfo = false;
};

bool parseWsUrl(const std::string& url, ParsedUrl& out);

/// Non-blocking RFC 6455 WebSocket client (ws:// and wss:// via mbedTLS). Drive it by calling
/// poll() regularly from one thread. DNS and TCP connect run on a short-lived helper thread.
class WsClient {
public:
    enum class State { Idle, Connecting, Handshaking, Open, Closed, Failed };

    WsClient(std::string url, TlsConfig tls, std::vector<std::string> subprotocols = {});
    ~WsClient();
    WsClient(const WsClient&) = delete;
    WsClient& operator=(const WsClient&) = delete;

    const ParsedUrl& url() const { return parsed_; }
    const std::string& urlString() const { return urlString_; }
    State state() const { return state_; }
    bool isOpen() const { return state_ == State::Open; }
    const std::string& error() const { return error_; }

    void connect();
    /// Advances the connection; invokes callbacks synchronously.
    void poll();
    bool sendText(const std::string& text);
    bool sendBinary(const uint8_t* data, size_t len);
    void close();

    std::function<void()> onOpen;
    std::function<void(const std::string& data, bool binary)> onMessage;
    /// Called once when an open or connecting socket terminates.
    std::function<void(const std::string& reason)> onClose;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    ParsedUrl parsed_;
    std::string urlString_;
    State state_ = State::Idle;
    std::string error_;
};

} // namespace signaling
} // namespace wiistero
