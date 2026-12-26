#include <cmath>

#include "protocol/action_wire.hpp"
#include "test.hpp"
#include "utils/util.hpp"
#include "wiistero/json.hpp"

using namespace wiistero;

TEST(json_stringify_matches_js) {
    Json o = Json::object();
    o.set("s", "a\"b\\c\n\t\x01\xC3\xA9");
    o.set("n", 1.5);
    o.set("i", 42);
    o.set("neg", -7);
    o.set("big", 1e21);
    o.set("small", 1e-7);
    o.set("t", true);
    o.set("z", nullptr);
    Json a = Json::array();
    a.push(1);
    a.push("x");
    o.set("a", a);
    CHECK_EQ(o.dump(), std::string("{\"s\":\"a\\\"b\\\\c\\n\\t\\u0001\xC3\xA9\",\"n\":1.5,\"i\":42,\"neg\":-7,"
                                   "\"big\":1e+21,\"small\":1e-7,\"t\":true,\"z\":null,\"a\":[1,\"x\"]}"));
}

TEST(json_parse) {
    Json j;
    CHECK(Json::parse("{\"a\":[1,2,{\"b\":\"\\u00e9\\ud83d\\ude00\"}],\"c\":-1.5e2}", j));
    CHECK_EQ(j.get("a").at(2).get("b").asString(), std::string("\xC3\xA9\xF0\x9F\x98\x80"));
    CHECK_EQ(j.get("c").asNumber(), -150.0);
    CHECK(!Json::parse("{\"a\":}", j));
    CHECK(!Json::parse("[1,2", j));
    CHECK(!Json::parse("{} x", j));
    std::string deep(200, '[');
    CHECK(!Json::parse(deep, j));
}

TEST(json_numbers_like_js) {
    Json j;
    const std::string nums = "[0,-7,153,-12.05,0.1,0.30000000000000004,33.333333333333336,123456.789,1e-7,1e+21,9007199254740992,2.5e-3]";
    CHECK(Json::parse(nums, j));
    CHECK_EQ(j.dump(), std::string("[0,-7,153,-12.05,0.1,0.30000000000000004,33.333333333333336,123456.789,1e-7,1e+21,"
                                   "9007199254740992,0.0025]"));
    CHECK(Json::parse("{\"a\":1,\"a\":{\"b\":2}}", j)); // duplicate keys: the last wins
    CHECK_EQ(j.dump(), std::string("{\"a\":{\"b\":2}}"));
}

TEST(base64url_canonical) {
    Bytes b;
    CHECK(util::fromBase64Url("AQID", b));
    CHECK_EQ(util::toBase64Url(b), std::string("AQID"));
    CHECK(!util::fromBase64Url("AQ==", b));
    CHECK(!util::fromBase64Url("AR", b)); // non-canonical trailing bits
    CHECK(!util::fromBase64Url("A", b));
}

TEST(http_date_parsing_and_clock_learning) {
    int64_t t = 0;
    CHECK(util::parseHttpDate("Tue, 15 Nov 1994 08:12:31 GMT", t));
    CHECK_EQ(t, int64_t(784887151));
    CHECK(util::parseHttpDate("Thu, 01 Jan 1970 00:00:00 GMT", t));
    CHECK_EQ(t, int64_t(0));
    CHECK(util::parseHttpDate("Sat, 29 Feb 2020 23:59:59 GMT", t)); // leap day
    CHECK_EQ(t, int64_t(1583020799));
    CHECK(!util::parseHttpDate("not a date", t));
    CHECK(!util::parseHttpDate("Tue, 15 Foo 1994 08:12:31 GMT", t));

    // A console that stores local time (here 5 h behind UTC) is corrected from the server's Date.
    util::setClockOffset(0, false);
    int64_t server = util::systemUnixSeconds() + 5 * 3600;
    CHECK(util::learnClockFromServer(server));
    CHECK(std::llabs(util::clockOffset() - 5 * 3600) <= 1);
    CHECK(std::llabs(util::unixSeconds() - server) <= 1);
    CHECK(!util::learnClockFromServer(server + 1)); // 1 s of jitter is ignored
    CHECK(!util::learnClockFromServer(server - 10)); // a late (stale) sample can only be too small: ignored
    CHECK(util::learnClockFromServer(server + 10)); // a larger sample is closer to the truth: kept
    CHECK(!util::learnClockFromServer(1000));       // implausible dates are rejected
    util::setClockOffset(123, true);                // an explicit offset pins the correction
    CHECK(!util::learnClockFromServer(util::systemUnixSeconds() + 9999));
    CHECK_EQ(util::clockOffset(), int64_t(123));
    util::setClockOffset(0, false);
}

