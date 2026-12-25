#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "signaling/http_client.hpp"
#include "test.hpp"
#include "wiistero/transports/custom.hpp"
#include "wiistero/wiistero.hpp"

using namespace wiistero;
using namespace wiistero::signaling;

// ---------------------------------------------------------------------------- HTTP pieces of the Firebase strategy

TEST(http_url_parsing) {
    HttpUrl u;
    CHECK(parseHttpUrl("https://db.firebaseio.com", u));
    CHECK(u.secure && u.host == "db.firebaseio.com" && u.port == 443 && u.path == "/" && u.query.empty());
    CHECK(parseHttpUrl("http://127.0.0.1:9000?ns=demo-test", u));
    CHECK(!u.secure && u.host == "127.0.0.1" && u.port == 9000 && u.path == "/" && u.query == "ns=demo-test");
    CHECK(parseHttpUrl("https://x.example/a/b.json?auth=t&x=1#frag", u));
    CHECK(u.path == "/a/b.json" && u.query == "auth=t&x=1" && u.target() == "/a/b.json?auth=t&x=1");
    CHECK(!parseHttpUrl("ftp://x.example", u));
    CHECK(!parseHttpUrl("https://user:pw@x.example", u));
    CHECK(!parseHttpUrl("https://x.example:99999", u));
    CHECK(!parseHttpUrl("https://", u));
    CHECK(urlEncode("a b&c=d~-_.") == "a%20b%26c%3Dd~-_.");
}

