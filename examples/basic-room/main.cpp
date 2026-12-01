// Console chat: joins a Trystero-compatible room and relays stdin lines as "chat" messages.
//
//   basic_room --app my-game --room lobby [--strategy nostr|mqtt]
//
// Open the same app/room from a browser using Trystero 0.27.0 (see ../browser-interoperability) to chat
// with it.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "wiistero/wiistero.hpp"

using namespace wiistero;

static std::string arg(int argc, char** argv, const char* name, const char* def) {
    for (int i = 1; i + 1 < argc; i++)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return def;
}

int main(int argc, char** argv) {
    WiisteroConfig config;
    config.appId = arg(argc, argv, "--app", "wiistero-basic-room");
    config.strategy = arg(argc, argv, "--strategy", "nostr") == "mqtt" ? SignalingStrategy::MQTT : SignalingStrategy::Nostr;
    config.password = arg(argc, argv, "--password", "");
    config.identityPath = arg(argc, argv, "--identity", "");
    config.ice.useDefaultServers = true; // Google x3 + Cloudflare STUN

    if (const char* turn = std::getenv("WIISTERO_TURN_URL")) { // optional TURN (never hard-code credentials)
        IceServer s;
        s.urls = {turn};
        if (const char* u = std::getenv("WIISTERO_TURN_USER")) s.username = u;
        if (const char* p = std::getenv("WIISTERO_TURN_PASS")) s.credential = p;
        config.ice.additionalServers.push_back(s);
    }

    Client client(config);
    if (!client.initialize()) {
        std::fprintf(stderr, "initialize failed: %s\n", client.lastError().c_str());
        return 1;
    }
    auto room = client.joinRoom(arg(argc, argv, "--room", "lobby"));
    if (!room) return 1;
    std::printf("joined as peer %s (user %s)\n", room->getPeerId().c_str(), room->getUserId().c_str());

    room->onPeerJoin([](const PeerEvent& e) { std::printf("+ peer %s joined\n", e.peerId.c_str()); });
    room->onPeerLeave([](const PeerEvent& e) { std::printf("- peer %s left\n", e.peerId.c_str()); });
    room->onError([](const ErrorInfo& e) { std::printf("! error %s: %s\n", e.code.c_str(), e.message.c_str()); });

    Action chat = room->makeAction("chat");
    chat.onMessage([](const Payload& p, const PeerContext& ctx) {
        std::printf("[%.6s] %s\n", ctx.peerId.c_str(), p.isText() ? p.text.c_str() : p.json.dump().c_str());
    });

    std::mutex m;
    std::vector<std::string> outgoing;
    std::atomic<bool> quit{false};
    std::thread input([&] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line == "/quit") break;
            std::lock_guard<std::mutex> l(m);
            outgoing.push_back(line);
        }
        quit = true;
    });

    while (!quit) {
        client.update(); // all callbacks run here
        {
            std::lock_guard<std::mutex> l(m);
            for (auto& s : outgoing) chat.send(s);
            outgoing.clear();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    room->leave();
    client.shutdown();
    if (input.joinable()) input.detach();
    return 0;
}
