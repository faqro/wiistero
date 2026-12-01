// Golden-fixture tests: every expectation here was produced by the real Trystero 0.27.0 packages
// (see tests/fixtures/generate.mjs).
#include <cstdio>
#include <fstream>
#include <sstream>

#include "crypto/crypto.hpp"
#include "protocol/action_wire.hpp"
#include "protocol/handshake.hpp"
#include "protocol/trystero.hpp"
#include "test.hpp"
#include "utils/util.hpp"
#include "wiistero/config.hpp"
#include "wiistero/identity.hpp"

using namespace wiistero;

namespace {
const Json& fixtures() {
    static Json j;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        std::ifstream f(std::string(WIISTERO_FIXTURE_DIR) + "/trystero-0.27.0.json", std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        std::string err;
        if (!Json::parse(ss.str(), j, &err, 200)) std::printf("fixture parse error: %s\n", err.c_str());
    }
    return j;
}

Bytes hexBytes(const std::string& h) {
    Bytes b;
    util::fromHex(h, b);
    return b;
}
} // namespace

TEST(fixtures_loaded) {
    CHECK_EQ(fixtures().get("source").get("version").asString(), std::string("0.27.0"));
}

TEST(topics_match_trystero) {
    for (const auto& c : fixtures().get("topics").items()) {
        std::string app = c.get("appId").asString(), room = c.get("roomId").asString();
        CHECK_EQ(protocol::rootTopicPlain(app, room), c.get("rootPlain").asString());
        CHECK_EQ(protocol::rootTopic(app, room), c.get("root").asString());
        CHECK_EQ(protocol::peerTopic(app, room, c.get("peerId").asString()), c.get("peer").asString());
    }
}

TEST(signal_decrypt_matches_trystero) {
    for (const auto& c : fixtures().get("encryption").items()) {
        std::string password = c.get("password").asString();
        Bytes key = protocol::deriveRoomKey(password, c.get("appId").asString(), c.get("roomId").asString());
        CHECK_EQ(key.size(), size_t(32));
        std::string plain;
        std::string aad = protocol::signalAad(c.get("type").asString(), c.get("peerId").asString(),
                                              c.get("offerId").asString());
        CHECK_EQ(aad, c.get("aad").asString());
        CHECK(protocol::decryptSignal(key, c.get("ciphertext").asString(), aad, plain));
        CHECK_EQ(plain, c.get("plaintext").asString());
        // Wrong AAD must fail authentication.
        CHECK(!protocol::decryptSignal(key, c.get("ciphertext").asString(), aad + "x", plain));
        // Round trip with our own encrypt.
        std::string mine = protocol::encryptSignal(key, "round trip", aad);
        CHECK(protocol::decryptSignal(key, mine, aad, plain));
        CHECK_EQ(plain, std::string("round trip"));
    }
}

TEST(identity_matches_trystero) {
    const Json& id = fixtures().get("identity");
    Bytes x, y;
    CHECK(protocol::parseCompactPub(id.get("compactPub").asString(), x, y));
    CHECK_EQ(protocol::peerIdFromPub(id.get("compactPub").asString()), id.get("peerId").asString());
    CHECK_EQ(protocol::userIdFromPub(id.get("compactPub").asString()), id.get("userId").asString());
    Bytes payload = hexBytes(id.get("payloadHex").asString());
    Bytes sig = hexBytes(id.get("signatureHex").asString());
    CHECK(crypto::p256Verify(x, y, sig, payload.data(), payload.size()));
    payload.push_back(0);
    CHECK(!crypto::p256Verify(x, y, sig, payload.data(), payload.size()));

    // Trystero's exported user key imports here and yields the same userId and a re-export.
    auto user = UserIdentity::import(id.get("exportedKey").asString());
    CHECK(user != nullptr);
    if (user) {
        CHECK_EQ(user->userId(), id.get("userId").asString());
        CHECK_EQ(user->exportKey(), id.get("exportedKey").asString());
        Bytes msg = util::toBytes("sign me");
        Bytes s2 = user->sign(msg);
        CHECK_EQ(s2.size(), size_t(64));
        CHECK(crypto::p256Verify(x, y, s2, msg.data(), msg.size()));
    }
}

