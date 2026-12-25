#include <atomic>
#include <chrono>
#include <cstdlib>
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

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using test_sock_t = SOCKET;
static constexpr test_sock_t kBadSock = INVALID_SOCKET;
static void testCloseSock(test_sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using test_sock_t = int;
static constexpr test_sock_t kBadSock = -1;
static void testCloseSock(test_sock_t s) { close(s); }
#endif

TEST(http_api_minimal_client_loopback) {
    WiisteroConfig cfg;
    cfg.appId = "unit-http";
    cfg.persistentIdentity = false;
    Client client(cfg);
    CHECK(client.initialize());

    // Bind an ephemeral loopback HTTP/1.1 test server.
    test_sock_t srv = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(srv != kBadSock);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0);
    socklen_t alen = sizeof addr;
    CHECK(getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &alen) == 0);
    const int port = ntohs(addr.sin_port);
    CHECK(listen(srv, 8) == 0);

    std::atomic<bool> stop{false};
    std::mutex srvMutex;
    std::vector<std::string> seenRequests;
    std::thread serverThread([&] {
        while (!stop.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(srv, &rfds);
            timeval tv{0, 50000};
            if (select(static_cast<int>(srv) + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
            test_sock_t c = accept(srv, nullptr, nullptr);
            if (c == kBadSock) continue;
            std::string raw;
            char buf[2048];
            for (;;) {
                int n = static_cast<int>(recv(c, buf, sizeof buf, 0));
                if (n <= 0) break;
                raw.append(buf, static_cast<size_t>(n));
                size_t hdrEnd = raw.find("\r\n\r\n");
                if (hdrEnd != std::string::npos) {
                    size_t clPos = raw.find("Content-Length: ");
                    size_t wantBody = 0;
                    if (clPos != std::string::npos && clPos < hdrEnd)
                        wantBody = static_cast<size_t>(std::strtoul(raw.c_str() + clPos + 16, nullptr, 10));
                    if (raw.size() >= hdrEnd + 4 + wantBody) break;
                }
            }
            {
                std::lock_guard<std::mutex> lock(srvMutex);
                seenRequests.push_back(raw);
            }
            std::string resp;
            if (raw.compare(0, 11, "GET /hello ") == 0) {
                resp = "HTTP/1.1 200 OK\r\nX-Custom: ok-val\r\nContent-Length: 5\r\n\r\nworld";
            } else if (raw.compare(0, 10, "POST /echo") == 0) {
                size_t bodyPos = raw.find("\r\n\r\n");
                std::string body = bodyPos == std::string::npos ? "" : raw.substr(bodyPos + 4);
                resp = "HTTP/1.1 201 Created\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            } else if (raw.compare(0, 11, "HEAD /check") == 0) {
                resp = "HTTP/1.1 200 OK\r\nContent-Length: 99999\r\nX-Head: yes\r\n\r\n";
            } else if (raw.compare(0, 11, "POST /redir") == 0) {
                resp = "HTTP/1.1 303 See Other\r\nLocation: /hello\r\nContent-Length: 0\r\n\r\n";
            } else if (raw.compare(0, 10, "GET /redir") == 0) {
                resp = "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:" + std::to_string(port) +
                       "/hello\r\nContent-Length: 0\r\n\r\n";
            } else if (raw.compare(0, 9, "GET /big ") == 0) {
                resp = "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n" + std::string(100, 'x');
            } else if (raw.compare(0, 10, "GET /slow ") == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                resp = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi";
            } else {
                resp = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
            }
            send(c, resp.data(), static_cast<int>(resp.size()), 0);
            testCloseSock(c);
        }
    });

    auto waitFor = [&](std::atomic<bool>& flag) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!flag.load() && std::chrono::steady_clock::now() < deadline) {
            client.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        client.update();
    };

    const std::string base = "http://127.0.0.1:" + std::to_string(port);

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

    // 4. 303 redirect converts POST to GET; maxRedirects = 0 returns 302 directly.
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

    // 6. Invalid header value (CRLF injection) and bad URL fail cleanly.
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

    // Verify custom header arrived on the first request.
    {
        std::lock_guard<std::mutex> lock(srvMutex);
        CHECK(!seenRequests.empty() && seenRequests[0].find("X-Game: arena\r\n") != std::string::npos);
    }

    stop = true;
    serverThread.join();
    testCloseSock(srv);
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
