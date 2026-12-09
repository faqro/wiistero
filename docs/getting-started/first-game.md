# Build your first game

In this tutorial you build a tiny shared arena: every player is a letter on a grid, everybody sees everybody move, and players can
chat. It is a terminal program so that it needs no graphics library, but the networking code is exactly what a real game uses. You
will learn how to:

* configure a `Client` and join a room,
* track who is in the room,
* sync state with a JSON action,
* bring late joiners up to date,
* send text, and validate everything you receive,
* structure the game loop around `Client::update()`.

The finished program is [`examples/first-game/main.cpp`](../../examples/first-game/main.cpp); it is built as the `first_game` target when you
build Wiistero with examples. You need [Wiistero installed](installation.md).

## 1. Create the client and join a room

```cpp
#include <wiistero/wiistero.hpp>
using namespace wiistero;

int main(int argc, char** argv) {
    WiisteroConfig config;
    config.appId = "wiistero-first-game";   // peers only meet inside the same app ID
    config.strategy = SignalingStrategy::Nostr;
    config.limits.maxPeers = 8;             // an arena for up to nine players

    Client client(config);
    if (!client.initialize()) {
        std::fprintf(stderr, "initialize failed: %s\n", client.lastError().c_str());
        return 1;
    }
    auto room = client.joinRoom(argc > 1 ? argv[1] : "arena");
    if (!room) return 1;
```

`appId` is your game's name on the signaling network; pick something unique to your game. The room ID is chosen by the players, so a
command-line argument (or a lobby code in a real game) lets friends meet in a private room.

## 2. Model the world

A player is a position on a 24 × 8 grid. The world is `me` plus a map of everybody else, keyed by **peer ID** (the identifier of one
connection; see [Concepts](../guides/concepts.md#peers-and-users)):

```cpp
struct Player { int x = 0; int y = 0; };

Player me{kWidth / 2, kHeight / 2};
std::map<std::string, Player> others;
```

## 3. Sync positions with an action

Peers talk through **actions**: named channels created with `room->makeAction(name)`. Each message carries a payload that is text, JSON
or binary. Positions are small structured data, so JSON fits:

```cpp
Json toJson(const Player& p) {
    Json j = Json::object();
    j.set("x", p.x);
    j.set("y", p.y);
    return j;
}

Action move = room->makeAction("move");
move.onMessage([&](const Payload& payload, const PeerContext& ctx) {
    if (!payload.isJson()) return;
    others[ctx.peerId] = fromJson(payload.json);
});
```

`ctx.peerId` is the sender and is **verified**: Wiistero authenticates each peer with a signed handshake, so one peer cannot
pretend to be another. The *contents* of a message are not trusted, though. Any peer, including a modified client, can send
anything, so clamp and validate every field:

```cpp
Player fromJson(const Json& j) {
    Player p;
    p.x = std::clamp(static_cast<int>(j.get("x").asInt()), 0, kWidth - 1);
    p.y = std::clamp(static_cast<int>(j.get("y").asInt()), 0, kHeight - 1);
    return p;
}
```

`Json::get` returns a shared null value for a missing key and `asInt` falls back to `0`, so a malformed message cannot crash you.

To broadcast your own position after you move:

```cpp
move.send(toJson(me));   // to every connected peer
```

## 4. Track who is in the room, and help late joiners

`onPeerJoin` and `onPeerLeave` fire when an authenticated peer appears or disappears:

```cpp
room->onPeerJoin([&](const PeerEvent& e) {
    others[e.peerId] = Player{};         // shown at (0,0) until its first "move" arrives
    move.sendTo(e.peerId, toJson(me));   // tell the newcomer where we are
});
room->onPeerLeave([&](const PeerEvent& e) { others.erase(e.peerId); });
```

The `sendTo` line is the late-joiner pattern: a player who arrives *after* the others has missed all earlier broadcasts, so everyone who
is already there sends the newcomer its current state. The newcomer does the same for them from its own `onPeerJoin`. (Messages that arrive
before you have registered the action's `onMessage` handler are buffered briefly, so the order does not matter.)

## 5. Add chat

Text payloads need no encoding:

```cpp
Action chat = room->makeAction("chat");
chat.onMessage([&](const Payload& payload, const PeerContext& ctx) {
    if (!payload.isText()) return;
    log.push_back(ctx.peerId.substr(0, 6) + ": " + payload.text);
});

chat.send("hello");   // to everyone
```

## 6. The game loop

The most important rule: **callbacks only run inside `client.update()`**, on the thread that calls it. Networking runs on a worker thread, but
your handlers never do, so you can touch game state without locks:

```cpp
while (!quit) {
    client.update();          // all handlers above run here

    // read input, change `me`, call move.send(...) / chat.send(...)

    draw(me, others, log);    // render
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
}

room->leave();
client.shutdown();
```

The example reads the keyboard on a small helper thread that only queues lines, and the main loop drains the queue. That is the pattern
to follow with any blocking source (a console, a socket): hand data to the game thread and let it act on it.

Call `room->leave()` before you exit so the other players see you leave immediately instead of waiting for a timeout.

## 7. Run it

Build and start two copies, from a checkout of this repository:

```sh
cmake -S . -B build -DWIISTERO_BUILD_EXAMPLES=ON
cmake --build build --target first_game
./build/examples/first_game arena     # in two terminals, or on two machines
```

Type `wasd` (and `say hello`) in either terminal; the other shows the `@` of the first as a letter. Quit with `/quit`.

## Where to go from here

* **Play with a browser.** A web page using Trystero 0.27.0 with the same app ID, room and strategy joins the arena and can send `move`
  messages: [Browser interoperability](../guides/browser-interop.md).
* **Send less often.** The example sends a message on every key press. A real game with continuous movement should send at a fixed rate
  (10 to 30 times per second) and interpolate on the receiving side. See [Tuning](../guides/tuning.md).
* **Authoritative state.** There is no server, so decide who owns what. Common patterns: each player owns its own avatar (as here), or the
  peer with the lowest peer ID acts as host and others send it requests ([Actions: request/response](../guides/actions.md#requests-and-responses)).
* **Send big things.** Maps, saves and assets can be sent as a binary payload of up to `limits.maxMessageBytes`; they are chunked
  automatically ([Actions](../guides/actions.md#large-payloads)).
* **Pick the signaling strategy.** Nostr is the default; MQTT and your own relay are alternatives: [Signaling strategies](../guides/signaling.md).
* **Ship it.** Targeting a console or a phone? See [Platforms](../platforms/README.md).
