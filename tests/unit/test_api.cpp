#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include "test.hpp"
#include "webrtc/webrtc_backend.hpp"
#include "wiistero/wiistero.hpp"

using namespace wiistero;
using namespace wiistero::patterns;

// ------------------------------------------------------------------------------ patterns

TEST(host_election_is_deterministic) {
    HostElection a("peerB"), b("peerC");
    std::vector<std::string> hostsA;
    a.onHostChanged = [&](const std::string& h) { hostsA.push_back(h); };
    a.peerJoined("peerC");
    a.peerJoined("peerA");
    b.peerJoined("peerA");
    b.peerJoined("peerB");
    CHECK_EQ(a.host(), std::string("peerA"));
    CHECK_EQ(a.host(), b.host());
    CHECK(!a.isHost());
    a.peerLeft("peerA"); // host migration
    CHECK_EQ(a.host(), std::string("peerB"));
    CHECK(a.isHost());
    CHECK(!hostsA.empty() && hostsA.back() == "peerB");
    HostElection e("z", HostElection::Rule::EarliestJoined);
    e.peerJoined("a");
    CHECK_EQ(e.host(), std::string("z")); // self joined first
}

TEST(relay_fallback_forwards_through_direct_peers) {
    // A <-> B <-> C ; A and C are not directly connected.
    struct Node {
        std::unique_ptr<RelayFallback> rf;
        std::vector<std::string> got;
    };
    std::map<std::string, Node> nodes;
    int counter = 0;
    std::vector<std::pair<std::string, std::pair<std::string, Json>>> wire; // (dest, (via, env))
    auto make = [&](const std::string& id) {
        nodes[id].rf = std::make_unique<RelayFallback>(
            id, [&, id](const std::string& to, const Json& env) { wire.push_back({to, {id, env}}); },
            [&] { return "m" + std::to_string(counter++); });
        nodes[id].rf->onDeliver = [&, id](const std::string& from, const std::string& type, const Json& data) {
            nodes[id].got.push_back(from + ":" + type + ":" + data.dump());
        };
    };
    make("A"); make("B"); make("C");
    nodes["A"].rf->directPeerJoined("B");
    nodes["B"].rf->directPeerJoined("A");
    nodes["B"].rf->directPeerJoined("C");
    nodes["C"].rf->directPeerJoined("B");
    auto pump = [&] {
        for (int i = 0; i < 20 && !wire.empty(); i++) {
            auto batch = wire;
            wire.clear();
            for (auto& w : batch) nodes[w.first].rf->receive(w.second.first, w.second.second);
        }
    };
    CHECK(nodes["A"].rf->send("C", "hello", Json("x")));
    pump();
    CHECK_EQ(nodes["C"].got.size(), size_t(1));
    CHECK_EQ(nodes["C"].got[0], std::string("A:hello:\"x\""));
    CHECK(nodes["A"].got.empty() && nodes["B"].got.empty());
    // duplicate envelope is ignored
    Json env = Json::object();
    env.set("id", "dup"); env.set("ttl", 3); env.set("from", "A"); env.set("to", "C"); env.set("type", "t"); env.set("data", 1);
    nodes["C"].rf->receive("B", env);
    nodes["C"].rf->receive("B", env);
    CHECK_EQ(nodes["C"].got.size(), size_t(2));
    // ttl exhaustion
    Json dead = env;
    dead.set("id", "ttl1"); dead.set("ttl", 1); dead.set("to", "Z");
    wire.clear();
    nodes["B"].rf->receive("A", dead);
    CHECK(wire.empty());
    // nobody connected: cannot send
    RelayFallback lonely("L", [](const std::string&, const Json&) {}, [] { return std::string("id"); });
    CHECK(!lonely.send("Q", "t", Json(1)));
}

