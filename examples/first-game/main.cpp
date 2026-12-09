// A tiny shared arena: every peer in the room is a letter on a grid, and everyone sees everyone move.
// This is the finished program of docs/getting-started/first-game.md.
//
//   first_game [room]        type w/a/s/d (several letters per line are fine) or "say <text>", then Enter; /quit leaves
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "wiistero/wiistero.hpp"

using namespace wiistero;

namespace {

constexpr int kWidth = 24;
constexpr int kHeight = 8;

struct Player {
    int x = 0;
    int y = 0;
};

Json toJson(const Player& p) {
    Json j = Json::object();
    j.set("x", p.x);
    j.set("y", p.y);
    return j;
}

Player fromJson(const Json& j) {
    Player p;
    p.x = std::clamp(static_cast<int>(j.get("x").asInt()), 0, kWidth - 1); // never trust what a peer sends
    p.y = std::clamp(static_cast<int>(j.get("y").asInt()), 0, kHeight - 1);
    return p;
}

void draw(const Player& me, const std::map<std::string, Player>& others, const std::vector<std::string>& log) {
    std::vector<std::string> grid(kHeight, std::string(kWidth, '.'));
    for (const auto& [peerId, p] : others) grid[p.y][p.x] = static_cast<char>('A' + static_cast<unsigned char>(peerId[0]) % 26);
    grid[me.y][me.x] = '@';

    std::printf("\x1b[2J\x1b[H");
    for (const auto& row : grid) std::printf("%s\n", row.c_str());
    std::printf("\n%zu other player(s). w/a/s/d to move, \"say hi\" to chat, /quit to leave\n", others.size());
    for (const auto& line : log) std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv) {
    WiisteroConfig config;
    config.appId = "wiistero-first-game"; // peers only meet inside the same app ID
    config.strategy = SignalingStrategy::Nostr;
    config.limits.maxPeers = 8;

    Client client(config);
    if (!client.initialize()) {
        std::fprintf(stderr, "initialize failed: %s\n", client.lastError().c_str());
        return 1;
    }
    auto room = client.joinRoom(argc > 1 ? argv[1] : "arena");
    if (!room) return 1;

    Player me{kWidth / 2, kHeight / 2};
    std::map<std::string, Player> others;
    std::vector<std::string> log;
    bool dirty = true;

    Action move = room->makeAction("move");
    Action chat = room->makeAction("chat");

    move.onMessage([&](const Payload& payload, const PeerContext& ctx) {
        if (!payload.isJson()) return;
        others[ctx.peerId] = fromJson(payload.json);
        dirty = true;
    });
    chat.onMessage([&](const Payload& payload, const PeerContext& ctx) {
        if (!payload.isText()) return;
        log.push_back(ctx.peerId.substr(0, 6) + ": " + payload.text);
        if (log.size() > 5) log.erase(log.begin());
        dirty = true;
    });

    room->onPeerJoin([&](const PeerEvent& e) {
        others[e.peerId] = Player{}; // shown at (0,0) until its first "move" arrives
        move.sendTo(e.peerId, toJson(me)); // tell the newcomer where we are
        dirty = true;
    });
    room->onPeerLeave([&](const PeerEvent& e) {
        others.erase(e.peerId);
        dirty = true;
    });
    room->onError([&](const ErrorInfo& e) {
        log.push_back("! " + e.code + ": " + e.message);
        dirty = true;
    });

    // The input thread only collects lines; the game state is touched on the main thread alone.
    std::mutex inputMutex;
    std::vector<std::string> input;
    std::atomic<bool> quit{false};
    std::thread([&] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line == "/quit") break;
            std::lock_guard<std::mutex> lock(inputMutex);
            input.push_back(line);
        }
        quit = true;
    }).detach();

    while (!quit) {
        client.update(); // every callback above runs here, on this thread

        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(inputMutex);
            lines.swap(input);
        }
        for (const auto& line : lines) {
            if (line.rfind("say ", 0) == 0) {
                chat.send(line.substr(4));
                log.push_back("you: " + line.substr(4));
                if (log.size() > 5) log.erase(log.begin());
                continue;
            }
            for (char c : line) {
                if (c == 'w') me.y = std::max(0, me.y - 1);
                if (c == 's') me.y = std::min(kHeight - 1, me.y + 1);
                if (c == 'a') me.x = std::max(0, me.x - 1);
                if (c == 'd') me.x = std::min(kWidth - 1, me.x + 1);
            }
            move.send(toJson(me)); // broadcast to every connected peer
        }
        if (!lines.empty()) dirty = true;

        if (dirty) {
            draw(me, others, log);
            dirty = false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    room->leave();
    client.shutdown();
    return 0;
}
