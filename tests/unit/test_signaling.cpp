#include <chrono>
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