TEST(heartbeat_detects_stale_peers) {
    uint64_t now = 0;
    std::set<std::string> responsive = {"good"};
    PeerHeartbeat hb(
        [&](const std::string& id, uint32_t, std::function<void(bool, uint32_t)> done) { done(responsive.count(id) > 0, 42); },
        [&] { return now; });
    std::vector<std::string> stale;
    hb.onStale = [&](const std::string& id) { stale.push_back(id); };
    hb.addPeer("good");
    hb.addPeer("bad");
    for (now = 0; now <= 13000; now += 500) hb.update();
    CHECK_EQ(stale.size(), size_t(1));
    CHECK_EQ(stale[0], std::string("bad"));
    CHECK(hb.rtt("good").has_value() && *hb.rtt("good") == 42);
}

// ---------------------------------------------------------------------------- configuration

TEST(ice_server_resolution_matches_spec) {
    IceConfig c;
    CHECK_EQ(webrtc::resolveIceServers(c).size(), size_t(4));
    IceServer turn;
    turn.urls = {"turn:turn.example.com:3478", "turns:turn.example.com:5349"};
    turn.username = "u";
    turn.credential = "p";
    c.additionalServers.push_back(turn);
    auto s = webrtc::resolveIceServers(c);
    CHECK_EQ(s.size(), size_t(5));
    CHECK_EQ(s[4].username, std::string("u"));
    CHECK_EQ(s[0].urls[0], std::string("stun:stun.l.google.com:19302"));
    CHECK_EQ(s[3].urls[0], std::string("stun:stun.cloudflare.com:3478"));
    c.useDefaultServers = false;
    CHECK_EQ(webrtc::resolveIceServers(c).size(), size_t(1));
}

TEST(identity_persists_and_exports_trystero_format) {
    std::string path = "wiistero-test-identity.key";
    std::remove(path.c_str());
    std::string first, exported;
    {
        WiisteroConfig cfg;
        cfg.appId = "unit";
        cfg.identityPath = path;
        Client c(cfg);
        CHECK(c.initialize());
        first = c.userId();
        exported = c.exportIdentity();
        CHECK_EQ(first.size(), size_t(22));
        CHECK(exported.rfind("trystero_uk_", 0) == 0);
    }
    {
        WiisteroConfig cfg;
        cfg.appId = "unit";
        cfg.identityPath = path;
        Client c(cfg);
        CHECK(c.initialize());
        CHECK_EQ(c.userId(), first);
    }
    {
        WiisteroConfig cfg;
        cfg.appId = "unit";
        cfg.identityKey = exported; // import a key exported elsewhere
        Client c(cfg);
        CHECK(c.initialize());
        CHECK_EQ(c.userId(), first);
    }
    {
        WiisteroConfig cfg; // ephemeral by default: a fresh user each run
        cfg.appId = "unit";
        cfg.persistentIdentity = false;
        Client c1(cfg), c2(cfg);
        CHECK(c1.initialize() && c2.initialize());
        CHECK(c1.userId() != c2.userId());
    }
    {
        WiisteroConfig cfg;
        cfg.appId = "unit";
        cfg.identityKey = "garbage";
        Client c(cfg);
        CHECK(!c.initialize());
    }
    std::remove(path.c_str());
}

// ------------------------------------------------------------------------------- public API

