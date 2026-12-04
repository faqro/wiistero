// Hardware-test agent shared by a platform repository's console app (for example wiistero-homebrew's tests/hardware) and a desktop build of the same code
// (tests/hardware/desktop_main.cpp). It connects OUT to the orchestrator (tests/hardware/run-hardware.mjs),
// which then drives the unchanged interoperability scenarios against this device.
//
// Control protocol (text lines over TCP):
//   orchestrator -> agent   SESSION k=v k=v ...   start a peer session (values are percent-encoded)
//                           ABORT                 end the current session
//                           BENCH                 run the crypto/memory benchmark
//                           PING                  liveness check (answered with PONG)
//                           QUIT                  exit the agent
//   agent -> orchestrator   AGENT <platform> <version>      on connect
//                           every protocol line of the session, exactly as tests/interop/peer prints them
//                           SESSION_END <rc>      after each session
//                           BENCH <key>=<value> ...        benchmark results
//                           PONG
#pragma once

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "crypto/crypto.hpp"
#include "peer_session.hpp"
#include "platform/platform.hpp"

namespace wiistero_test {

struct AgentHooks {
    std::string platformName = "desktop";
    /// Local display (screen, stdout, SD log file).
    std::function<void(const std::string&)> log;
    /// Called every loop iteration; return false to leave the agent (for example HOME pressed).
    std::function<bool()> pump;
    std::function<std::string()> memoryReport;
    /// Optional platform diagnostics (a console may print what its socket APIs do), run after each connect.
    std::function<void(const std::function<void(const std::string&)>& report)> probe;
    int updateMs = 5;
};

inline std::string percentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out.push_back(static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

/// "k=v k=v" with percent-encoded values. Repeated keys are kept in order.
inline std::vector<std::pair<std::string, std::string>> parseParams(const std::string& text) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t i = 0;
    while (i < text.size()) {
        size_t sp = text.find(' ', i);
        if (sp == std::string::npos) sp = text.size();
        std::string tok = text.substr(i, sp - i);
        i = sp + 1;
        if (tok.empty()) continue;
        size_t eq = tok.find('=');
        if (eq == std::string::npos) out.emplace_back(tok, "");
        else out.emplace_back(tok.substr(0, eq), percentDecode(tok.substr(eq + 1)));
    }
    return out;
}

class Agent {
public:
    explicit Agent(AgentHooks hooks) : hooks_(std::move(hooks)) {}

    /// Connects to the orchestrator (retrying) and serves sessions until QUIT or pump() returns false.
    int run(const std::string& host, uint16_t port, const std::string& caBundlePem) {
        caBundle_ = caBundlePem;
        show("starting network");
        wiistero::platform::networkInit();
        show("agent " + hooks_.platformName + " -> " + host + ":" + std::to_string(port));
        while (!quit_) {
            if (!connectOnce(host, port)) {
                for (int i = 0; i < 40 && !quit_; i++) {
                    if (!pumpOk()) return finish();
                    wiistero::platform::sleepMs(50);
                }
                continue;
            }
            serve();
            if (sock_ >= 0) wiistero::platform::sockClose(sock_);
            sock_ = -1;
        }
        return finish();
    }

private:
    AgentHooks hooks_;
    std::string caBundle_;
    intptr_t sock_ = -1;
    std::string rx_;
    bool quit_ = false;
    std::mutex logMutex_;
    std::vector<std::string> logLines_;

    // Library log output arrives on worker threads: queue it and send it from the agent's own thread.
    void installLogHandler(wiistero::LogLevel level) {
        wiistero::setLogLevel(level);
        wiistero::setLogHandler([this](wiistero::LogLevel lv, const std::string& msg) {
            static const char* names[] = {"DEBUG", "INFO", "WARN", "ERROR", "OFF"};
            std::lock_guard<std::mutex> lock(logMutex_);
            if (logLines_.size() < 400) logLines_.push_back(std::string("LOG ") + names[static_cast<int>(lv)] + " " + msg);
        });
    }

    void flushLogs() {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(logMutex_);
            lines.swap(logLines_);
        }
        for (const auto& l : lines) {
            show(l);
            send(l);
        }
    }