TEST(http_response_parser_handles_all_body_framings) {
    auto feedAll = [](HttpResponseParser& p, const std::string& s, size_t step) {
        bool ok = true;
        for (size_t i = 0; i < s.size(); i += step)
            ok = p.feed(reinterpret_cast<const uint8_t*>(s.data()) + i, std::min(step, s.size() - i)) && ok;
        return ok;
    };
    const std::string chunked =
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n7;ext=1\r\n, world\r\n0\r\nTrailer: x\r\n\r\n";
    for (size_t step : {size_t(1), size_t(3), size_t(1000)}) { // however the bytes are split
        HttpResponseParser p;
        CHECK(feedAll(p, chunked, step));
        CHECK(p.headDone() && p.complete() && p.head().status == 200);
        CHECK(p.body() == "hello, world");
        CHECK(!p.connectionClose());
    }
    {
        HttpResponseParser p;
        CHECK(feedAll(p, "HTTP/1.1 201 Created\r\nContent-Length: 4\r\nLocation: /x\r\n\r\nbody-extra", 5));
        CHECK(p.complete() && p.body() == "body" && p.head().header("location") == "/x");
    }
    {
        // No length: the body ends when the connection closes (the Firebase emulator does this for streams).
        HttpResponseParser p;
        CHECK(feedAll(p, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nevent: put\r\n", 4));
        CHECK(p.headDone() && !p.complete() && p.connectionClose());
        CHECK(p.body() == "event: put\r\n");
        p.eof();
        CHECK(p.complete());
    }
    {
        HttpResponseParser p; // an informational response is skipped
        CHECK(feedAll(p, "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 204 No Content\r\n\r\n", 7));
        CHECK(p.complete() && p.head().status == 204);
    }
    {
        HttpResponseParser p;
        CHECK(!feedAll(p, "garbage\r\n\r\n", 100));
        CHECK(p.failed());
        HttpResponseParser q;
        CHECK(!feedAll(q, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", 100));
    }
    {
        // HEAD responses carry Content-Length but no body.
        HttpResponseParser p;
        p.setHeadRequest(true);
        CHECK(feedAll(p, "HTTP/1.1 200 OK\r\nContent-Length: 12345\r\nX-Test: yes\r\n\r\n", 8));
        CHECK(p.headDone() && p.complete() && p.body().empty() && p.head().header("x-test") == "yes");
    }
    {
        // Response body cap rejects oversized Content-Length, chunked, and close-delimited bodies.
        HttpResponseParser p;
        p.setMaxBodyBytes(4);
        CHECK(!feedAll(p, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n12345", 100));
        CHECK(p.failed() && p.bodyTooLarge());

        HttpResponseParser q;
        q.setMaxBodyBytes(4);
        CHECK(!feedAll(q, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n", 100));
        CHECK(q.failed() && q.bodyTooLarge());

        HttpResponseParser r;
        r.setMaxBodyBytes(4);
        CHECK(!feedAll(r, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n12345", 100));
        CHECK(r.failed() && r.bodyTooLarge());
    }
}

#include "wiistero/spi/platform.h"

namespace {

struct FakeHttpConn {
    std::string host;
    uint16_t port = 0;
    std::string req;
    std::string resp;
    size_t respPos = 0;
    bool responded = false;
    bool delayResp = false;
    std::chrono::steady_clock::time_point readyAt;
};

struct FakeHttpPlatform {
    std::mutex mutex;
    std::map<intptr_t, FakeHttpConn> conns;
    intptr_t nextSock = 1;
    std::vector<std::string> seenRequests;
    std::vector<std::string> seenHosts;

    static FakeHttpPlatform& instance() {
        static FakeHttpPlatform p;
        return p;
    }

    static std::string buildResponse(const FakeHttpConn& c) {
        const std::string& raw = c.req;
        if (raw.compare(0, 11, "GET /hello ") == 0) {
            return "HTTP/1.1 200 OK\r\nX-Custom: ok-val\r\nContent-Length: 5\r\n\r\nworld";
        }
        if (raw.compare(0, 10, "POST /echo") == 0) {
            size_t bodyPos = raw.find("\r\n\r\n");
            std::string body = bodyPos == std::string::npos ? "" : raw.substr(bodyPos + 4);
            return "HTTP/1.1 201 Created\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        }
        if (raw.compare(0, 11, "HEAD /check") == 0) {
            return "HTTP/1.1 200 OK\r\nContent-Length: 99999\r\nX-Head: yes\r\n\r\n";
        }
        if (raw.compare(0, 11, "POST /redir") == 0) {
            return "HTTP/1.1 303 See Other\r\nLocation: /hello\r\nContent-Length: 0\r\n\r\n";
        }
        if (raw.compare(0, 10, "GET /redir") == 0) {
            return "HTTP/1.1 302 Found\r\nLocation: http://other.example/hello\r\nContent-Length: 0\r\n\r\n";
        }
        if (raw.compare(0, 9, "GET /big ") == 0) {
            return "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n" + std::string(100, 'x');
        }
        if (raw.compare(0, 10, "GET /slow ") == 0) {
            return "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi";
        }
        return "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
    }

    static int netInit() { return 1; }
    static void netShutdown() {}
    static int tcpConnect(const char* host, uint16_t port, uint32_t, intptr_t* sock, char*, size_t) {
        auto& self = instance();
        std::lock_guard<std::mutex> lock(self.mutex);
        intptr_t id = self.nextSock++;
        FakeHttpConn c;
        c.host = host ? host : "";
        c.port = port;
        self.conns.emplace(id, std::move(c));
        *sock = id;
        return 1;
    }
    static int sockSend(intptr_t sock, const uint8_t* data, size_t len) {
        auto& self = instance();
        std::lock_guard<std::mutex> lock(self.mutex);
        auto it = self.conns.find(sock);
        if (it == self.conns.end()) return WSP_SOCK_ERROR;
        auto& c = it->second;
        c.req.append(reinterpret_cast<const char*>(data), len);
        size_t hdrEnd = c.req.find("\r\n\r\n");
        if (!c.responded && hdrEnd != std::string::npos) {
            size_t clPos = c.req.find("Content-Length: ");
            size_t wantBody = 0;
            if (clPos != std::string::npos && clPos < hdrEnd)
                wantBody = static_cast<size_t>(std::strtoul(c.req.c_str() + clPos + 16, nullptr, 10));
            if (c.req.size() >= hdrEnd + 4 + wantBody) {
                self.seenRequests.push_back(c.req);
                self.seenHosts.push_back(c.host);
                c.resp = buildResponse(c);
                c.responded = true;
                if (c.req.compare(0, 10, "GET /slow ") == 0) {
                    c.delayResp = true;
                    c.readyAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
                }
            }
        }
        return static_cast<int>(len);
    }
    static int sockRecv(intptr_t sock, uint8_t* buf, size_t cap) {
        auto& self = instance();
        std::lock_guard<std::mutex> lock(self.mutex);
        auto it = self.conns.find(sock);
        if (it == self.conns.end()) return WSP_SOCK_ERROR;
        auto& c = it->second;
        if (!c.responded) return WSP_WOULD_BLOCK;
        if (c.delayResp && std::chrono::steady_clock::now() < c.readyAt) return WSP_WOULD_BLOCK;
        if (c.respPos >= c.resp.size()) return 0;
        size_t n = std::min(cap, c.resp.size() - c.respPos);
        std::memcpy(buf, c.resp.data() + c.respPos, n);
        c.respPos += n;
        return static_cast<int>(n);
    }
    static void sockClose(intptr_t sock) {
        auto& self = instance();
        std::lock_guard<std::mutex> lock(self.mutex);
        self.conns.erase(sock);
    }
    static void sleepMs(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

    struct ScopedInstall {
        ScopedInstall() {
            auto& self = instance();
            std::lock_guard<std::mutex> lock(self.mutex);
            self.conns.clear();
            self.seenRequests.clear();
            self.seenHosts.clear();
            static const wsp_platform table = {
                sizeof(wsp_platform), WSP_SPI_VERSION, 0, "fake-http", netInit, netShutdown, tcpConnect, sockSend,
                sockRecv,             sockClose,       nullptr, sleepMs, nullptr,
            };
            wsp_platform_register(&table);
        }
        ~ScopedInstall() { wsp_platform_register(nullptr); }
    };
};

} // namespace

TEST(http_api_minimal_client_loopback) {
    FakeHttpPlatform::ScopedInstall fakePlatform;
    WiisteroConfig cfg;
    cfg.appId = "unit-http";
    cfg.persistentIdentity = false;
    Client client(cfg);
    CHECK(client.initialize());

    auto waitFor = [&](std::atomic<bool>& flag) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!flag.load() && std::chrono::steady_clock::now() < deadline) {
            client.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        client.update();
    };

    const std::string base = "http://origin.example";

    // 1. GET with custom request header and case-insensitive response header lookup.
    {
        std::atomic<bool> done{false};
        HttpResponse got;
        HttpRequest req;
        req.url = base + "/hello";
        req.headers["X-Game"] = "arena";
        httpRequest(client, req, [&](const HttpResponse& r) {
            got = r;
            done = true;
        });
        waitFor(done);
        CHECK(done.load() && got.ok && got.status == 200 && got.body == "world");
        CHECK(got.header("X-Custom") == "ok-val");
        CHECK(got.header("x-custom") == "ok-val");
    }

    // 2. POST defaults Content-Type to application/json and sends body.
    {
        std::atomic<bool> done{false};
        HttpResponse got;
        HttpRequest req;
        req.url = base + "/echo";
        req.method = "POST";
        req.body = "{\"turn\":true}";
        httpRequest(client, req, [&](const HttpResponse& r) {
            got = r;
            done = true;
        });
        waitFor(done);
        CHECK(done.load() && got.ok && got.status == 201 && got.body == "{\"turn\":true}");
    }

    // 3. HEAD completes immediately despite Content-Length.
    {
        std::atomic<bool> done{false};
        HttpResponse got;
        HttpRequest req;
        req.url = base + "/check";
        req.method = "HEAD";
        httpRequest(client, req, [&](const HttpResponse& r) {
            got = r;
            done = true;
        });
        waitFor(done);
        CHECK(done.load() && got.ok && got.status == 200 && got.body.empty());
        CHECK(got.header("x-head") == "yes");
    }

    // 4. 303 redirect converts POST to GET; cross-origin 302 strips Authorization; maxRedirects = 0 returns 302.
    {
        std::atomic<bool> done{false};
        HttpResponse got;
        HttpRequest req;
        req.url = base + "/redir";
        req.method = "POST";
        req.body = "{}";
        httpRequest(client, req, [&](const HttpResponse& r) {
            got = r;
            done = true;
        });
        waitFor(done);
        CHECK(done.load() && got.ok && got.status == 200 && got.body == "world");

        std::atomic<bool> doneCross{false};
        HttpResponse gotCross;
        HttpRequest reqCross;
        reqCross.url = base + "/redir";
        reqCross.headers["Authorization"] = "Bearer secret";
        httpRequest(client, reqCross, [&](const HttpResponse& r) {
            gotCross = r;
            doneCross = true;
        });
        waitFor(doneCross);
        CHECK(doneCross.load() && gotCross.ok && gotCross.status == 200 && gotCross.body == "world");

        std::atomic<bool> done2{false};
        HttpResponse got2;
        HttpRequest req2;
        req2.url = base + "/redir";
        req2.maxRedirects = 0;
        httpRequest(client, req2, [&](const HttpResponse& r) {
            got2 = r;
            done2 = true;
        });
        waitFor(done2);
        CHECK(done2.load() && got2.ok && got2.status == 302);
    }

    // 5. maxBodyBytes rejects oversized responses.
    {
        std::atomic<bool> done{false};
        HttpResponse got;
        HttpRequest req;
        req.url = base + "/big";
        req.maxBodyBytes = 16;
        httpRequest(client, req, [&](const HttpResponse& r) {
            got = r;
            done = true;
        });
        waitFor(done);
        CHECK(done.load() && !got.ok && got.error.find("maxBodyBytes") != std::string::npos);
    }

    // 6. Invalid header value (CRLF injection) fails cleanly.
    {
        std::atomic<bool> done{false};
        HttpResponse got;
        HttpRequest req;
        req.url = base + "/hello";
        req.headers["X-Bad"] = "a\r\nX-Injected: 1";
        httpRequest(client, req, [&](const HttpResponse& r) {
            got = r;
            done = true;
        });
        waitFor(done);
        CHECK(done.load() && !got.ok);
    }

    // 7. Cancel suppresses callback.
    {
        std::atomic<bool> called{false};
        auto cancel = httpGet(client, base + "/slow", [&](const HttpResponse&) { called = true; });
        cancel();
        std::this_thread::sleep_for(std::chrono::milliseconds(220));
        client.update();
        CHECK(!called.load());
    }

    // Verify custom header arrived and cross-origin redirect stripped Authorization.
    {
        auto& fp = FakeHttpPlatform::instance();
        std::lock_guard<std::mutex> lock(fp.mutex);
        CHECK(!fp.seenRequests.empty() && fp.seenRequests[0].find("X-Game: arena\r\n") != std::string::npos);
        bool sawCrossOriginNoAuth = false;
        for (size_t i = 0; i < fp.seenHosts.size(); i++) {
            if (fp.seenHosts[i] == "other.example") {
                sawCrossOriginNoAuth = fp.seenRequests[i].find("Authorization:") == std::string::npos;
            }
        }
        CHECK(sawCrossOriginNoAuth);
    }

    client.shutdown();

    // Calling after shutdown invokes callback synchronously with ok == false.
    bool syncFailed = false;
    httpGet(client, base + "/hello", [&](const HttpResponse& r) { syncFailed = !r.ok; });
    CHECK(syncFailed);
}

// ---------------------------------------------------------------------------- custom strategy

namespace {

// A publish/subscribe bus inside the process: what a game's own backend would be.
struct Bus {
    std::mutex mutex;
    struct Sub {
        std::vector<std::string> topics;
        std::vector<std::pair<std::string, std::string>> inbox;
    };
    std::map<void*, Sub> subs;
    int publishes = 0;
};

class BusTransport : public TopicTransport {
public:
    explicit BusTransport(std::shared_ptr<Bus> bus) : bus_(std::move(bus)) {}
    ~BusTransport() override { close(); }

    void subscribe(const std::vector<std::string>& topics, Receive receive) override {
        receive_ = std::move(receive);
        std::lock_guard<std::mutex> lock(bus_->mutex);
        bus_->subs[this].topics = topics;
        ready_ = true;
    }
    void publish(const std::string& topic, const std::string& message, bool) override {
        std::lock_guard<std::mutex> lock(bus_->mutex);
        bus_->publishes++;
        for (auto& kv : bus_->subs) {
            if (kv.first == this) continue;
            for (auto& t : kv.second.topics)
                if (t == topic) kv.second.inbox.emplace_back(topic, message);
        }
    }
    void poll() override {
        std::vector<std::pair<std::string, std::string>> mine;
        {
            std::lock_guard<std::mutex> lock(bus_->mutex);
            auto it = bus_->subs.find(this);
            if (it != bus_->subs.end()) mine.swap(it->second.inbox);
        }
        for (auto& m : mine)
            if (receive_) receive_(m.first, m.second);
    }
    bool ready() const override { return ready_; }
    void close() override {
        std::lock_guard<std::mutex> lock(bus_->mutex);
        bus_->subs.erase(this);
        ready_ = false;
    }

private:
    std::shared_ptr<Bus> bus_;
    Receive receive_;
    bool ready_ = false;
};

} // namespace

TEST(custom_strategy_connects_two_clients_over_an_application_supplied_transport) {
    auto bus = std::make_shared<Bus>();
    auto makeClient = [&] {
        WiisteroConfig cfg;
        cfg.appId = "unit-custom";
        cfg.strategy = SignalingStrategy::Custom;
        cfg.relay.customFactory = [bus](const std::string&) { return std::make_unique<BusTransport>(bus); };
        cfg.ice.useDefaultServers = false; // loopback only: no STUN lookups
        return std::make_unique<Client>(cfg);
    };
    auto a = makeClient(), b = makeClient();
    CHECK(a->initialize() && b->initialize());
    auto ra = a->joinRoom("custom-room");
    auto rb = b->joinRoom("custom-room");
    CHECK(ra && rb);
    int joinedA = 0, joinedB = 0;
    auto subA = ra->onPeerJoin([&](const PeerEvent&) { joinedA++; });
    auto subB = rb->onPeerJoin([&](const PeerEvent&) { joinedB++; });
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while ((!joinedA || !joinedB) && std::chrono::steady_clock::now() < deadline) {
        a->update();
        b->update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_EQ(joinedA, 1);
    CHECK_EQ(joinedB, 1);
    CHECK_EQ(ra->getPeers().size(), size_t(1));
    {
        std::lock_guard<std::mutex> lock(bus->mutex);
        CHECK(bus->publishes > 2); // announcements plus the offer and the answer travelled over the bus
    }
    subA();
    subB();
    ra->leave();
    rb->leave();
    a->shutdown();
    b->shutdown();
}

TEST(custom_strategy_without_a_factory_reports_a_relay_failure) {
    WiisteroConfig cfg;
    cfg.appId = "unit-custom-missing";
    cfg.strategy = SignalingStrategy::Custom;
    Client client(cfg);
    CHECK(client.initialize());
    auto room = client.joinRoom("r");
    CHECK(room != nullptr);
    std::string code;
    auto sub = room->onError([&](const ErrorInfo& e) { code = e.code; });
    for (int i = 0; i < 100 && code.empty(); i++) {
        client.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_EQ(code, std::string("relay-failed"));
    sub();
    room->leave();
    client.shutdown();
}