TEST(room_api_validation_and_unreachable_relays) {
    WiisteroConfig cfg;
    cfg.appId = "unit-api";
    cfg.relay.urls = {"ws://127.0.0.1:1"}; // nothing listens here
    cfg.relay.warnOnRelayFailure = false;
    cfg.persistentIdentity = false;
    Client client(cfg);
    CHECK(client.initialize());
    Room room(client);
    CHECK(!room.join("")); // empty room id
    std::atomic<int> relayFailed{0};
    room.onError([&](const ErrorInfo& e) {
        if (e.code == "relay-failed") relayFailed++;
    });
    CHECK(room.join("r1"));
    CHECK(!room.join("r1")); // already joined
    Room dup(client);
    CHECK(!dup.join("r1")); // same appId + roomId twice
    CHECK(room.isConnected());
    CHECK_EQ(room.getPeerId().size(), size_t(20));
    CHECK_EQ(room.getUserId().size(), size_t(22));
    CHECK(room.getPeers().empty());

    Action a = room.makeAction("chat");
    CHECK(a.valid());
    CHECK(room.makeAction("chat").name() == "chat");
    CHECK(!room.makeAction("").valid());
    CHECK(!room.makeAction("@_reserved").valid());
    CHECK(!room.makeAction(std::string(33, 'x')).valid());
    CHECK(!room.makeRequestAction("chat").valid()); // name already used by a message action
    CHECK(room.makeRequestAction("rpc").valid());
    CHECK(a.send("nobody listening")); // broadcast to nobody is fine

    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (relayFailed == 0 && std::chrono::steady_clock::now() < deadline) {
        client.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(relayFailed.load() >= 1); // Trystero's "relay-failed" error code

    Status pingStatus;
    bool pinged = false;
    room.ping("AAAAAAAAAAAAAAAAAAAA", [&](const Status& s, uint32_t) { pingStatus = s; pinged = true; });
    for (int i = 0; i < 100 && !pinged; i++) {
        client.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(pinged && !pingStatus.ok && pingStatus.kind == ErrorKind::Disconnected);

    room.leave();
    room.leave(); // idempotent
    CHECK(!room.isConnected());
    CHECK(!a.send("after leave"));
    CHECK(room.join("r1")); // can rejoin after leaving
    room.leave();
    client.shutdown();
}

TEST(offers_take_the_dtls_client_role) {
    using webrtc::applyDtlsRole;
    const std::string offer = "v=0\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=setup:actpass\r\na=mid:0\r\n";
    const std::string answer = "v=0\r\na=setup:active\r\n";
    CHECK(applyDtlsRole(offer, true, DtlsRole::Client).find("a=setup:active\r\na=mid:0") != std::string::npos);
    CHECK(applyDtlsRole(offer, true, DtlsRole::Client).find("actpass") == std::string::npos);
    CHECK(applyDtlsRole(offer, true, DtlsRole::Standard) == offer);
    CHECK(applyDtlsRole("v=0\r\na=setup:actpass\r\n", false, DtlsRole::Client) == "v=0\r\na=setup:actpass\r\n");
    CHECK(applyDtlsRole(answer, false, DtlsRole::Client) == answer);
}

TEST(one_client_serves_both_strategies_with_their_own_relays) {
    WiisteroConfig cfg;
    cfg.appId = "unit-switch";
    cfg.strategy = SignalingStrategy::Nostr;
    cfg.relay.urls = {"ws://127.0.0.1:1"};
    cfg.relay.warnOnRelayFailure = false;
    cfg.persistentIdentity = false;
    Client client(cfg);
    CHECK(client.initialize());

    auto relayUrlsSeen = [&](const std::string& roomId) {
        auto room = client.joinRoom(roomId);
        std::set<std::string> urls;
        if (!room) return urls;
        room->onRelayState([&](const RelayStateEvent& e) { urls.insert(e.url); });
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (std::chrono::steady_clock::now() < deadline) {
            client.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        room->leave();
        return urls;
    };

    CHECK(relayUrlsSeen("r1") == std::set<std::string>{"ws://127.0.0.1:1"});
    client.setStrategy(SignalingStrategy::MQTT, {"ws://127.0.0.1:2"});
    CHECK(client.config().strategy == SignalingStrategy::MQTT);
    CHECK(relayUrlsSeen("r1") == std::set<std::string>{"ws://127.0.0.1:2"});
    client.setRelayUrls({"ws://127.0.0.1:3"});
    CHECK(relayUrlsSeen("r1") == std::set<std::string>{"ws://127.0.0.1:3"});
    client.shutdown();
}
