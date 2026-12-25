#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "signaling/tls_conn.hpp"
#include "wiistero/config.hpp"

namespace wiistero {
namespace signaling {

/// An http:// or https:// URL split into the pieces the HTTP clients need. `target` is path + query (always starts with '/').
struct HttpUrl {
    bool secure = false;
    std::string host;
    uint16_t port = 0;
    std::string path = "/";  ///< without the query
    std::string query;       ///< without the leading '?'
    std::string target() const { return query.empty() ? path : path + "?" + query; }
};
bool parseHttpUrl(const std::string& url, HttpUrl& out);

/// Percent-encodes everything except unreserved characters (RFC 3986).
std::string urlEncode(const std::string& s);

struct HttpHead {
    int status = 0;
    std::map<std::string, std::string> headers; ///< lower-case names
    std::string header(const std::string& name) const {
        auto it = headers.find(name);
        return it == headers.end() ? std::string() : it->second;
    }
};

/// Incremental HTTP/1.1 response parser: status line, headers, then a body that is Content-Length, chunked or delimited by
/// the connection closing. Decoded body bytes are appended to body() as they arrive, so a streaming response can be drained
/// while it is still in progress.
class HttpResponseParser {
public:
    void reset();
    /// When true, the response is treated as having no body (e.g. a HEAD request).
    void setHeadRequest(bool head) { expectNoBody_ = head; }
    /// Rejects responses whose decoded body exceeds `maxBytes` (0 = unlimited).
    void setMaxBodyBytes(size_t maxBytes) { maxBodyBytes_ = maxBytes; }
    /// Returns false on a malformed response (or when maxBodyBytes is exceeded).
    bool feed(const uint8_t* data, size_t len);
    /// The peer closed the connection: completes a close-delimited body.
    void eof();

    bool headDone() const { return headDone_; }
    bool complete() const { return state_ == State::Done; }
    bool failed() const { return state_ == State::Failed; }
    bool bodyTooLarge() const { return bodyTooLarge_; }
    /// True once any byte was received for this response.
    bool receivedAnything() const { return received_; }
    const HttpHead& head() const { return head_; }
    std::string& body() { return body_; }
    /// True when the server will close the connection after this response (Connection: close, or HTTP/1.0).
    bool connectionClose() const { return connectionClose_; }

private:
    enum class State { Head, Length, ChunkSize, ChunkData, ChunkEnd, Trailer, Close, Done, Failed };
    bool parseHead(const std::string& text);
    std::string buf_;
    std::string body_;
    HttpHead head_;
    State state_ = State::Head;
    bool headDone_ = false;
    bool received_ = false;
    bool connectionClose_ = false;
    bool expectNoBody_ = false;
    bool bodyTooLarge_ = false;
    size_t maxBodyBytes_ = 0;
    uint64_t remaining_ = 0;
};

struct HttpResult {
    bool ok = false; ///< false: the request could not be completed (connection failure, timeout, malformed response)
    int status = 0;
    std::string location;
    std::string body;
    std::string error;
};

/// A client that sends HTTP requests one after another over a single keep-alive connection (a stale connection is replaced
/// transparently). Poll-driven like the WebSocket client: call poll() regularly from one thread.
class HttpRequester {
public:
    using Done = std::function<void(const HttpResult&)>;

    HttpRequester(HttpUrl target, TlsConfig tls);
    ~HttpRequester();

    /// Where requests go from now on (a redirect moved the service); an open connection to another host is dropped.
    void retarget(const HttpUrl& target);
    const HttpUrl& target() const { return target_; }

    /// Queues a request. `path` is the request target (path + query). Callbacks run from poll().
    void request(const std::string& method, const std::string& path, const std::string& body, Done done);
    void poll();
    /// Drops the connection and fails every queued request (without invoking its callback).
    void close();
    bool idle() const { return !cur_ && queue_.empty(); }
    size_t pending() const { return queue_.size() + (cur_ ? 1 : 0); }

private:
    struct Req {
        std::string method, path, body;
        Done done;
        bool retried = false;
    };
    void finish(HttpResult result);
    void startCurrent();

    HttpUrl target_;
    TlsConfig tls_;
    TlsConn conn_;
    std::deque<Req> queue_;
    std::unique_ptr<Req> cur_;
    HttpResponseParser parser_;
    std::string tx_;
    bool reusedConn_ = false;   ///< the current request went out on a connection that already served one
    bool servedOnConn_ = false; ///< the connection has completed a request
    uint64_t startedAt_ = 0;
};

/// A GET request whose response never ends: Server-Sent Events (Firebase's streaming REST API). Follows up to three redirects.
class HttpEventStream {
public:
    HttpEventStream(HttpUrl url, TlsConfig tls);
    ~HttpEventStream();

    /// Called for each event; `event` is the SSE event name ("message" when absent) and `data` the joined data lines.
    std::function<void(const std::string& event, const std::string& data)> onEvent;
    /// Called once when the stream ends or fails (after it has been opened successfully or not).
    std::function<void(const std::string& reason)> onClose;
    std::function<void()> onOpen;

    void open();
    void poll();
    void close();
    bool isOpen() const { return open_; }
    bool isActive() const { return active_; }
    /// The URL the stream currently talks to (after redirects).
    const HttpUrl& url() const { return url_; }

private:
    void fail(const std::string& reason);
    void feedBody();

    HttpUrl url_;
    TlsConfig tls_;
    TlsConn conn_;
    HttpResponseParser parser_;
    std::string tx_;
    bool active_ = false;
    bool open_ = false;
    int redirects_ = 0;
    uint64_t startedAt_ = 0;
    uint64_t lastDataAt_ = 0;
    std::string line_;
    std::string eventName_;
    std::string eventData_;
    bool hasData_ = false;
};

} // namespace signaling
} // namespace wiistero