TEST(relay_selection_matches_trystero) {
    CHECK_EQ(defaultNostrRelays().size(), fixtures().get("defaults").get("nostr").size());
    for (size_t i = 0; i < defaultNostrRelays().size(); i++)
        CHECK_EQ(defaultNostrRelays()[i], fixtures().get("defaults").get("nostr").at(i).asString());
    for (size_t i = 0; i < defaultMqttBrokers().size(); i++)
        CHECK_EQ(defaultMqttBrokers()[i], fixtures().get("defaults").get("mqtt").at(i).asString());
    auto ice = defaultIceServers();
    CHECK_EQ(ice.size(), size_t(4));
    for (size_t i = 0; i < ice.size(); i++)
        CHECK_EQ(ice[i].urls[0], fixtures().get("defaults").get("ice").at(i).get("urls").asString());
    for (const auto& c : fixtures().get("relaySelection").items()) {
        std::string app = c.get("appId").asString();
        CHECK_EQ(static_cast<double>(util::hash32(app)), c.get("hash32").asNumber());
        auto shuffled = util::shuffleSeeded(defaultNostrRelays(), util::hash32(app));
        for (size_t i = 0; i < 5; i++) CHECK_EQ(shuffled[i], c.get("relays").at(i).asString());
    }
}

TEST(nostr_schnorr_and_kind) {
    const Json& n = fixtures().get("nostr");
    // topicToKind is FNV-1a over UTF-16 units, mod 10000 + 20000 (ASCII topics here).
    for (const auto& k : n.get("kinds").items()) {
        uint32_t h = 2166136261u;
        for (unsigned char c : k.get("topic").asString()) h = (h ^ c) * 16777619u;
        CHECK_EQ(static_cast<int>(h % 10000 + 20000), static_cast<int>(k.get("kind").asInt()));
    }
    const Json& s = n.get("schnorr");
    CHECK(crypto::schnorrVerify(hexBytes(s.get("pub").asString()), hexBytes(s.get("msg").asString()),
                                hexBytes(s.get("sig").asString())));
    crypto::SchnorrKey key;
    CHECK(crypto::schnorrKeygen(key));
    Bytes msg = crypto::sha256(std::string_view("event"));
    Bytes sig = crypto::schnorrSign(key, msg);
    CHECK_EQ(sig.size(), size_t(64));
    CHECK(crypto::schnorrVerify(key.pub, msg, sig));
    msg[0] ^= 1;
    CHECK(!crypto::schnorrVerify(key.pub, msg, sig));
}

namespace {
struct CaptureTransport : protocol::WireTransport {
    std::vector<Bytes> frames;
    size_t maxBulk = 16384;
    bool isOpen() const override { return true; }
    size_t bufferedAmount() const override { return 0; }
    size_t maxBulkFrameBytes() const override { return maxBulk; }
    bool sendFrame(const Bytes& f) override {
        frames.push_back(f);
        return true;
    }
};

std::string frameHex(const Bytes& b) { return util::toHex(b); }
} // namespace

TEST(action_frames_encode_like_trystero) {
    for (const auto& c : fixtures().get("frames").items()) {
        CaptureTransport t;
        t.maxBulk = static_cast<size_t>(c.get("maxBulk").asInt());
        protocol::ActionWire::Deps deps;
        deps.resolveTransport = [&](const std::string&, bool) -> protocol::WireTransport* { return &t; };
        deps.getPeerIds = [](bool) { return std::vector<std::string>{"peer"}; };
        deps.canReceiveFromPeer = [](const std::string&, bool) { return true; };
        deps.onPeerError = [](const std::string&, const std::string& r, bool) { std::printf("peer error %s\n", r.c_str()); };
        protocol::ActionWire wire(deps);
        CHECK(wire.registerAction("chat") != nullptr);

        protocol::WireSend req;
        req.type = "chat";
        std::string kind = c.get("kind").asString();
        if (kind == "text") req.data = Payload::fromText(c.get("data").asString());
        else if (kind == "json") req.data = Payload::fromJson(c.get("data"));
        else req.data = Payload::fromBinary(hexBytes(c.get("data").asString()));
        if (!c.get("metadata").isNull()) req.metadata = c.get("metadata");
        bool done = false;
        req.onComplete = [&](const Status& s) {
            done = true;
            CHECK(s.ok);
        };
        wire.send(std::move(req));
        const auto& expected = c.get("frames");
        bool bulk = expected.size() > 1;
        if (bulk) {
            // Receiver accepts the offer.
            CHECK(!t.frames.empty());
            uint32_t id = 0;
            for (int i = 0; i < 4; i++) id = (id << 8) | t.frames[0][36 + i];
            Bytes ack = {3, 3, 0, 0, 0, 0};
            ack[2] = static_cast<uint8_t>(id >> 24); ack[3] = static_cast<uint8_t>(id >> 16);
            ack[4] = static_cast<uint8_t>(id >> 8);  ack[5] = static_cast<uint8_t>(id);
            wire.handleData("peer", ack.data(), ack.size());
            for (int i = 0; i < 100 && !done; i++) wire.tick();
        }
        CHECK(done);
        CHECK_EQ(t.frames.size(), expected.size());
        for (size_t i = 0; i < expected.size() && i < t.frames.size(); i++) {
            if (frameHex(t.frames[i]) != expected.at(i).asString()) {
                std::printf("    frame mismatch in %s #%zu\n", c.get("name").asString().c_str(), i);
                CHECK(false);
            }
        }
    }
}