    int finish() {
        if (sock_ >= 0) wiistero::platform::sockClose(sock_);
        sock_ = -1;
        wiistero::platform::networkShutdown();
        return 0;
    }

    void show(const std::string& s) {
        if (hooks_.log) hooks_.log(s);
    }
    bool pumpOk() {
        if (hooks_.pump && !hooks_.pump()) quit_ = true;
        return !quit_;
    }

    bool connectOnce(const std::string& host, uint16_t port) {
        intptr_t s = -1;
        std::string err;
        if (!wiistero::platform::connectTcp(host, port, 5000, s, err)) {
            show("connect failed: " + err);
            return false;
        }
        sock_ = s;
        rx_.clear();
        send(std::string("AGENT ") + hooks_.platformName + " " + WIISTERO_VERSION + " unix=" +
             std::to_string(static_cast<long long>(std::time(nullptr))));
        show("connected to orchestrator");
        if (hooks_.probe) {
            hooks_.probe([this](const std::string& s) {
                show(s);
                send("PROBE " + s);
            });
        }
        return true;
    }

    void send(const std::string& line) {
        if (sock_ < 0) return;
        std::string data = line + "\n";
        size_t off = 0;
        int stalls = 0;
        while (off < data.size()) {
            int n = wiistero::platform::sockSend(sock_, reinterpret_cast<const uint8_t*>(data.data()) + off, data.size() - off);
            if (n == wiistero::platform::kSockError) {
                wiistero::platform::sockClose(sock_);
                sock_ = -1;
                return;
            }
            if (n == wiistero::platform::kWouldBlock) {
                if (++stalls > 2000) return; // ~4 s without progress: drop the line rather than wedge the game loop
                wiistero::platform::sleepMs(2);
                continue;
            }
            stalls = 0;
            off += static_cast<size_t>(n);
        }
    }

    /// Returns false when the connection is gone. `line` is empty when no complete line is available yet.
    bool readLine(std::string& line) {
        line.clear();
        for (;;) {
            size_t nl = rx_.find('\n');
            if (nl != std::string::npos) {
                line = rx_.substr(0, nl);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                rx_.erase(0, nl + 1);
                return true;
            }
            if (sock_ < 0) return false;
            uint8_t buf[1024];
            int n = wiistero::platform::sockRecv(sock_, buf, sizeof buf);
            if (n == wiistero::platform::kWouldBlock) return true;
            if (n <= 0) {
                wiistero::platform::sockClose(sock_);
                sock_ = -1;
                show("orchestrator disconnected");
                return false;
            }
            rx_.append(reinterpret_cast<char*>(buf), static_cast<size_t>(n));
        }
    }

    void serve() {
        std::string line;
        while (!quit_ && sock_ >= 0) {
            if (!pumpOk()) return;
            if (!readLine(line)) return;
            if (line.empty()) {
                wiistero::platform::sleepMs(5);
                continue;
            }
            if (line == "QUIT") quit_ = true;
            else if (line == "PING") send("PONG");
            else if (line == "BENCH") bench();
            else if (line.rfind("SESSION", 0) == 0) session(line.size() > 8 ? line.substr(8) : std::string());
        }
    }

