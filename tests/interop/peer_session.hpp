// Shared behaviour of the interoperability test peer, used by the desktop peer (tests/interop/peer.cpp) and by
// the console/desktop hardware agent (tests/hardware/agent.cpp). It joins a room and obeys the simple commands
// the Node orchestrator sends over the "cmd" action, reporting machine-readable lines through `line`.
#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <thread>

#include "wiistero/wiistero.hpp"

namespace wiistero_test {

struct PeerSessionOptions {
    wiistero::WiisteroConfig config;
    std::string roomId = "room-1";
    int timeoutSec = 60;
    int updateMs = 5;
    /// Receives every protocol line (SELF, PEER_JOIN, RECV ..., LEFT ...).
    std::function<void(const std::string&)> line;
    /// Called once per loop iteration, after client.update(). Return false to end the session early.
    std::function<bool()> tick;
};

/// Returns 0 on a normal end, 2 when the client could not start.
inline int runPeerSession(PeerSessionOptions& o) {
    using namespace wiistero;
    auto line = [&](const std::string& s) { o.line(s); };

    Client client(o.config);
    if (!client.initialize()) {
        line("ERROR init " + client.lastError());
        return 2;
    }
    auto room = client.joinRoom(o.roomId);
    if (!room) {
        line("ERROR join");
        return 2;
    }
    line("SELF " + room->getPeerId() + " " + room->getUserId());

    bool quit = false;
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
        SendOptions so;
        so.metadata = ctx.metadata;
        echo.sendTo(ctx.peerId, p, so);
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
    int lastPct = -1;
    blobIn.onReceiveProgress([&](double p, const PeerContext&) {
        int pct = static_cast<int>(p * 10);
        if (pct != lastPct) {
            lastPct = pct;
            line("PROGRESS blob-in " + std::to_string(pct * 10));
        }
    });
    rpc.onRequest([&](const Payload& p, const PeerContext& ctx) -> std::optional<Payload> {
        line("REQUEST rpc from " + ctx.peerId);
        Json j = Json::object();
        j.set("echo", p.isJson() ? p.json : Json(p.isText() ? p.text : std::string("binary")));
        j.set("from", "wiistero");
        return Payload::fromJson(j);
    });

    // Greet every new peer so the JS side can verify wiistero -> js delivery.
    room->onPeerJoin([&](const PeerEvent& e) { greet.sendTo(e.peerId, std::string("hello-from-wiistero")); });

    cmd.onMessage([&](const Payload& p, const PeerContext& ctx) {
        std::string c = p.isText() ? p.text : "";
        line("CMD " + c);
        std::string peer = ctx.peerId;
        if (c == "ping") {
            room->ping(peer, [peer, &line](const Status& s, uint32_t ms) {
                line(s.ok ? "PING_OK " + std::to_string(ms) : "PING_FAIL " + s.message);
            });
        } else if (c == "blob") {
            Bytes b(200000);
            for (size_t i = 0; i < b.size(); i++) b[i] = static_cast<uint8_t>((i * 13 + 5) & 0xFF);
            SendOptions so;
            so.onComplete = [&line](const Status& s) { line(s.ok ? "SEND_DONE blob" : "SEND_FAIL blob " + s.message); };
            blobOut.sendTo(peer, Payload::fromBinary(b), so);
        } else if (c == "request") {
            RequestOptions ro;
            ro.target = peer;
            ro.timeoutMs = 8000;
            jsRpc.request(Payload::fromJson([] {
                              Json j = Json::object();
                              j.set("q", "from-wiistero");
                              return j;
                          }()),
                          ro, [&line](const RequestResult& r) {
                              line(r.status.ok ? "REQUEST_OK " + (r.payload.isJson() ? r.payload.json.dump() : r.payload.text)
                                               : "REQUEST_FAIL " + r.status.message);
                          });
        } else if (c == "leave") {
            quit = true;
        }
    });

    auto start = std::chrono::steady_clock::now();
    while (!quit) {
        client.update();
        if (o.tick && !o.tick()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(o.updateMs));
        if (std::chrono::steady_clock::now() - start > std::chrono::seconds(o.timeoutSec)) {
            line("TIMEOUT");
            break;
        }
    }
    room->leave();
    line("LEFT");
    client.shutdown();
    return 0;
}

} // namespace wiistero_test
