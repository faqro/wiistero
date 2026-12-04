#include "signaling/ws_client.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

#include <mbedtls/error.h>
#include <mbedtls/sha1.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#if defined(MBEDTLS_PSA_CRYPTO_C)
#include <psa/crypto.h>
#endif

#include "crypto/crypto.hpp"
#include "platform/platform.hpp"
#include "wiistero/spi/detached_thread.hpp"
#include "utils/util.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

namespace {

constexpr size_t kMaxInboundMessage = 1024 * 1024;
constexpr uint32_t kConnectTimeoutMs = 10000;
constexpr uint32_t kHandshakeTimeoutMs = 15000;

std::string stdBase64(const uint8_t* d, size_t n) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = d[i] << 16;
        if (i + 1 < n) v |= d[i + 1] << 8;
        if (i + 2 < n) v |= d[i + 2];
        out.push_back(t[(v >> 18) & 63]);
        out.push_back(t[(v >> 12) & 63]);
        out.push_back(i + 1 < n ? t[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < n ? t[v & 63] : '=');
    }
    return out;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

struct CaChain {
    mbedtls_x509_crt crt;
    CaChain() { mbedtls_x509_crt_init(&crt); }
    ~CaChain() { mbedtls_x509_crt_free(&crt); }
};

std::shared_ptr<CaChain> loadCaChain(const std::string& pemIn) {
    static std::mutex m;
    static std::map<std::string, std::shared_ptr<CaChain>> cache;
    std::lock_guard<std::mutex> lock(m);
    std::string key = pemIn.empty() ? std::string("<system>") : pemIn;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    std::string pem = pemIn.empty() ? platform::systemCaBundlePem() : pemIn;
    auto chain = std::make_shared<CaChain>();
    if (!pem.empty()) {
        pem.push_back('\0');
        int rc = mbedtls_x509_crt_parse(&chain->crt, reinterpret_cast<const unsigned char*>(pem.data()), pem.size());
        if (rc < 0) WLOG_WARN("failed to parse CA bundle (mbedtls error -0x%04x)", static_cast<unsigned>(-rc));
    } else {
        WLOG_WARN("no CA certificates available; wss:// connections will fail verification "
                  "(set WiisteroConfig::tls.caBundlePem or tls.verifyPeer=false)");
    }
    cache[key] = chain;
    return chain;
}

struct ConnectJob {
    std::atomic<int> status{0}; // 0 pending, 1 ok, 2 failed
    std::atomic<bool> abandoned{false};
    intptr_t sock = -1;
    std::string error;
};

} // namespace

bool parseWsUrl(const std::string& url, ParsedUrl& out) {
    ParsedUrl p;
    std::string rest;
    if (url.compare(0, 6, "wss://") == 0) {
        p.secure = true;
        rest = url.substr(6);
    } else if (url.compare(0, 5, "ws://") == 0) {
        rest = url.substr(5);
    } else {
        return false;
    }
    size_t slash = rest.find_first_of("/?");
    std::string authority = rest.substr(0, slash);
    p.path = slash == std::string::npos ? "/" : rest.substr(slash);
    if (p.path[0] == '?') p.path = "/" + p.path;
    size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        std::string ui = authority.substr(0, at);
        authority = authority.substr(at + 1);
        size_t colon = ui.find(':');
        p.username = ui.substr(0, colon);
        if (colon != std::string::npos) p.password = ui.substr(colon + 1);
        p.hasUserInfo = true;
    }
    size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        p.host = authority.substr(0, colon);
        int port = std::atoi(authority.c_str() + colon + 1);
        if (port <= 0 || port > 65535) return false;
        p.port = static_cast<uint16_t>(port);
    } else {
        p.host = authority;
        p.port = p.secure ? 443 : 80;
    }
    if (p.host.empty()) return false;
    out = p;
    return true;
}

struct WsClient::Impl {
    TlsConfig tlsCfg;
    std::vector<std::string> protocols;
    std::shared_ptr<ConnectJob> job;
    intptr_t sock = -1;
    uint64_t phaseStart = 0;

    bool tls = false;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    std::shared_ptr<CaChain> ca;
    bool tlsInit = false;
    bool tlsDone = false;

