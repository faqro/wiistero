// Explicitly minimal public HTTP/1.1 (+ TLS) helper built directly on TlsConn and HttpResponseParser.
#include "wiistero/http.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <deque>
#include <memory>
#include <mutex>

#include "core/room_core.hpp"
#include "platform/platform.hpp"
#include "signaling/http_client.hpp"
#include "signaling/tls_conn.hpp"
#include "utils/util.hpp"

namespace wiistero {

namespace detail {

struct HttpCallbackItem {
    std::shared_ptr<std::atomic<bool>> cancelled;
    HttpCallback callback;
    HttpResponse response;
};

struct HttpCallbackQueue {
    std::mutex mutex;
    std::deque<HttpCallbackItem> items;

    void push(std::shared_ptr<std::atomic<bool>> cancelled, HttpCallback cb, HttpResponse resp) {
        if (!cb || (cancelled && cancelled->load())) return;
        std::lock_guard<std::mutex> lock(mutex);
        items.push_back({std::move(cancelled), std::move(cb), std::move(resp)});
    }

    void drain() {
        std::deque<HttpCallbackItem> batch;
        {
            std::lock_guard<std::mutex> lock(mutex);
            batch.swap(items);
        }
        for (auto& item : batch) {
            if (!item.cancelled || !item.cancelled->load()) item.callback(item.response);
        }
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex);
        items.clear();
    }
};

void drainHttpCallbacks(const std::shared_ptr<HttpCallbackQueue>& q) {
    if (q) q->drain();
}

void clearHttpCallbacks(const std::shared_ptr<HttpCallbackQueue>& q) {
    if (q) q->clear();
}

std::shared_ptr<HttpCallbackQueue> makeHttpCallbackQueue() { return std::make_shared<HttpCallbackQueue>(); }

} // namespace detail

namespace {

constexpr uint32_t kDefaultTimeoutMs = 20000;
constexpr size_t kDefaultMaxBodyBytes = 1024 * 1024;

std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool isTokenChar(unsigned char c) {
    if (std::isalnum(c)) return true;
    switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+':
    case '-': case '.': case '^': case '_': case '`': case '|': case '~':
        return true;
    default:
        return false;
    }
}

bool isValidToken(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s)
        if (!isTokenChar(c)) return false;
    return true;
}

bool isValidHeaderValue(const std::string& s) {
    for (unsigned char c : s)
        if (c == '\r' || c == '\n' || c == '\0') return false;
    return true;
}