TEST(action_frames_decode_like_trystero) {
    for (const auto& c : fixtures().get("frames").items()) {
        CaptureTransport t;
        std::vector<std::pair<Payload, std::optional<Json>>> got;
        protocol::ActionWire::Deps deps;
        deps.resolveTransport = [&](const std::string&, bool) -> protocol::WireTransport* { return &t; };
        deps.getPeerIds = [](bool) { return std::vector<std::string>{"peer"}; };
        deps.canReceiveFromPeer = [](const std::string&, bool) { return true; };
        deps.onPeerError = [](const std::string&, const std::string& r, bool) { std::printf("peer error %s\n", r.c_str()); };
        protocol::ActionWire wire(deps);
        auto* reg = wire.registerAction("chat");
        reg->receiver = [&](const std::string&, Payload&& p, std::optional<Json>&& m) {
            got.emplace_back(std::move(p), std::move(m));
        };
        wire.registrationChanged("chat");
        for (const auto& fh : c.get("frames").items()) {
            Bytes f = hexBytes(fh.asString());
            wire.handleData("peer", f.data(), f.size());
            wire.tick();
        }
        CHECK_EQ(got.size(), size_t(1));
        if (got.size() != 1) continue;
        std::string kind = c.get("kind").asString();
        if (kind == "text") {
            CHECK(got[0].first.isText());
            CHECK_EQ(got[0].first.text, c.get("data").asString());
        } else if (kind == "json") {
            CHECK(got[0].first.isJson());
            CHECK(got[0].first.json == c.get("data"));
        } else {
            CHECK(got[0].first.isBinary());
            CHECK_EQ(frameHex(got[0].first.bytes), c.get("data").asString());
        }
        CHECK_EQ(got[0].second.has_value(), !c.get("metadata").isNull());
    }
}

TEST(handshake_cpp_roundtrip) {
    auto epA = protocol::EndpointIdentity::generate();
    auto epB = protocol::EndpointIdentity::generate();
    auto userA = UserIdentity::generate();
    auto userB = UserIdentity::generate();
    std::vector<std::string> dtlsA = {"sha-256 aa:bb"}, dtlsB = {"sha-256 cc:dd"};
    Json toB, toA;
    protocol::IdentityHandshake::Params pa{"app", "room", epB->peerId, epA, userA, dtlsA, dtlsB, true};
    protocol::IdentityHandshake::Params pb{"app", "room", epA->peerId, epB, userB, dtlsB, dtlsA, false};
    protocol::IdentityHandshake a(pa, [&](const Json& m) { toB = m; });
    protocol::IdentityHandshake b(pb, [&](const Json& m) { toA = m; });
    a.start();
    CHECK(b.onMessage(toB) == protocol::IdentityHandshake::State::Pending);
    CHECK(a.onMessage(toA) == protocol::IdentityHandshake::State::Done);
    CHECK(b.onMessage(toB) == protocol::IdentityHandshake::State::Done);
    CHECK_EQ(a.verified().userId, userB->userId());
    CHECK_EQ(b.verified().userId, userA->userId());

    // A tampered DTLS fingerprint must be rejected.
    protocol::IdentityHandshake::Params pc = pb;
    pc.remoteDtls = {"sha-256 ee:ff"};
    Json ignored;
    protocol::IdentityHandshake a2(pa, [&](const Json& m) { toB = m; });
    protocol::IdentityHandshake c(pc, [&](const Json& m) { ignored = m; });
    a2.start();
    CHECK(c.onMessage(toB) == protocol::IdentityHandshake::State::Failed);
}
