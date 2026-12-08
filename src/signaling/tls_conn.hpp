#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "wiistero/config.hpp"

namespace wiistero {
namespace signaling {

/// A non-blocking TCP connection with optional TLS (mbedTLS), shared by the WebSocket client and the HTTP client of the
/// Firebase strategy. DNS and the TCP connect run on a short-lived helper thread; advance() drives everything else and must be
/// called from one thread.
class TlsConn {
public:
    enum class State { Idle, Connecting, Handshaking, Ready, Failed, Closed };

    TlsConn();
    ~TlsConn();
    TlsConn(const TlsConn&) = delete;
    TlsConn& operator=(const TlsConn&) = delete;

    /// Begins connecting to host:port (TLS when `secure`). Any earlier connection is dropped.
    void start(const std::string& host, uint16_t port, bool secure, const TlsConfig& tls);
    /// Moves a connecting connection forward (TCP connect, then the TLS handshake) and returns the state.
    State advance();
    State state() const { return state_; }
    bool ready() const { return state_ == State::Ready; }
    const std::string& error() const { return error_; }
    /// Drops the connection (no TLS close_notify) and returns to Closed.
    void close();

    /// Byte pipe through TLS or plain. Return values follow platform::sockSend/sockRecv: bytes, 0 = closed by the peer on a read,
    /// platform::kWouldBlock, platform::kSockError.
    int write(const uint8_t* data, size_t len);
    int read(uint8_t* buf, size_t cap);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    State state_ = State::Idle;
    std::string error_;
};

} // namespace signaling
} // namespace wiistero