namespace {
// Two ActionWire instances joined back to back with a bounded "send buffer".
struct Link : protocol::WireTransport {
    protocol::ActionWire* remote = nullptr;
    std::string fromId;
    size_t buffered = 0;
    size_t maxBulk = 65536;
    std::vector<Bytes> pending;
    bool isOpen() const override { return true; }
    size_t bufferedAmount() const override { return buffered; }
    size_t maxBulkFrameBytes() const override { return maxBulk; }
    bool sendFrame(const Bytes& f) override {
        pending.push_back(f);
        buffered += f.size();
        return true;
    }
    void deliver() {
        auto frames = std::move(pending);
        pending.clear();
        buffered = 0;
        for (auto& f : frames) remote->handleData(fromId, f.data(), f.size());
    }
};

struct Pair {
    Link ab, ba;
    std::unique_ptr<protocol::ActionWire> a, b;
    std::vector<std::string> errors;
    Pair(uint64_t maxReceive = 1 << 20) {
        auto mk = [&](Link& out, uint64_t max) {
            protocol::ActionWire::Deps d;
            d.resolveTransport = [&out](const std::string&, bool) -> protocol::WireTransport* { return &out; };
            d.getPeerIds = [](bool) { return std::vector<std::string>{"peer"}; };
            d.canReceiveFromPeer = [](const std::string&, bool) { return true; };
            d.onPeerError = [this](const std::string&, const std::string& r, bool) { errors.push_back(r); };
            d.maxReceiveBytes = max;
            return std::make_unique<protocol::ActionWire>(d);
        };
        a = mk(ab, maxReceive);
        b = mk(ba, maxReceive);
        ab.remote = b.get();
        ab.fromId = "peer";
        ba.remote = a.get();
        ba.fromId = "peer";
    }
    void run(int iterations = 200) {
        for (int i = 0; i < iterations; i++) {
            a->tick();
            b->tick();
            ab.deliver();
            ba.deliver();
        }
    }
};
} // namespace

TEST(wire_bulk_loopback_and_progress) {
    Pair p;
    auto* ra = p.a->registerAction("blob");
    auto* rb = p.b->registerAction("blob");
    (void)ra;
    Bytes received;
    double lastProgress = 0;
    rb->receiver = [&](const std::string&, Payload&& pl, std::optional<Json>&&) { received = pl.bytes; };
    rb->onProgress = [&](const std::string&, const std::optional<Json>&, double pr) { lastProgress = pr; };
    p.b->registrationChanged("blob");
    Bytes big(300000);
    for (size_t i = 0; i < big.size(); i++) big[i] = static_cast<uint8_t>(i * 7);
    protocol::WireSend s;
    s.type = "blob";
    s.data = Payload::fromBinary(big);
    Status st;
    bool done = false;
    s.onComplete = [&](const Status& x) { st = x; done = true; };
    p.a->send(std::move(s));
    p.run();
    CHECK(done);
    CHECK(st.ok);
    CHECK(received == big);
    CHECK_EQ(lastProgress, 1.0);
    CHECK(p.errors.empty());
}

TEST(wire_prelistener_buffering_and_gate) {
    Pair p;
    p.a->registerAction("msg");
    auto* rb = p.b->registerAction("msg");
    for (int i = 0; i < 3; i++) {
        protocol::WireSend s;
        s.type = "msg";
        s.data = Payload::fromText("m" + std::to_string(i));
        p.a->send(std::move(s));
    }
    p.run(5);
    std::vector<std::string> got;
    rb->receiver = [&](const std::string&, Payload&& pl, std::optional<Json>&&) { got.push_back(pl.text); };
    p.b->registrationChanged("msg");
    CHECK_EQ(got.size(), size_t(3));
    CHECK_EQ(got[0], std::string("m0"));
    CHECK_EQ(got[2], std::string("m2"));

    rb->receiveGate = [](const protocol::WireMessage& m) { return m.size < 3; };
    protocol::WireSend s;
    s.type = "msg";
    s.data = Payload::fromText("toolong");
    p.a->send(std::move(s));
    p.run(5);
    CHECK_EQ(got.size(), size_t(3));
}

TEST(wire_payload_filter_drops_before_decoding) {
    Pair p;
    p.a->registerAction("msg");
    auto* rb = p.b->registerAction("msg");
    std::vector<std::string> got;
    rb->receiver = [&](const std::string&, Payload&& pl, std::optional<Json>&&) { got.push_back(pl.text); };
    rb->payloadFilter = [](const std::string&, const uint8_t* data, size_t len) { return len > 0 && data[0] == 'k'; };
    p.b->registrationChanged("msg");
    for (const char* text : {"drop", "keep"}) {
        protocol::WireSend s;
        s.type = "msg";
        s.data = Payload::fromText(text);
        p.a->send(std::move(s));
    }
    p.run(5);
    CHECK_EQ(got.size(), size_t(1));
    CHECK_EQ(got[0], std::string("keep"));
}

TEST(wire_bulk_rejected_by_gate_and_limits) {
    Pair p(1000);
    p.a->registerAction("big");
    auto* rb = p.b->registerAction("big");
    rb->receiver = [](const std::string&, Payload&&, std::optional<Json>&&) {};
    p.b->registrationChanged("big");
    protocol::WireSend s;
    s.type = "big";
    s.data = Payload::fromBinary(Bytes(50000, 1));
    Status st;
    bool done = false;
    s.onComplete = [&](const Status& x) { st = x; done = true; };
    p.a->send(std::move(s));
    p.run();
    CHECK(done);
    CHECK(!st.ok);
    CHECK(st.kind == ErrorKind::Rejected);
}

TEST(wire_invalid_frames_disconnect_peer) {
    Pair p;
    p.b->registerAction("x");
    Bytes bad = {2, 0};
    p.b->handleData("peer", bad.data(), bad.size());
    CHECK_EQ(p.errors.size(), size_t(1));
    p.errors.clear();
    p.b->clearPeer("peer", "");
    Bytes bad2 = {3, 0x30};
    bad2.resize(40, 0);
    p.b->handleData("peer", bad2.data(), bad2.size()); // format 3 is invalid
    CHECK_EQ(p.errors.size(), size_t(1));
}
