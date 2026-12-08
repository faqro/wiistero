#include "signaling/tls_conn.hpp"

#include <atomic>
#include <map>
#include <mutex>

#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#if defined(MBEDTLS_PSA_CRYPTO_C)
#include <psa/crypto.h>
#endif

#include "crypto/crypto.hpp"
#include "platform/platform.hpp"
#include "utils/util.hpp"
#include "wiistero/log.hpp"
#include "wiistero/spi/detached_thread.hpp"

namespace wiistero {
namespace signaling {

namespace {

constexpr uint32_t kConnectTimeoutMs = 10000;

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

struct TlsConn::Impl {
    TlsConfig tlsCfg;
    std::string host;
    bool tls = false;
    std::shared_ptr<ConnectJob> job;
    intptr_t sock = -1;

    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    std::shared_ptr<CaChain> ca;
    bool tlsInit = false;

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

    bool initTls(std::string& err) {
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
        if (mbedtls_ssl_setup(&ssl, &conf) != 0 || mbedtls_ssl_set_hostname(&ssl, host.c_str()) != 0) {
            err = "TLS setup failed";
            return false;
        }
        mbedtls_ssl_set_bio(&ssl, &sock, bioSend, bioRecv, nullptr);
        return true;
    }
};

TlsConn::TlsConn() : impl_(new Impl) {}
TlsConn::~TlsConn() = default;

void TlsConn::start(const std::string& host, uint16_t port, bool secure, const TlsConfig& tls) {
    impl_->teardown();
    impl_->tlsCfg = tls;
    impl_->host = host;
    impl_->tls = secure;
    impl_->job = std::make_shared<ConnectJob>();
    state_ = State::Connecting;
    error_.clear();
    auto job = impl_->job;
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

void TlsConn::close() {
    impl_->teardown();
    state_ = State::Closed;
}

TlsConn::State TlsConn::advance() {
    Impl& I = *impl_;
    auto fail = [&](const std::string& why) {
        error_ = why;
        I.teardown();
        state_ = State::Failed;
        return state_;
    };
    if (state_ == State::Connecting) {
        if (!I.job) return state_;
        int st = I.job->status;
        if (st == 0) return state_;
        if (st == 2) return fail(I.job->error.empty() ? "connect failed" : I.job->error);
        I.sock = I.job->sock;
        I.job->sock = -1;
        I.job->abandoned = true;
        I.job.reset();
        if (I.tls) {
            std::string err;
            if (!I.initTls(err)) return fail(err);
            state_ = State::Handshaking;
        } else {
            state_ = State::Ready;
            return state_;
        }
    }
    if (state_ == State::Handshaking) {
        int rc = mbedtls_ssl_handshake(&I.ssl);
        if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) return state_;
        if (rc != 0) {
            char buf[128];
            mbedtls_strerror(rc, buf, sizeof buf);
            std::string msg = std::string("TLS handshake failed: ") + buf;
            if (rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
                char vb[256];
                mbedtls_x509_crt_verify_info(vb, sizeof vb, "", mbedtls_ssl_get_verify_result(&I.ssl));
                msg += std::string(" (") + vb + ")";
            }
            return fail(msg);
        }
        state_ = State::Ready;
    }
    return state_;
}

int TlsConn::write(const uint8_t* d, size_t n) {
    Impl& I = *impl_;
    if (!I.tls) return platform::sockSend(I.sock, d, n);
    int rc = mbedtls_ssl_write(&I.ssl, d, n);
    if (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ) return platform::kWouldBlock;
    return rc < 0 ? platform::kSockError : rc;
}

int TlsConn::read(uint8_t* d, size_t n) {
    Impl& I = *impl_;
    if (!I.tls) return platform::sockRecv(I.sock, d, n);
    int rc = mbedtls_ssl_read(&I.ssl, d, n);
    if (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ) return platform::kWouldBlock;
    if (rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
    if (rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return platform::kWouldBlock;
    return rc < 0 ? platform::kSockError : rc;
}

} // namespace signaling
} // namespace wiistero
