# Quick start

This page connects two programs in about thirty lines. It assumes you have [installed](installation.md) Wiistero and can link
`wiistero::wiistero`.

## The smallest program

```cpp
#include <wiistero/wiistero.hpp>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace wiistero;

int main() {
    WiisteroConfig config;
    config.appId = "my-first-wiistero-app";            // peers only meet inside the same app ID
    config.strategy = SignalingStrategy::Nostr;         // how peers find each other (see guides/signaling.md)

    Client client(config);
    if (!client.initialize()) {                         // never blocks on the network
        std::fprintf(stderr, "initialize failed: %s\n", client.lastError().c_str());
        return 1;
    }

    auto room = client.joinRoom("lobby");               // peers meet inside the same room ID
    if (!room) return 1;

    room->onPeerJoin([](const PeerEvent& e) { std::printf("+ %s joined\n", e.peerId.c_str()); });
    room->onPeerLeave([](const PeerEvent& e) { std::printf("- %s left\n", e.peerId.c_str()); });

    Action chat = room->makeAction("chat");             // a named channel, like room.makeAction('chat') in Trystero
    chat.onMessage([](const Payload& data, const PeerContext& ctx) {
        std::printf("%s: %s\n", ctx.peerId.c_str(), data.text.c_str());
    });

    for (int tick = 0; ; ++tick) {
        client.update();                                // every callback above runs here, on this thread
        if (tick % 300 == 0) chat.send("hello from " + room->getPeerId());   // roughly every 5 seconds
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}
```

Build it with a `CMakeLists.txt` like this one (use [`wiistero_use_prebuilt`](installation.md) or `FetchContent`, whichever you chose):

```cmake
cmake_minimum_required(VERSION 3.21)
project(quickstart LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

include(cmake/WiisteroFetch.cmake)
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a7)   # or linux-x64-gnu, macos-arm64, ...

add_executable(quickstart main.cpp)
target_link_libraries(quickstart PRIVATE wiistero::wiistero)
```

Run two copies (on one machine or two). Within a few seconds each prints `+ <peer id> joined` and then the other's greeting.

## What just happened

1. `Client` owns the networking worker, your identity and the configuration. `initialize()` starts the worker and returns immediately.
2. `joinRoom("lobby")` connected to a set of public **signaling relays** (Nostr by default) and announced you in the room. The relays only
   introduce peers to each other.
3. The peers negotiated a **WebRTC** connection and ran an identity handshake over it. Only then did `onPeerJoin` fire; a peer that has
   not proven its identity never reaches your game.
4. `chat.send(...)` went straight to every connected peer over the data channel. The relays are not involved any more.
5. `client.update()` is the **only** place callbacks run. Networking happens on a worker thread, but your code never executes there.

## The same room in a browser

Because Wiistero speaks Trystero's wire protocol, a web page can join the same room. Open
[`examples/browser-interoperability/index.html`](../../examples/browser-interoperability/index.html) in a browser (it loads Trystero 0.27.0 from
a CDN), use the app ID and room you configured and the same strategy, and click *Join*. Details and the rules for matching rooms:
[Browser interoperability](../guides/browser-interop.md).

## If nothing connects

* Both sides need the same `appId`, room ID, strategy and password.
* Check your firewall and that the machine has outbound access to `wss://` relays and to UDP (WebRTC).
* Install a log handler to see what the library is doing:

  ```cpp
  setLogLevel(LogLevel::Info);
  setLogHandler([](LogLevel level, const std::string& message) { std::fprintf(stderr, "[wiistero] %s\n", message.c_str()); });
  ```

* Handle errors with `room->onError(...)`: the `code` (`relay-failed`, `peer-connect-failed`, ...) usually names the problem.

More: [Troubleshooting](../guides/troubleshooting.md).

## Next steps

* [Build your first game](first-game.md): positions, late joiners and chat, step by step
* [Concepts](../guides/concepts.md): the model behind clients, rooms, peers and actions
* [Examples](examples.md)
