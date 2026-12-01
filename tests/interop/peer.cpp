// Interoperability test peer. Joins a room with Wiistero and behaves according to simple commands
// sent over the "cmd" action by the Node orchestrator (tests/interop/run-interop.mjs), printing
// machine-readable lines to stdout.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "wiistero/wiistero.hpp"

using namespace wiistero;

static std::string arg(int argc, char** argv, const char* name, const char* def = "") {
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

static void line(const std::string& s) {
    std::printf("%s\n", s.c_str());
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    WiisteroConfig cfg;
    cfg.appId = arg(argc, argv, "--app", "wiistero-interop");
    cfg.password = arg(argc, argv, "--password");
    std::string strategy = arg(argc, argv, "--strategy", "nostr");
    cfg.strategy = strategy == "mqtt" ? SignalingStrategy::MQTT : SignalingStrategy::Nostr;
    std::string relay = arg(argc, argv, "--relay");
    if (!relay.empty()) cfg.relay.urls = {relay};
    cfg.trickleIce = arg(argc, argv, "--trickle", "1") != "0";
    cfg.tls.verifyPeer = arg(argc, argv, "--verify-tls", "1") != "0";
    std::string caFile = arg(argc, argv, "--ca-file");
    if (!caFile.empty()) {
        std::FILE* f = std::fopen(caFile.c_str(), "rb");
        if (f) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) cfg.tls.caBundlePem.append(buf, n);
            std::fclose(f);
        }
    }
    std::string stun = arg(argc, argv, "--stun");
    if (stun == "none") {
        cfg.ice.useDefaultServers = false;
    }
    std::string identity = arg(argc, argv, "--identity-file");
    if (!identity.empty()) cfg.identityPath = identity;
    cfg.maxUsers = static_cast<uint32_t>(std::atoi(arg(argc, argv, "--max-users", "0").c_str()));
    if (std::getenv("WIISTERO_NO_WORKER")) cfg.useWorkerThread = false; // single-threaded engine driven by update()
    cfg.relay.warnOnRelayFailure = false;
    int timeoutSec = std::atoi(arg(argc, argv, "--timeout", "60").c_str());
    std::string roomId = arg(argc, argv, "--room", "room-1");
    if (arg(argc, argv, "--debug") == "1") setLogLevel(LogLevel::Debug);

    Client client(cfg);
    if (!client.initialize()) {
        line("ERROR init " + client.lastError());
        return 2;
    }
    auto room = client.joinRoom(roomId);
    if (!room) {
        line("ERROR join");
        return 2;
    }
    line("SELF " + room->getPeerId() + " " + room->getUserId());

    std::atomic<bool> quit{false};
    room->onPeerJoin([&](const PeerEvent& e) { line("PEER_JOIN " + e.peerId + " " + e.userId); });
    room->onPeerLeave([&](const PeerEvent& e) { line("PEER_LEAVE " + e.peerId); });
    room->onUserJoin([&](const UserEvent& e) { line("USER_JOIN " + e.userId); });
    room->onUserLeave([&](const UserEvent& e) { line("USER_LEAVE " + e.userId); });
    room->onError([&](const ErrorInfo& e) { line("ERROR_EVENT " + e.code + " " + e.message); });
    room->onConnectionState([&](const ConnectionStateEvent& e) {
        line(std::string("CONN ") + e.peerId + " " + toString(e.state));
    });
    room->onRelayState([&](const RelayStateEvent& e) { line(std::string("RELAY ") + e.url + " " + toString(e.state)); });

    Action echo = room->makeAction("echo");
    Action greet = room->makeAction("greet");
    Action blobOut = room->makeAction("blob-out");
    Action blobIn = room->makeAction("blob-in");
    Action cmd = room->makeAction("cmd");
    RequestAction rpc = room->makeRequestAction("rpc");
    RequestAction jsRpc = room->makeRequestAction("js-rpc");

    echo.onMessage([&](const Payload& p, const PeerContext& ctx) {
        const char* kind = p.isText() ? "text" : p.isJson() ? "json" : "binary";
        line(std::string("RECV echo ") + kind + " " + std::to_string(p.byteLength()) + " from " + ctx.peerId +
             (ctx.metadata ? " meta=" + ctx.metadata->dump() : ""));
        SendOptions o;
        o.metadata = ctx.metadata;
        echo.sendTo(ctx.peerId, p, o);
    });
    greet.onMessage([&](const Payload& p, const PeerContext& ctx) {
        line("RECV greet " + (p.isText() ? p.text : p.json.dump()) + " from " + ctx.peerId);
    });
    blobIn.onMessage([&](const Payload& p, const PeerContext& ctx) {
        uint64_t sum = 0;
        for (uint8_t b : p.bytes) sum += b;
        Json j = Json::object();
        j.set("len", static_cast<int64_t>(p.bytes.size()));
        j.set("sum", static_cast<int64_t>(sum));
        line("RECV blob-in " + std::to_string(p.bytes.size()) + " sum=" + std::to_string(sum));
        greet.sendTo(ctx.peerId, j);
    });
    blobIn.onReceiveProgress([&](double p, const PeerContext&) {
        static int last = -1;
        int pct = static_cast<int>(p * 10);
        if (pct != last) {
            last = pct;
            line("PROGRESS blob-in " + std::to_string(pct * 10));
        }
    });
    rpc.onRequest([&](const Payload& p, const PeerContext& ctx) -> std::optional<Payload> {
        line("REQUEST rpc from " + ctx.peerId);
        Json j = Json::object();
        j.set("echo", p.isJson() ? p.json : Json(p.isText() ? p.text : std::string("binary")));
        j.set("from", "wii");
        return Payload::fromJson(j);
    });

    // Greet every new peer so the JS side can verify wii -> js delivery.
    room->onPeerJoin([&](const PeerEvent& e) { greet.sendTo(e.peerId, std::string("hello-from-wii")); });

    cmd.onMessage([&](const Payload& p, const PeerContext& ctx) {
        std::string c = p.isText() ? p.text : "";
        line("CMD " + c);
        std::string peer = ctx.peerId;
        if (c == "ping") {
            room->ping(peer, [peer](const Status& s, uint32_t ms) {
                line(s.ok ? "PING_OK " + std::to_string(ms) : "PING_FAIL " + s.message);
            });
        } else if (c == "blob") {
            Bytes b(200000);
            for (size_t i = 0; i < b.size(); i++) b[i] = static_cast<uint8_t>((i * 13 + 5) & 0xFF);
            SendOptions o;
            o.onComplete = [](const Status& s) { line(s.ok ? "SEND_DONE blob" : "SEND_FAIL blob " + s.message); };
            blobOut.sendTo(peer, Payload::fromBinary(b), o);
        } else if (c == "request") {
            RequestOptions ro;
            ro.target = peer;
            ro.timeoutMs = 8000;
            jsRpc.request(Payload::fromJson([] {
                              Json j = Json::object();
                              j.set("q", "from-wii");
                              return j;
                          }()),
                          ro, [](const RequestResult& r) {
                              line(r.status.ok ? "REQUEST_OK " + (r.payload.isJson() ? r.payload.json.dump() : r.payload.text)
                                               : "REQUEST_FAIL " + r.status.message);
                          });
        } else if (c == "leave") {
            quit = true;
        }
    });

    auto start = std::chrono::steady_clock::now();
    // A slow game loop (like a 20 fps Wii game) must not lose messages that arrive in between update() calls.
    const char* ms = std::getenv("WIISTERO_UPDATE_MS");
    const int updateMs = ms ? std::atoi(ms) : 5;
    while (!quit) {
        client.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(updateMs));
        if (std::chrono::steady_clock::now() - start > std::chrono::seconds(timeoutSec)) {
            line("TIMEOUT");
            break;
        }
    }
    room->leave();
    line("LEFT");
    client.shutdown();
    return 0;
}
