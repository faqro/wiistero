# Examples

## Programs in the repository

| Example | What it shows | Run it |
| --- | --- | --- |
| [`examples/first-game`](../../examples/first-game/main.cpp) | a shared arena: JSON state sync, late joiners, chat; the [tutorial](first-game.md)'s result | `first_game [room]` |
| [`examples/basic-room`](../../examples/basic-room/main.cpp) | a console chat: Nostr or MQTT, optional room password, persistent identity, optional TURN server from the environment | `basic_room --app my-game --room lobby [--strategy nostr\|mqtt]` |
| [`examples/browser-interoperability`](../../examples/browser-interoperability/index.html) | a web page using the unmodified Trystero 0.27.0 that joins the same room as `basic_room` | open the file in a browser |

Both programs are built with the core on desktop platforms (`WIISTERO_BUILD_EXAMPLES`, on by default for a top-level build). The console and
mobile projects build their own `basic-room` example for each platform; see the [platform pages](../platforms/README.md).

## Recipes

Short, self-contained snippets. `room` is a joined `std::shared_ptr<Room>`; all handlers run inside `Client::update()`.

### Greet a newcomer and keep a roster

```cpp
std::map<std::string, std::string> names;                    // peerId -> display name
Action hello = room->makeAction("hello");
hello.onMessage([&](const Payload& p, const PeerContext& ctx) { if (p.isText()) names[ctx.peerId] = p.text; });
room->onPeerJoin([&](const PeerEvent& e) { hello.sendTo(e.peerId, myName); });   // introduce ourselves to each newcomer
room->onPeerLeave([&](const PeerEvent& e) { names.erase(e.peerId); });
```

### Pick a host without a server

Every peer sees the same set of peers, so every peer can compute the same winner. The lowest peer ID is a simple, stable choice:

```cpp
bool iAmHost(const Room& room) {
    for (const auto& id : room.getPeers())
        if (id < room.getPeerId()) return false;
    return true;
}
```

Recompute it in `onPeerJoin` / `onPeerLeave`. Peers learn about each other at slightly different times, so a design that tolerates a brief
disagreement (or confirms the host with a message) is safer than assuming a single instant of agreement.

### Ask one peer a question

```cpp
RequestAction score = room->makeRequestAction("get-score");
score.onRequest([&](const Payload&, const PeerContext&) -> std::optional<Payload> {
    return Payload::fromJson(Json(myScore));                // the response
});

RequestOptions options;
options.target = peerId;
options.timeoutMs = 5000;
score.request(Payload::fromText("please"), options, [](const RequestResult& r) {
    if (r.status) std::printf("score: %lld\n", (long long)r.payload.json.asInt());
    else          std::printf("failed: %s\n", r.status.message.c_str());
});
```

More in [Actions and messaging](../guides/actions.md#requests-and-responses).

### Send a file with progress

```cpp
Action file = room->makeAction("file");
SendOptions options;
options.metadata = Json("level1.map");                       // delivered to the receiver as ctx.metadata
options.onProgress = [](double p, const PeerContext& ctx) { std::printf("%s: %.0f%%\n", ctx.peerId.c_str(), p * 100); };
options.onComplete = [](const Status& s) { std::printf("done: %s\n", s.ok ? "ok" : s.message.c_str()); };
file.send(Payload::fromBinary(bytes), options);

file.onMessage([](const Payload& p, const PeerContext& ctx) { /* p.bytes holds the whole file, ctx.metadata the name */ });
```

### Keep the same identity between runs

```cpp
config.identityPath = "save/identity.key";   // created on first run; the user ID stays the same afterwards
```

### Switch signaling backend when one fails

```cpp
bool relayFailed = false;
room->onError([&](const ErrorInfo& e) { if (e.code == "relay-failed") relayFailed = true; });

// in the game loop, after client.update():
if (relayFailed && !triedMqtt) {
    triedMqtt = true;
    relayFailed = false;
    room = client.reconnectWithStrategy(room, SignalingStrategy::MQTT);   // the new Room: create its actions and handlers again
}
```

`Client::reconnectWithStrategy` leaves the room and joins the same room ID with the other strategy. It is called from the loop, not from
inside a handler, because it destroys the room whose handler would still be running.

More recipes and the reasoning behind them are in the [guides](../guides/concepts.md).