    std::string wsKey;
    bool requestSent = false;
    std::string httpBuf;

    Bytes txBuf;
    Bytes rxBuf;
    std::string fragData;
    bool fragBinary = false;
    bool inFragment = false;
    bool closeSent = false;

    ~Impl() { teardown(); }

    void teardown() {
        if (tlsInit) {
            mbedtls_ssl_free(&ssl);
            mbedtls_ssl_config_free(&conf);
            tlsInit = false;
        }
        if (sock >= 0) {
            platform::sockClose(sock);
            sock = -1;
        }
        if (job) {
            job->abandoned = true;
            if (job->status == 1 && job->sock >= 0) {
                // The helper thread finished after we gave up: nobody else owns the socket.
                platform::sockClose(job->sock);
                job->sock = -1;
            }
            job.reset();
        }
    }

    static int bioSend(void* ctx, const unsigned char* buf, size_t len) {
        int n = platform::sockSend(*static_cast<intptr_t*>(ctx), buf, len);
        if (n == platform::kWouldBlock) return MBEDTLS_ERR_SSL_WANT_WRITE;
        if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        return n;
    }
    static int bioRecv(void* ctx, unsigned char* buf, size_t len) {
        int n = platform::sockRecv(*static_cast<intptr_t*>(ctx), buf, len);
        if (n == platform::kWouldBlock) return MBEDTLS_ERR_SSL_WANT_READ;
        if (n < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        if (n == 0) return MBEDTLS_ERR_SSL_CONN_EOF;
        return n;
    }

    bool initTls(const ParsedUrl& u, std::string& err) {
#if defined(MBEDTLS_PSA_CRYPTO_C)
        static std::once_flag psaOnce;
        std::call_once(psaOnce, [] { psa_crypto_init(); });
#endif
        mbedtls_ssl_init(&ssl);
        mbedtls_ssl_config_init(&conf);
        tlsInit = true;
        if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
            err = "TLS config failed";
            return false;
        }
        mbedtls_ssl_conf_rng(&conf, crypto::mbedRng, nullptr);
        if (tlsCfg.verifyPeer) {
            ca = loadCaChain(tlsCfg.caBundlePem);
            mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
            mbedtls_ssl_conf_ca_chain(&conf, &ca->crt, nullptr);
        } else {
            mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
        }
        if (mbedtls_ssl_setup(&ssl, &conf) != 0 || mbedtls_ssl_set_hostname(&ssl, u.host.c_str()) != 0) {
            err = "TLS setup failed";
            return false;
        }
        mbedtls_ssl_set_bio(&ssl, &sock, bioSend, bioRecv, nullptr);
        return true;
    }

