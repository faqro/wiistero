#include "signaling/http_client.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "platform/platform.hpp"
#include "utils/util.hpp"
#include "wiistero/log.hpp"

namespace wiistero {
namespace signaling {

namespace {
constexpr uint64_t kRequestTimeoutMs = 20000;
constexpr uint64_t kStreamOpenTimeoutMs = 20000;
constexpr uint64_t kStreamIdleTimeoutMs = 90000; // Firebase sends a keep-alive event about every 30 s
constexpr size_t kMaxHead = 65536;
constexpr int kMaxRedirects = 3;

std::string lowerCase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string hostHeader(const HttpUrl& u) {
    std::string h = u.host;
    if (u.port != (u.secure ? 443 : 80)) h += ":" + std::to_string(u.port);
    return h;
}

std::string buildRequest(const HttpUrl& u, const std::string& method, const std::string& target, const std::string& body,
                         bool stream) {
    std::string r = method + " " + target + " HTTP/1.1\r\nHost: " + hostHeader(u) + "\r\nUser-Agent: wiistero\r\n";
    if (stream) r += "Accept: text/event-stream\r\nCache-Control: no-cache\r\n";
    else r += "Accept: */*\r\n";
    r += "Connection: keep-alive\r\n";
    if (!body.empty() || method == "POST" || method == "PUT" || method == "PATCH")
        r += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    r += "\r\n";
    r += body;
    return r;
}
} // namespace

bool parseHttpUrl(const std::string& url, HttpUrl& out) {
    HttpUrl u;
    std::string rest;
    if (url.compare(0, 8, "https://") == 0) {
        u.secure = true;
        rest = url.substr(8);
    } else if (url.compare(0, 7, "http://") == 0) {
        rest = url.substr(7);
    } else {
        return false;
    }
    size_t hash = rest.find('#');
    if (hash != std::string::npos) rest.resize(hash);
    size_t slash = rest.find_first_of("/?");
    std::string authority = rest.substr(0, slash);
    std::string tail = slash == std::string::npos ? std::string() : rest.substr(slash);
    size_t q = tail.find('?');
    if (q != std::string::npos) {
        u.query = tail.substr(q + 1);
        tail.resize(q);
    }
    u.path = tail.empty() ? "/" : tail;
    if (authority.find('@') != std::string::npos) return false;
    size_t colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        u.host = authority.substr(0, colon);
        int port = std::atoi(authority.c_str() + colon + 1);
        if (port <= 0 || port > 65535) return false;
        u.port = static_cast<uint16_t>(port);
    } else {
        u.host = authority;
        u.port = u.secure ? 443 : 80;
    }
    if (u.host.empty()) return false;
    out = std::move(u);
    return true;
}

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

// ---------------------------------------------------------------- response parser

void HttpResponseParser::reset() {
    buf_.clear();
    body_.clear();
    head_ = HttpHead();
    state_ = State::Head;
    headDone_ = false;
    received_ = false;
    connectionClose_ = false;
    bodyTooLarge_ = false;
    remaining_ = 0;
}

bool HttpResponseParser::parseHead(const std::string& text) {
    size_t eol = text.find("\r\n");
    std::string status = text.substr(0, eol);
    if (status.compare(0, 5, "HTTP/") != 0) return false;
    size_t sp = status.find(' ');
    if (sp == std::string::npos) return false;
    head_ = HttpHead();
    head_.status = std::atoi(status.c_str() + sp + 1);
    if (head_.status < 100 || head_.status > 599) return false;
    bool http10 = status.compare(0, 8, "HTTP/1.0") == 0;
    size_t pos = eol;
    while (pos != std::string::npos && pos < text.size()) {
        pos += 2;
        size_t next = text.find("\r\n", pos);
        std::string line = text.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        pos = next;
        size_t c = line.find(':');
        if (c == std::string::npos) continue;
        head_.headers[lowerCase(trim(line.substr(0, c)))] = trim(line.substr(c + 1));
    }
    std::string conn = lowerCase(head_.header("connection"));
    connectionClose_ = conn.find("close") != std::string::npos || (http10 && conn.find("keep-alive") == std::string::npos);
    return true;
}

bool HttpResponseParser::feed(const uint8_t* d, size_t n) {
    if (state_ == State::Failed) return false;
    if (n) received_ = true;
    buf_.append(reinterpret_cast<const char*>(d), n);
    for (;;) {
        switch (state_) {
        case State::Head: {
            size_t end = buf_.find("\r\n\r\n");
            if (end == std::string::npos) {
                if (buf_.size() > kMaxHead) {
                    state_ = State::Failed;
                    return false;
                }
                return true;
            }
            if (!parseHead(buf_.substr(0, end))) {
                state_ = State::Failed;
                return false;
            }
            buf_.erase(0, end + 4);
            int st = head_.status;
            if (st >= 100 && st < 200 && st != 101) continue; // informational: the real response follows
            headDone_ = true;
            if (expectNoBody_ || st == 204 || st == 304) {
                state_ = State::Done;
                return true;
            }
            if (lowerCase(head_.header("transfer-encoding")).find("chunked") != std::string::npos) {
                state_ = State::ChunkSize;
            } else if (!head_.header("content-length").empty()) {
                remaining_ = std::strtoull(head_.header("content-length").c_str(), nullptr, 10);
                if (maxBodyBytes_ > 0 && remaining_ > maxBodyBytes_) {
                    bodyTooLarge_ = true;
                    state_ = State::Failed;
                    return false;
                }
                state_ = remaining_ ? State::Length : State::Done;
                if (state_ == State::Done) return true;
            } else {
                state_ = State::Close;
            }
            continue;
        }
        case State::Length: {
            size_t take = static_cast<size_t>(std::min<uint64_t>(remaining_, buf_.size()));
            if (maxBodyBytes_ > 0 && take > maxBodyBytes_ - body_.size()) {
                bodyTooLarge_ = true;
                state_ = State::Failed;
                return false;
            }
            body_.append(buf_, 0, take);
            buf_.erase(0, take);
            remaining_ -= take;
            if (remaining_ == 0) state_ = State::Done;
            return true;
        }
        case State::Close:
            if (maxBodyBytes_ > 0 && buf_.size() > maxBodyBytes_ - body_.size()) {
                bodyTooLarge_ = true;
                state_ = State::Failed;
                return false;
            }
            body_ += buf_;
            buf_.clear();
            return true;
        case State::ChunkSize: {
            size_t eol = buf_.find("\r\n");
            if (eol == std::string::npos) {
                if (buf_.size() > 1024) {
                    state_ = State::Failed;
                    return false;
                }
                return true;
            }
            std::string line = buf_.substr(0, eol);
            size_t semi = line.find(';');
            if (semi != std::string::npos) line.resize(semi);
            line = trim(line);
            char* endp = nullptr;
            unsigned long long size = std::strtoull(line.c_str(), &endp, 16);
            if (line.empty() || endp == line.c_str() || *endp != '\0') {
                state_ = State::Failed;
                return false;
            }
            buf_.erase(0, eol + 2);
            if (size == 0) {
                state_ = State::Trailer;
            } else {
                if (maxBodyBytes_ > 0 && size > maxBodyBytes_ - body_.size()) {
                    bodyTooLarge_ = true;
                    state_ = State::Failed;
                    return false;
                }
                remaining_ = size;
                state_ = State::ChunkData;
            }
            continue;
        }
        case State::ChunkData: {
            size_t take = static_cast<size_t>(std::min<uint64_t>(remaining_, buf_.size()));
            body_.append(buf_, 0, take);
            buf_.erase(0, take);
            remaining_ -= take;
            if (remaining_ != 0) return true;
            state_ = State::ChunkEnd;
            continue;
        }
        case State::ChunkEnd:
            if (buf_.size() < 2) return true;
            if (buf_.compare(0, 2, "\r\n") != 0) {
                state_ = State::Failed;
                return false;
            }
            buf_.erase(0, 2);
            state_ = State::ChunkSize;
            continue;
        case State::Trailer: {
            size_t eol = buf_.find("\r\n");
            if (eol == std::string::npos) return true;
            bool blank = eol == 0;
            buf_.erase(0, eol + 2);
            if (blank) {
                state_ = State::Done;
                return true;
            }
            continue;
        }
        case State::Done:
            return true;
        case State::Failed:
            return false;
        }
    }
}

void HttpResponseParser::eof() {
    if (state_ == State::Close) state_ = State::Done;
}

// ---------------------------------------------------------------- requester

HttpRequester::HttpRequester(HttpUrl target, TlsConfig tls) : target_(std::move(target)), tls_(std::move(tls)) {}
HttpRequester::~HttpRequester() = default;

void HttpRequester::retarget(const HttpUrl& target) {
    if (target.host != target_.host || target.port != target_.port || target.secure != target_.secure) {
        conn_.close();
        servedOnConn_ = false;
    }
    target_ = target;
}

void HttpRequester::request(const std::string& method, const std::string& path, const std::string& body, Done done) {
    Req r;
    r.method = method;
    r.path = path;
    r.body = body;
    r.done = std::move(done);
    queue_.push_back(std::move(r));
}

void HttpRequester::close() {
    conn_.close();
    servedOnConn_ = false;
    queue_.clear();
    cur_.reset();
}

void HttpRequester::startCurrent() {
    parser_.reset();
    tx_ = buildRequest(target_, cur_->method, cur_->path, cur_->body, false);
    startedAt_ = util::nowMs();
    reusedConn_ = conn_.ready() && servedOnConn_;
}

void HttpRequester::finish(HttpResult result) {
    Done done = std::move(cur_->done);
    cur_.reset();
    if (done) done(result);
}

void HttpRequester::poll() {
    if (!cur_) {
        if (queue_.empty()) return;
        cur_ = std::make_unique<Req>(std::move(queue_.front()));
        queue_.pop_front();
        startCurrent();
    }
    auto fail = [&](const std::string& why) {
        conn_.close();
        servedOnConn_ = false;
        HttpResult r;
        r.error = why;
        finish(std::move(r));
    };
    if (util::elapsedMs(util::nowMs(), startedAt_) > kRequestTimeoutMs) {
        fail("request timed out");
        return;
    }
    if (conn_.state() == TlsConn::State::Idle || conn_.state() == TlsConn::State::Closed ||
        conn_.state() == TlsConn::State::Failed) {
        conn_.start(target_.host, target_.port, target_.secure, tls_);
        servedOnConn_ = false;
        reusedConn_ = false;
    }
    TlsConn::State st = conn_.advance();
    if (st == TlsConn::State::Failed) {
        fail(conn_.error());
        return;
    }
    if (st != TlsConn::State::Ready) return;

    bool lost = false;
    while (!tx_.empty()) {
        int n = conn_.write(reinterpret_cast<const uint8_t*>(tx_.data()), tx_.size());
        if (n == platform::kWouldBlock) break;
        if (n < 0) {
            lost = true;
            break;
        }
        tx_.erase(0, static_cast<size_t>(n));
    }
    uint8_t buf[4096];
    for (int iter = 0; iter < 32 && !lost && !parser_.complete(); iter++) {
        int n = conn_.read(buf, sizeof buf);
        if (n == platform::kWouldBlock) break;
        if (n == 0) {
            parser_.eof();
            lost = !parser_.complete();
            break;
        }
        if (n < 0) {
            lost = true;
            break;
        }
        if (!parser_.feed(buf, static_cast<size_t>(n))) {
            fail("malformed HTTP response");
            return;
        }
    }
    if (parser_.complete()) {
        HttpResult r;
        r.ok = true;
        r.status = parser_.head().status;
        r.location = parser_.head().header("location");
        r.body = std::move(parser_.body());
        bool close = parser_.connectionClose();
        if (close) {
            conn_.close();
            servedOnConn_ = false;
        } else {
            servedOnConn_ = true;
        }
        finish(std::move(r));
        return;
    }
    if (lost) {
        conn_.close();
        servedOnConn_ = false;
        if (reusedConn_ && !cur_->retried && !parser_.receivedAnything()) {
            // The server dropped an idle keep-alive connection: send the request again on a new one.
            cur_->retried = true;
            startCurrent();
            reusedConn_ = false;
            return;
        }
        HttpResult r;
        r.error = "connection lost";
        finish(std::move(r));
    }
}

// ---------------------------------------------------------------- event stream

HttpEventStream::HttpEventStream(HttpUrl url, TlsConfig tls) : url_(std::move(url)), tls_(std::move(tls)) {}
HttpEventStream::~HttpEventStream() = default;

void HttpEventStream::open() {
    conn_.close();
    parser_.reset();
    tx_ = buildRequest(url_, "GET", url_.target(), "", true);
    line_.clear();
    eventName_.clear();
    eventData_.clear();
    hasData_ = false;
    active_ = true;
    open_ = false;
    startedAt_ = util::nowMs();
    lastDataAt_ = startedAt_;
    conn_.start(url_.host, url_.port, url_.secure, tls_);
}

void HttpEventStream::close() {
    active_ = false;
    open_ = false;
    conn_.close();
}

void HttpEventStream::fail(const std::string& reason) {
    bool wasActive = active_;
    active_ = false;
    open_ = false;
    conn_.close();
    if (wasActive && onClose) onClose(reason);
}

void HttpEventStream::feedBody() {
    std::string& body = parser_.body();
    if (body.empty()) return;
    for (char c : body) {
        if (c == '\n') {
            if (!line_.empty() && line_.back() == '\r') line_.pop_back();
            if (line_.empty()) {
                if (hasData_ && onEvent) onEvent(eventName_.empty() ? "message" : eventName_, eventData_);
                eventName_.clear();
                eventData_.clear();
                hasData_ = false;
            } else if (line_[0] != ':') {
                size_t colon = line_.find(':');
                std::string field = line_.substr(0, colon);
                std::string value = colon == std::string::npos ? std::string() : line_.substr(colon + 1);
                if (!value.empty() && value[0] == ' ') value.erase(0, 1);
                if (field == "event") {
                    eventName_ = value;
                } else if (field == "data") {
                    if (hasData_) eventData_ += "\n";
                    eventData_ += value;
                    hasData_ = true;
                }
            }
            line_.clear();
        } else {
            line_.push_back(c);
            if (line_.size() > 4 * 1024 * 1024) {
                body.clear();
                fail("event too large");
                return;
            }
        }
        if (!active_) return;
    }
    body.clear();
}

void HttpEventStream::poll() {
    if (!active_) return;
    uint64_t now = util::nowMs();
    if (!open_ && util::elapsedMs(now, startedAt_) > kStreamOpenTimeoutMs) {
        fail("stream request timed out");
        return;
    }
    if (open_ && util::elapsedMs(now, lastDataAt_) > kStreamIdleTimeoutMs) {
        fail("stream went silent");
        return;
    }
    TlsConn::State st = conn_.advance();
    if (st == TlsConn::State::Failed) {
        fail(conn_.error());
        return;
    }
    if (st != TlsConn::State::Ready) return;
    while (!tx_.empty()) {
        int n = conn_.write(reinterpret_cast<const uint8_t*>(tx_.data()), tx_.size());
        if (n == platform::kWouldBlock) break;
        if (n < 0) {
            fail("socket write failed");
            return;
        }
        tx_.erase(0, static_cast<size_t>(n));
    }
    uint8_t buf[4096];
    for (int iter = 0; iter < 32 && active_; iter++) {
        int n = conn_.read(buf, sizeof buf);
        if (n == platform::kWouldBlock) break;
        if (n == 0) {
            parser_.eof();
            if (parser_.headDone()) feedBody();
            fail("stream closed by the server");
            return;
        }
        if (n < 0) {
            fail("socket read failed");
            return;
        }
        lastDataAt_ = util::nowMs();
        if (!parser_.feed(buf, static_cast<size_t>(n))) {
            fail("malformed HTTP response");
            return;
        }
        if (parser_.headDone() && !open_) {
            int status = parser_.head().status;
            if (status >= 300 && status < 400 && !parser_.head().header("location").empty()) {
                HttpUrl next;
                std::string location = parser_.head().header("location");
                if (location[0] == '/') {
                    // Relative redirect: same host.
                    next = url_;
                    size_t q = location.find('?');
                    next.path = location.substr(0, q);
                    next.query = q == std::string::npos ? std::string() : location.substr(q + 1);
                } else if (!parseHttpUrl(location, next)) {
                    fail("unusable redirect: " + location);
                    return;
                }
                if (++redirects_ > kMaxRedirects) {
                    fail("too many redirects");
                    return;
                }
                url_ = next;
                WLOG_DEBUG("stream redirected to %s", url_.host.c_str());
                open();
                active_ = true;
                return;
            }
            if (status != 200) {
                std::string snippet = parser_.body().substr(0, 200);
                fail("HTTP " + std::to_string(status) + (snippet.empty() ? "" : ": " + snippet));
                return;
            }
            open_ = true;
            redirects_ = 0;
            if (onOpen) onOpen();
            if (!active_) return;
        }
        if (open_) {
            feedBody();
            if (!active_) return;
        }
    }
}

} // namespace signaling
} // namespace wiistero