bool isRedirectStatus(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

std::string hostHeaderValue(const signaling::HttpUrl& u) {
    std::string h = u.host;
    if (u.port != (u.secure ? 443 : 80)) h += ":" + std::to_string(u.port);
    return h;
}

bool hasHeaderCI(const std::map<std::string, std::string>& headers, const std::string& lowerName) {
    for (const auto& kv : headers)
        if (lowerAscii(kv.first) == lowerName) return true;
    return false;
}

void removeHeaderCI(std::map<std::string, std::string>& headers, const std::string& lowerName) {
    for (auto it = headers.begin(); it != headers.end();) {
        if (lowerAscii(it->first) == lowerName) it = headers.erase(it);
        else ++it;
    }
}

bool resolveRedirect(const signaling::HttpUrl& current, const std::string& location, signaling::HttpUrl& next) {
    if (location.empty()) return false;
    if (location.compare(0, 2, "//") == 0) {
        return signaling::parseHttpUrl((current.secure ? "https:" : "http:") + location, next);
    }
    if (location[0] == '/') {
        next = current;
        std::string tail = location;
        size_t hash = tail.find('#');
        if (hash != std::string::npos) tail.resize(hash);
        size_t q = tail.find('?');
        next.path = tail.substr(0, q);
        next.query = q == std::string::npos ? std::string() : tail.substr(q + 1);
        return true;
    }
    if (location.compare(0, 7, "http://") == 0 || location.compare(0, 8, "https://") == 0) {
        return signaling::parseHttpUrl(location, next);
    }
    // Relative path without leading slash.
    next = current;
    std::string base = current.path;
    size_t slash = base.rfind('/');
    base = slash == std::string::npos ? "/" : base.substr(0, slash + 1);
    std::string tail = location;
    size_t hash = tail.find('#');
    if (hash != std::string::npos) tail.resize(hash);
    size_t q = tail.find('?');
    next.path = base + tail.substr(0, q);
    next.query = q == std::string::npos ? std::string() : tail.substr(q + 1);
    return true;
}

bool sameOrigin(const signaling::HttpUrl& a, const signaling::HttpUrl& b) {
    return a.secure == b.secure && a.port == b.port && lowerAscii(a.host) == lowerAscii(b.host);
}

std::string buildHttpRequest(const signaling::HttpUrl& url, const HttpRequest& req) {
    std::string out = req.method + " " + url.target() + " HTTP/1.1\r\n";
    if (!hasHeaderCI(req.headers, "host")) out += "Host: " + hostHeaderValue(url) + "\r\n";
    if (!hasHeaderCI(req.headers, "user-agent")) out += "User-Agent: wiistero\r\n";
    if (!hasHeaderCI(req.headers, "accept")) out += "Accept: */*\r\n";
    if (!hasHeaderCI(req.headers, "connection")) out += "Connection: close\r\n";
    bool needsBodyHeaders =
        !req.body.empty() || req.method == "POST" || req.method == "PUT" || req.method == "PATCH";
    if (needsBodyHeaders) {
        if (!hasHeaderCI(req.headers, "content-type")) out += "Content-Type: application/json\r\n";
        if (!hasHeaderCI(req.headers, "content-length"))
            out += "Content-Length: " + std::to_string(req.body.size()) + "\r\n";
    }
    for (const auto& kv : req.headers) out += kv.first + ": " + kv.second + "\r\n";
    out += "\r\n";
    out += req.body;
    return out;
}

HttpResponse errorResponse(std::string message) {
    HttpResponse r;
    r.ok = false;
    r.error = std::move(message);
    return r;
}

struct HttpJob : std::enable_shared_from_this<HttpJob> {
    std::weak_ptr<detail::Engine> engine;
    std::weak_ptr<detail::HttpCallbackQueue> queue;
    std::shared_ptr<std::atomic<bool>> cancelled;
    HttpCallback callback;
    HttpRequest req;
    TlsConfig tls;
    signaling::HttpUrl url;
    signaling::TlsConn conn;
    signaling::HttpResponseParser parser;
    std::string tx;
    uint64_t deadline = 0;
    uint64_t tickerId = 0;
    int redirects = 0;
    bool finished = false;

    void startAttempt() {
        conn.close();
        parser.reset();
        parser.setHeadRequest(req.method == "HEAD");
        parser.setMaxBodyBytes(req.maxBodyBytes);
        tx = buildHttpRequest(url, req);
        conn.start(url.host, url.port, url.secure, tls);
    }

    void complete(HttpResponse resp) {
        if (finished) return;
        finished = true;
        conn.close();
        if (auto eng = engine.lock()) {
            if (tickerId) {
                eng->removeTicker(tickerId);
                tickerId = 0;
            }
        }
        if (auto q = queue.lock()) q->push(cancelled, std::move(callback), std::move(resp));
        callback = nullptr;
    }

    void poll() {
        if (finished) return;
        if (cancelled->load()) {
            complete(errorResponse("cancelled"));
            return;
        }
        if (util::nowMs() >= deadline) {
            complete(errorResponse("request timed out"));
            return;
        }
        signaling::TlsConn::State st = conn.advance();
        if (st == signaling::TlsConn::State::Failed) {
            complete(errorResponse(conn.error().empty() ? "connection failed" : conn.error()));
            return;
        }
        if (st != signaling::TlsConn::State::Ready) return;

        bool lost = false;
        while (!tx.empty()) {
            int n = conn.write(reinterpret_cast<const uint8_t*>(tx.data()), tx.size());
            if (n == platform::kWouldBlock) break;
            if (n < 0) {
                lost = true;
                break;
            }
            tx.erase(0, static_cast<size_t>(n));
        }

        uint8_t buf[4096];
        for (int iter = 0; iter < 32 && !lost && !parser.complete(); iter++) {
            int n = conn.read(buf, sizeof buf);
            if (n == platform::kWouldBlock) break;
            if (n == 0) {
                parser.eof();
                lost = !parser.complete();
                break;
            }
            if (n < 0) {
                lost = true;
                break;
            }
            if (!parser.feed(buf, static_cast<size_t>(n))) {
                complete(errorResponse(parser.bodyTooLarge() ? "response body exceeded maxBodyBytes"
                                                             : "malformed HTTP response"));
                return;
            }
        }

        if (parser.complete()) {
            const int status = parser.head().status;
            const std::string location = parser.head().header("location");
            if (isRedirectStatus(status) && !location.empty() && redirects < req.maxRedirects) {
                signaling::HttpUrl next;
                if (!resolveRedirect(url, location, next)) {
                    complete(errorResponse("unusable redirect: " + location));
                    return;
                }
                if (!sameOrigin(url, next)) {
                    removeHeaderCI(req.headers, "authorization");
                    removeHeaderCI(req.headers, "cookie");
                }
                if (status == 303 || ((status == 301 || status == 302) && req.method == "POST")) {
                    req.method = "GET";
                    req.body.clear();
                    removeHeaderCI(req.headers, "content-type");
                    removeHeaderCI(req.headers, "content-length");
                }
                removeHeaderCI(req.headers, "host");
                url = std::move(next);
                redirects++;
                startAttempt();
                return;
            }
            HttpResponse resp;
            resp.ok = true;
            resp.status = status;
            resp.headers = parser.head().headers;
            resp.body = std::move(parser.body());
            complete(std::move(resp));
            return;
        }
        if (lost) {
            complete(errorResponse("connection lost"));
        }
    }
};

} // namespace

