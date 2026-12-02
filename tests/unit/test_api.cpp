#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include "test.hpp"
#include "webrtc/webrtc_backend.hpp"
#include "wiistero/wiistero.hpp"

using namespace wiistero;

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

// RoomShared <-> RoomCore (and RoomShared <-> ActionCore / RequestCore) used to hold each other with shared_ptr, so a left room was never
// destroyed: every join/leave cycle kept the room, its relays, a copy of the TLS CA bundle and all registered handlers alive.
TEST(left_rooms_are_freed) {
    WiisteroConfig cfg;
    cfg.appId = "unit-leak";
    cfg.relay.urls = {"ws://127.0.0.1:1"};
    cfg.relay.warnOnRelayFailure = false;
    cfg.persistentIdentity = false;
    Client client(cfg);
    CHECK(client.initialize());

    auto token = std::make_shared<int>(0); // every handler below holds a copy; use_count()==1 means all of them were destroyed
    auto pump = [&](int ms) {
        for (int i = 0; i < ms / 10; i++) {
            client.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    };
    for (int i = 0; i < 3; i++) {
        {
            auto room = client.joinRoom("leak" + std::to_string(i));
            CHECK(room != nullptr);
            if (!room) continue;
            Action chat = room->makeAction("chat");
            chat.onMessage([token](const Payload&, const PeerContext&) {});
            RequestAction rpc = room->makeRequestAction("rpc");
            rpc.onRequest([token](const Payload&, const PeerContext&) { return std::optional<Payload>(); });
            room->onPeerJoin([token](const PeerEvent&) {});
            room->onError([token](const ErrorInfo&) {});
            pump(300);
            room->leave();
            pump(100);
        } // Room and the Action handles go out of scope here
        pump(100);
    }
    // The last reference to a left RoomCore is released on the engine thread; give it a moment.
    for (int i = 0; i < 100 && token.use_count() > 1; i++) pump(10);
    CHECK_EQ(token.use_count(), 1L);

    // A room that is destroyed without an explicit leave() is freed as well.
    {
        auto room = client.joinRoom("leak-dtor");
        CHECK(room != nullptr);
        if (room) {
            room->makeAction("chat").onMessage([token](const Payload&, const PeerContext&) {});
            pump(100);
        }
    }
    for (int i = 0; i < 100 && token.use_count() > 1; i++) pump(10);
    CHECK_EQ(token.use_count(), 1L);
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
