// Game-style example mirroring how Glimmerdeep uses Trystero: continuous state packets, a lobby action,
// heartbeat/stale detection, deterministic host election and signaling-backend failover.
//
//   game_multiplayer --app my-game --room gd-AB12 [--strategy nostr|mqtt] [--seconds 60]
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>

#include "wiistero/wiistero.hpp"

using namespace wiistero;
using namespace wiistero::patterns;

static std::string arg(int argc, char** argv, const char* name, const char* def) {
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

struct Player {
    double x = 0, y = 0;
};

int main(int argc, char** argv) {
    WiisteroConfig config;
    config.appId = arg(argc, argv, "--app", "wiistero-game-demo");
    config.strategy = arg(argc, argv, "--strategy", "nostr") == "mqtt" ? SignalingStrategy::MQTT : SignalingStrategy::Nostr;
    config.trickleIce = false; // non-trickle, as Glimmerdeep configures Trystero
    int seconds = std::atoi(arg(argc, argv, "--seconds", "60").c_str());

    Client client(config);
    if (!client.initialize()) return 1;

    std::map<std::string, Player> players;
    std::unique_ptr<HostElection> election;
    std::unique_ptr<PeerHeartbeat> heartbeat;
    Action pstate, lobby;

    // ResilientRoom re-runs this setup after a backend failover (nostr <-> mqtt).
    ResilientRoom resilient(client, arg(argc, argv, "--room", "gd-demo"), [&](Room& room, SignalingStrategy s) {
        std::printf("room set up on %s\n", s == SignalingStrategy::Nostr ? "nostr" : "mqtt");
        players.clear();
        election = std::make_unique<HostElection>(room.getPeerId());
        election->onHostChanged = [](const std::string& h) { std::printf("host is now %.6s\n", h.c_str()); };
        election->bind(room);
        heartbeat = PeerHeartbeat::forRoom(room);
        heartbeat->onStale = [](const std::string& id) { std::printf("peer %.6s is stale\n", id.c_str()); };

        pstate = room.makeAction("pstate");
        lobby = room.makeAction("lobby");
        pstate.onMessage([&](const Payload& p, const PeerContext& ctx) {
            heartbeat->touch(ctx.peerId);
            players[ctx.peerId] = {p.json.get("x").asNumber(), p.json.get("y").asNumber()};
        });
        lobby.onMessage([](const Payload& p, const PeerContext& ctx) {
            std::printf("lobby from %.6s: %s\n", ctx.peerId.c_str(), p.json.dump().c_str());
        });
        room.onPeerJoin([&](const PeerEvent& e) {
            Json hello = Json::object();
            hello.set("name", "wii-player");
            hello.set("ready", false);
            lobby.sendTo(e.peerId, hello); // targeted send, like Glimmerdeep's lobby handshake
            std::printf("peer %.6s joined (%zu connected)\n", e.peerId.c_str(), room.getPeers().size());
        });
        room.onError([](const ErrorInfo& e) {
            if (e.code == "peer-connect-failed") std::printf("NAT problem with %.6s: configure TURN\n", e.peerId.c_str());
        });
    });
    resilient.onSwitch = [](SignalingStrategy s) { std::printf("failed over to %s\n", s == SignalingStrategy::Nostr ? "nostr" : "mqtt"); };
    if (!resilient.join()) return 1;

    auto start = std::chrono::steady_clock::now();
    double t = 0;
    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(seconds)) {
        t += 0.05;
        Json state = Json::object();
        state.set("x", std::cos(t) * 100);
        state.set("y", std::sin(t) * 100);
        pstate.send(state); // unreliable-looking, high-rate broadcast
        client.update();
        resilient.update();
        if (heartbeat) heartbeat->update();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    resilient.room().leave();
    client.shutdown();
    return 0;
}