    // Raw byte pipe: through TLS or plain.
    int rawWrite(const uint8_t* d, size_t n) {
        if (!tls) return platform::sockSend(sock, d, n);
        int rc = mbedtls_ssl_write(&ssl, d, n);
        if (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ) return platform::kWouldBlock;
        return rc < 0 ? platform::kSockError : rc;
    }
    int rawRead(uint8_t* d, size_t n) {
        if (!tls) return platform::sockRecv(sock, d, n);
        int rc = mbedtls_ssl_read(&ssl, d, n);
        if (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ) return platform::kWouldBlock;
        if (rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        if (rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return platform::kWouldBlock;
        return rc < 0 ? platform::kSockError : rc;
    }

    void queueFrame(uint8_t opcode, const uint8_t* data, size_t len) {
        Bytes f;
        f.push_back(0x80 | opcode);
        if (len < 126) {
            f.push_back(static_cast<uint8_t>(0x80 | len));
        } else if (len <= 0xFFFF) {
            f.push_back(0x80 | 126);
            f.push_back(static_cast<uint8_t>(len >> 8));
            f.push_back(static_cast<uint8_t>(len));
        } else {
            f.push_back(0x80 | 127);
            for (int i = 7; i >= 0; i--) f.push_back(static_cast<uint8_t>(static_cast<uint64_t>(len) >> (8 * i)));
        }
        uint8_t mask[4];
        crypto::randomBytes(mask, 4);
        f.insert(f.end(), mask, mask + 4);
        size_t base = f.size();
        f.resize(base + len);
        for (size_t i = 0; i < len; i++) f[base + i] = data[i] ^ mask[i & 3];
        txBuf.insert(txBuf.end(), f.begin(), f.end());
    }
};

WsClient::WsClient(std::string url, TlsConfig tls, std::vector<std::string> subprotocols)
    : impl_(new Impl), urlString_(std::move(url)) {
    impl_->tlsCfg = std::move(tls);
    impl_->protocols = std::move(subprotocols);
    if (!parseWsUrl(urlString_, parsed_)) {
        state_ = State::Failed;
        error_ = "invalid WebSocket URL: " + urlString_;
    }
}

WsClient::~WsClient() = default;

void WsClient::connect() {
    if (state_ == State::Failed && !error_.empty() && parsed_.host.empty()) return;
    impl_->teardown();
    impl_->txBuf.clear();
    impl_->rxBuf.clear();
    impl_->httpBuf.clear();
    impl_->requestSent = false;
    impl_->tlsDone = false;
    impl_->inFragment = false;
    impl_->closeSent = false;
    impl_->tls = parsed_.secure;
    impl_->job = std::make_shared<ConnectJob>();
    impl_->phaseStart = util::nowMs();
    state_ = State::Connecting;
    error_.clear();
    auto job = impl_->job;
    std::string host = parsed_.host;
    uint16_t port = parsed_.port;
    wiistero_thread::DetachedThread connector([job, host, port]() {
        intptr_t s = -1;
        std::string err;
        bool ok = platform::connectTcp(host, port, kConnectTimeoutMs, s, err);
        if (job->abandoned) {
            if (ok) platform::sockClose(s);
            return;
        }
        job->error = err;
        job->sock = s;
        job->status = ok ? 1 : 2;
    });
    connector.detach();
}

void WsClient::close() {
    if (state_ == State::Open && !impl_->closeSent) {
        uint8_t payload[2] = {0x03, 0xE8};
        impl_->queueFrame(0x8, payload, 2);
        impl_->closeSent = true;
        // Best-effort flush.
        if (!impl_->txBuf.empty()) {
            int n = impl_->rawWrite(impl_->txBuf.data(), impl_->txBuf.size());
            (void)n;
        }
    }
    bool wasActive = state_ == State::Connecting || state_ == State::Handshaking || state_ == State::Open;
    impl_->teardown();
    state_ = State::Closed;
    if (wasActive && onClose) onClose("closed");
}

bool WsClient::sendText(const std::string& text) {
    if (state_ != State::Open) return false;
    impl_->queueFrame(0x1, reinterpret_cast<const uint8_t*>(text.data()), text.size());
    return true;
}

bool WsClient::sendBinary(const uint8_t* data, size_t len) {
    if (state_ != State::Open) return false;
    impl_->queueFrame(0x2, data, len);
    return true;
}

void WsClient::poll() {
    Impl& I = *impl_;
    auto failWith = [&](const std::string& why) {
        bool wasActive = state_ == State::Connecting || state_ == State::Handshaking || state_ == State::Open;
        error_ = why;
        I.teardown();
        state_ = State::Failed;
        if (wasActive && onClose) onClose(why);
    };

    if (state_ == State::Connecting) {
        if (!I.job) return;
        int st = I.job->status;
        if (st == 0) return;
        if (st == 2) {
            failWith(I.job->error.empty() ? "connect failed" : I.job->error);
            return;
        }
        I.sock = I.job->sock;
        I.job->sock = -1;
        I.job->abandoned = true;
        I.job.reset();
        if (I.tls) {
            std::string err;
            if (!I.initTls(parsed_, err)) {
                failWith(err);
                return;
            }
        }
        state_ = State::Handshaking;
        I.phaseStart = util::nowMs();
    }

    if (state_ == State::Handshaking) {
        if (util::nowMs() - I.phaseStart > kHandshakeTimeoutMs) {
            failWith("WebSocket handshake timed out");
            return;
        }
        if (I.tls && !I.tlsDone) {
            int rc = mbedtls_ssl_handshake(&I.ssl);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) return;
            if (rc != 0) {
                char buf[128];
                mbedtls_strerror(rc, buf, sizeof buf);
                std::string msg = std::string("TLS handshake failed: ") + buf;
                if (rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
                    char vb[256];
                    mbedtls_x509_crt_verify_info(vb, sizeof vb, "", mbedtls_ssl_get_verify_result(&I.ssl));
                    msg += std::string(" (") + vb + ")";
                }
                failWith(msg);
                return;
            }
            I.tlsDone = true;
        }
        if (!I.requestSent) {
            uint8_t key[16];
            crypto::randomBytes(key, 16);
            I.wsKey = stdBase64(key, 16);
            std::string host = parsed_.host;
            bool defPort = parsed_.port == (parsed_.secure ? 443 : 80);
            if (!defPort) host += ":" + std::to_string(parsed_.port);
            std::string req = "GET " + parsed_.path + " HTTP/1.1\r\nHost: " + host +
                              "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + I.wsKey +
                              "\r\nSec-WebSocket-Version: 13\r\n";
            if (!I.protocols.empty()) {
                req += "Sec-WebSocket-Protocol: ";
                for (size_t i = 0; i < I.protocols.size(); i++) req += (i ? ", " : "") + I.protocols[i];
                req += "\r\n";
            }
            req += "\r\n";
            size_t off = 0;
            while (off < req.size()) {
                int n = I.rawWrite(reinterpret_cast<const uint8_t*>(req.data()) + off, req.size() - off);
                if (n == platform::kWouldBlock) {
                    platform::sleepMs(1);
                    if (util::nowMs() - I.phaseStart > kHandshakeTimeoutMs) {
                        failWith("WebSocket handshake timed out");
                        return;
                    }
                    continue;
                }
                if (n < 0) {
                    failWith("socket write failed");
                    return;
                }
                off += static_cast<size_t>(n);
            }
            I.requestSent = true;
        }
        uint8_t buf[2048];
        for (;;) {
            int n = I.rawRead(buf, sizeof buf);
            if (n == platform::kWouldBlock) return;
            if (n <= 0) {
                failWith("connection closed during WebSocket handshake");
                return;
            }
            I.httpBuf.append(reinterpret_cast<char*>(buf), static_cast<size_t>(n));
            size_t end = I.httpBuf.find("\r\n\r\n");
            if (end == std::string::npos) {
                if (I.httpBuf.size() > 16384) {
                    failWith("oversized HTTP response");
                    return;
                }
                continue;
            }
            std::string head = I.httpBuf.substr(0, end);
            std::string trailing = I.httpBuf.substr(end + 4);
            if (head.compare(0, 12, "HTTP/1.1 101") != 0) {
                failWith("WebSocket upgrade rejected: " + head.substr(0, head.find("\r\n")));
                return;
            }
            std::string accept;
            std::string dateHeader;
            size_t pos = 0;
            while ((pos = head.find("\r\n", pos)) != std::string::npos) {
                pos += 2;
                size_t eol = head.find("\r\n", pos);
                std::string line = head.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
                size_t c = line.find(':');
                if (c == std::string::npos) continue;
                std::string name = lower(line.substr(0, c));
                size_t a = line.find_first_not_of(" \t", c + 1);
                std::string value = a == std::string::npos ? "" : line.substr(a);
                if (name == "sec-websocket-accept") accept = value;
                else if (name == "date") dateHeader = value;
            }
            std::string magic = I.wsKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
            uint8_t digest[20];
            mbedtls_sha1(reinterpret_cast<const unsigned char*>(magic.data()), magic.size(), digest);
            if (accept != stdBase64(digest, 20)) {
                failWith("bad Sec-WebSocket-Accept");
                return;
            }
            // The console clock may be wrong (some consoles store local time, not UTC): use the server's Date header.
            int64_t serverTime = 0;
            if (!dateHeader.empty() && util::parseHttpDate(dateHeader, serverTime) && util::learnClockFromServer(serverTime))
                WLOG_INFO("clock corrected by %lld s from %s", static_cast<long long>(util::clockOffset()), urlString_.c_str());
            I.httpBuf.clear();
            I.rxBuf.assign(trailing.begin(), trailing.end());
            state_ = State::Open;
            if (onOpen) onOpen();
            break;
        }
    }

    if (state_ != State::Open) return;

    // flush pending writes
    while (!I.txBuf.empty()) {
        int n = I.rawWrite(I.txBuf.data(), I.txBuf.size());
        if (n == platform::kWouldBlock) break;
        if (n < 0) {
            failWith("socket write failed");
            return;
        }
        I.txBuf.erase(I.txBuf.begin(), I.txBuf.begin() + n);
    }

    // read
    uint8_t buf[4096];
    for (int iter = 0; iter < 64; iter++) {
        int n = I.rawRead(buf, sizeof buf);
        if (n == platform::kWouldBlock) break;
        if (n == 0) {
            failWith("connection closed by server");
            return;
        }
        if (n < 0) {
            failWith("socket read failed");
            return;
        }
        I.rxBuf.insert(I.rxBuf.end(), buf, buf + n);
    }

    // parse frames
    size_t off = 0;
    while (state_ == State::Open) {
        size_t avail = I.rxBuf.size() - off;
        if (avail < 2) break;
        const uint8_t* p = I.rxBuf.data() + off;
        bool fin = p[0] & 0x80;
        uint8_t opcode = p[0] & 0x0F;
        bool masked = p[1] & 0x80;
        uint64_t len = p[1] & 0x7F;
        size_t hdr = 2;
        if (len == 126) {
            if (avail < 4) break;
            len = static_cast<uint64_t>(p[2]) << 8 | p[3];
            hdr = 4;
        } else if (len == 127) {
            if (avail < 10) break;
            len = 0;
            for (int i = 0; i < 8; i++) len = (len << 8) | p[2 + i];
            hdr = 10;
        }
        if (len > kMaxInboundMessage) {
            failWith("inbound WebSocket frame too large");
            return;
        }
        size_t maskLen = masked ? 4 : 0;
        if (avail < hdr + maskLen + len) break;
        const uint8_t* payload = p + hdr + maskLen;
        std::string data(reinterpret_cast<const char*>(payload), static_cast<size_t>(len));
        if (masked)
            for (size_t i = 0; i < data.size(); i++) data[i] = static_cast<char>(data[i] ^ p[hdr + (i & 3)]);
        off += hdr + maskLen + static_cast<size_t>(len);

        if (opcode == 0x9) { // ping
            I.queueFrame(0xA, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        } else if (opcode == 0xA) {
            // pong: ignore
        } else if (opcode == 0x8) {
            if (!I.closeSent) {
                I.queueFrame(0x8, reinterpret_cast<const uint8_t*>(data.data()), std::min<size_t>(data.size(), 2));
                I.closeSent = true;
                if (!I.txBuf.empty()) I.rawWrite(I.txBuf.data(), I.txBuf.size());
            }
            failWith("closed by server");
            return;
        } else if (opcode == 0x1 || opcode == 0x2 || opcode == 0x0) {
            if (opcode != 0x0) {
                I.fragData.clear();
                I.fragBinary = opcode == 0x2;
                I.inFragment = !fin;
                I.fragData = std::move(data);
            } else {
                if (!I.inFragment) {
                    failWith("unexpected continuation frame");
                    return;
                }
                I.fragData += data;
                if (I.fragData.size() > kMaxInboundMessage) {
                    failWith("inbound WebSocket message too large");
                    return;
                }
                I.inFragment = !fin;
            }
            if (fin) {
                std::string msg = std::move(I.fragData);
                I.fragData.clear();
                bool bin = I.fragBinary;
                if (onMessage) onMessage(msg, bin);
            }
        } else {
            failWith("unsupported WebSocket opcode");
            return;
        }
    }
    if (state_ == State::Open && off > 0) I.rxBuf.erase(I.rxBuf.begin(), I.rxBuf.begin() + off);
    if (state_ == State::Open && !I.txBuf.empty()) {
        int n = I.rawWrite(I.txBuf.data(), I.txBuf.size());
        if (n > 0) I.txBuf.erase(I.txBuf.begin(), I.txBuf.begin() + n);
    }
}

} // namespace signaling
} // namespace wiistero