    void session(const std::string& params) {
        PeerSessionOptions o;
        wiistero::WiisteroConfig& cfg = o.config;
        cfg.appId = "wiistero-hwtest";
        cfg.relay.warnOnRelayFailure = false;
        cfg.limits.maxPeers = 4;
        cfg.limits.maxMessageBytes = 512 * 1024;
        cfg.limits.maxReceiveBytes = 2 * 1024 * 1024;
        o.updateMs = hooks_.updateMs;
        std::vector<std::string> relays;
        wiistero::IceServer turn;
        bool debugLogs = false;
        for (const auto& kv : parseParams(params)) {
            const std::string& k = kv.first;
            const std::string& v = kv.second;
            if (k == "app") cfg.appId = v;
            else if (k == "room") o.roomId = v;
            else if (k == "strategy") cfg.strategy = v == "mqtt" ? wiistero::SignalingStrategy::MQTT : wiistero::SignalingStrategy::Nostr;
            else if (k == "relay") relays.push_back(v);
            else if (k == "trickle") cfg.trickleIce = v != "0";
            else if (k == "password") cfg.password = v;
            else if (k == "stun" && v == "none") cfg.ice.useDefaultServers = false;
            else if (k == "max-users") cfg.maxUsers = static_cast<uint32_t>(std::atoi(v.c_str()));
            else if (k == "timeout") o.timeoutSec = std::atoi(v.c_str());
            else if (k == "verify-tls") cfg.tls.verifyPeer = v != "0";
            else if (k == "update-ms") o.updateMs = std::atoi(v.c_str());
            else if (k == "turn-url") turn.urls.push_back(v);
            else if (k == "turn-user") turn.username = v;
            else if (k == "turn-pass") turn.credential = v;
            else if (k == "relay-only") cfg.ice.relayOnly = v != "0";
            else if (k == "no-worker") cfg.useWorkerThread = v == "0";
            else if (k == "clock-offset") cfg.clock.offsetSeconds = std::atoll(v.c_str());
            else if (k == "clock-sync") cfg.clock.syncFromRelays = v != "0";
            else if (k == "debug" && v == "1") debugLogs = true;
            else if (k == "rtc-verbose") cfg.ice.verboseLogging = v == "1";
        }
        installLogHandler(debugLogs ? wiistero::LogLevel::Debug : wiistero::LogLevel::Info);
        if (!relays.empty()) cfg.relay.urls = relays;
        if (!turn.urls.empty()) cfg.ice.additionalServers.push_back(turn);
        cfg.tls.caBundlePem = caBundle_;

        o.line = [this](const std::string& s) {
            show(s);
            send(s);
        };
        o.tick = [this]() {
            if (!pumpOk()) return false;
            flushLogs();
            std::string cmd;
            if (!readLine(cmd)) return false; // lost the orchestrator: end the session
            if (cmd == "ABORT") return false;
            if (cmd == "QUIT") {
                quit_ = true;
                return false;
            }
            if (cmd == "PING") send("PONG");
            return true;
        };
        show("session " + o.roomId + " " + (cfg.strategy == wiistero::SignalingStrategy::MQTT ? "mqtt" : "nostr"));
        int rc = runPeerSession(o);
        flushLogs();
        send("SESSION_END " + std::to_string(rc));
    }

    template <class F>
    double timeMs(F&& f) {
        auto t0 = std::chrono::steady_clock::now();
        f();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }

    void bench() {
        using namespace wiistero;
        auto report = [this](const std::string& s) {
            show(s);
            send(s);
        };
        // Password-protected rooms derive their key with this: the figure to compare against the ~10-15 s estimate.
        Bytes salt(16, 7);
        double pbkdf = timeMs([&] { crypto::pbkdf2Sha256("benchmark", salt, 600000, 32); });
        crypto::P256Key key;
        double keygen = timeMs([&] { crypto::p256Generate(key); });
        Bytes msg(64, 1), sig;
        double sign = timeMs([&] { sig = crypto::p256Sign(key.d, msg.data(), msg.size()); });
        bool ok = false;
        double verify = timeMs([&] { ok = crypto::p256Verify(key.x, key.y, sig, msg.data(), msg.size()); });
        crypto::SchnorrKey sk;
        crypto::schnorrKeygen(sk);
        Bytes digest(32, 3), ssig;
        double schnorr = timeMs([&] { ssig = crypto::schnorrSign(sk, digest); });
        Bytes mib(1 << 20, 0x5a), enc;
        double shaMs = timeMs([&] { crypto::sha256(mib); });
        Bytes aesKey(32, 9), iv(12, 1);
        double aesMs = timeMs([&] { crypto::aesGcmEncrypt(aesKey, iv, nullptr, mib, enc); });
        char buf[512];
        std::snprintf(buf, sizeof buf,
                      "BENCH pbkdf2_600k_ms=%.0f p256_keygen_ms=%.0f p256_sign_ms=%.0f p256_verify_ms=%.0f verify_ok=%d "
                      "schnorr_sign_ms=%.0f sha256_1MiB_ms=%.0f aesgcm_1MiB_ms=%.0f",
                      pbkdf, keygen, sign, verify, ok ? 1 : 0, schnorr, shaMs, aesMs);
        report(buf);
        if (hooks_.memoryReport) report("BENCH " + hooks_.memoryReport());
    }
};

} // namespace wiistero_test