std::string HttpResponse::header(const std::string& name) const {
    auto it = headers.find(lowerAscii(name));
    return it == headers.end() ? std::string() : it->second;
}

HttpCancel httpRequest(Client& client, HttpRequest req, HttpCallback onDone) {
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    if (!client.isInitialized() || !client.engine_ || !client.httpQueue_) {
        if (onDone) onDone(errorResponse("client is not initialized"));
        return [] {};
    }

    auto failQueued = [&](std::string msg) -> HttpCancel {
        client.httpQueue_->push(cancelled, std::move(onDone), errorResponse(std::move(msg)));
        return [cancelled] { cancelled->store(true); };
    };

    if (!isValidToken(req.method)) return failQueued("invalid HTTP method");
    for (const auto& kv : req.headers) {
        if (!isValidToken(kv.first)) return failQueued("invalid HTTP header name");
        if (!isValidHeaderValue(kv.second)) return failQueued("invalid HTTP header value");
    }

    signaling::HttpUrl url;
    if (!signaling::parseHttpUrl(req.url, url)) return failQueued("invalid HTTP URL: " + req.url);

    if (req.timeoutMs == 0) req.timeoutMs = kDefaultTimeoutMs;
    if (req.maxBodyBytes == 0) req.maxBodyBytes = kDefaultMaxBodyBytes;
    if (req.maxRedirects < 0) req.maxRedirects = 0;

    auto job = std::make_shared<HttpJob>();
    job->engine = client.engine_;
    job->queue = client.httpQueue_;
    job->cancelled = cancelled;
    job->callback = std::move(onDone);
    job->tls = req.hasTlsOverride ? req.tls : client.config_.tls;
    job->req = std::move(req);
    job->url = std::move(url);
    job->deadline = util::nowMs() + job->req.timeoutMs;

    std::weak_ptr<detail::Engine> weakEngine = client.engine_;
    client.engine_->post([job] {
        if (job->cancelled->load()) return;
        if (auto eng = job->engine.lock()) {
            job->tickerId = eng->addTicker([job] { job->poll(); });
            job->startAttempt();
        }
    });

    std::weak_ptr<HttpJob> weakJob = job;
    return [cancelled, weakEngine, weakJob] {
        if (cancelled->exchange(true)) return;
        if (auto eng = weakEngine.lock()) {
            eng->post([weakJob] {
                if (auto j = weakJob.lock()) j->complete(errorResponse("cancelled"));
            });
        }
    };
}

} // namespace wiistero
