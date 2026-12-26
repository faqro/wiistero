# 🕹️🚀🎮 Wiistero

**Real-time peer-to-peer multiplayer for C++ games, wire-compatible with [Trystero](https://github.com/dmotz/trystero) 0.27.0.**

A game built with Wiistero can share a room with a browser page that uses the unmodified `trystero` npm package, and with games on
other platforms: Windows, Linux, macOS, the Nintendo Wii, 3DS and Wii U, the PlayStation Vita, Android and iOS. No game server is required; players find
each other through public signaling relays and then talk directly over WebRTC data channels.

## Why does this exist?

In November of 2026, I was developing a game on Phaser, and was using Trystero. Initially the scope of the game was just web, but it quickly grew to the point I wanted to publish to more hardware. I developed Wiistero as a native-code alternative to Trystero for non-JavaScript games. This allowed me to port my game (through tedious rewrites) to homebrew consoles like the 3DS and Wii, while maintaining compatibility with the existing Phaser version of my game. Wiistero was built with this interoperability and a minimal footprint in mind.

Often times, indie developers are unable to afford the excessive costs of maintaining authoritative servers for multiplayer functionality, or simply want to develop a game with multiplayer that outlasts them as a developer. In the past, using peer-to-peer multiplayer has been mostly restricted to those using JavaScript-powered game engines, and porting multiplayer functionality to devices without JavaScript support becomes impossible.

Wiistero solves this by making serverless multiplayer widely available for native games; implementing WebRTC-backed P2P. Games powered by P2P can outlast their developers, relying on free and public infrastructure (like STUN/TURN servers) to function almost indefinitely. At the same time, the lack of server infrastructure for games can heavily reduce costs for developers of including multiplayer functionality, in some cases, to zero.

## Features

* **Rooms and actions**: named message channels with text, JSON and binary payloads, broadcast or targeted sends, metadata,
  progress, receive gates, cancellation, chunked transfers of large payloads and request/response.
* **Seven signaling strategies**: Nostr, MQTT, ws-relay, Supabase, Torrent, Firebase and a custom one for your own backend.
* **Secure by default**: encrypted signaling, optional room passwords, ECDSA identities and a DTLS-bound handshake. A peer is
  invisible to your game until it is verified.
* **Built for constrained hardware**: a single-threaded callback model (everything runs inside `update()`), bounded queues and
  explicit resource limits. It runs on the Wii and the 3DS.
* **Portable**: one C++17 core and a small C Platform SPI. A new platform is a directory of code, not a change to the core.

## Supported platforms

| Platform | Status | Location |
| --- | --- | --- |
| Windows (`hosted`) | ✅ | core |
| Windows UWP (`uwp`) | 🧪 | core |
| Linux (`hosted`) | ✅ | core |
| macOS (`hosted`) | 🧪 | core |
| Nintendo Wii (`wii-ppc`) | ✅ | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Nintendo 3DS (`3ds-armv6k`) | ✅ | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Nintendo Wii U (`wiiu-ppc`) | ✅ | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Android (`android-*`) | 🧪 | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) |
| iOS (`ios-*`) | 🧪 | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) |
| tvOS (`tvos-*`) | ❌ | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) (written, not built yet) |
| visionOS (`visionos-*`) | ❌ | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) (written, not built yet) |
| PlayStation Vita (`vita-armv7`) | 🧪 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| PS3 | 🚧 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| PSP | 🚧 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| WASM | 🚧 | faqro/wiistero-platform-wasm (planned) |
| Nintendo Switch/Switch 2 | 🔭 | . |
| Playstation 4/5 | 🔭 | . |
| Xbox One/Series | 🔭 | . |

✅ verified · 🧪 untested · ⚠️ known issues · ❌ not functional/built · 🚧 coming soon · 🔭 potential future support

## Get started

Example:
```cpp
#include <wiistero/wiistero.hpp>
using namespace wiistero;

WiisteroConfig config;
config.appId = "my-game";                     // peers only meet inside the same app ID
config.strategy = SignalingStrategy::Nostr;

Client client(config);
client.initialize();                          // never blocks on the network
auto room = client.joinRoom("my-room");

room->onPeerJoin([](const PeerEvent& e) { /* an authenticated peer is here */ });
Action state = room->makeAction("state");
state.onMessage([](const Payload& data, const PeerContext& ctx) { /* ctx.peerId is verified */ });

while (running) {
    client.update();                          // all callbacks run here, on your thread
    Json s = Json::object(); s.set("x", 1.5);
    state.send(s);                            // broadcast; state.sendTo(peerId, ...) to target one peer
}
room->leave();
```

Wiistero is consumed as the CMake target `wiistero::wiistero`. The quickest way is a pre-built pack, so that nothing but your game is compiled:

```cmake
include(cmake/WiisteroFetch.cmake)            # one file from this repository; copy it into your project
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a7)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

Requirements: CMake 3.21+ and a C++17 compiler. Other ways to get the library (building from source with `FetchContent`, local builds, the
console, Android and iOS packs) are in [Installation](docs/getting-started/installation.md). Then follow
[Quick start](docs/getting-started/quick-start.md) and [Build your first game](docs/getting-started/first-game.md).

## Documentation

The full documentation starts at **[docs/README.md](docs/README.md)**.

| I want to... | Start here |
| --- | --- |
| use Wiistero in my game | [Installation](docs/getting-started/installation.md), [Quick start](docs/getting-started/quick-start.md), [Build your first game](docs/getting-started/first-game.md), [Concepts](docs/guides/concepts.md), [API reference](docs/reference/api.md) |
| ship on a console or phone | [Platforms](docs/platforms/README.md) |
| add support for a new platform | [Platform development](docs/platform-development/README.md) |
| write an SDK for a game engine or language | [SDK development](docs/sdk-development/README.md) |
| understand the wire protocol | [Protocol reference](docs/reference/protocol/overview.md) |

## Games using Wiistero

* **[glimmerdeep-3ds](https://github.com/faqro/glimmerdeep-3ds) / [glimmerdeep-wii](https://github.com/faqro/glimmerdeep-wii) / [glimmerdeep-wiiu](https://github.com/faqro/glimmerdeep-wiiu) / [glimmerdeep-psvita](https://github.com/faqro/glimmerdeep-psvita) / [glimmerdeep-ds](https://github.com/faqro/glimmerdeep-ds)**: a Nintendo 3DS / Wii / Wii-U / PS Vita / Nintendo DS action roguelike with online co-op and cross-play with its browser version, built on Wiistero.

## Other Repos
* [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) - platform layers for legacy/homebrew consoles (Wii/3DS/Wii U/PS Vita)
* [wiistero-mobile](https://github.com/faqro/wiistero-mobile) - mobile platform layers for Wiistero (Android/iOS)

## License

Wiistero is MIT-licensed ([LICENSE](LICENSE)). Trystero is MIT (© Dan Motzenbecker); Wiistero is an independent implementation of its
wire protocol and contains no Trystero source code. Dependencies fetched at build time: mbedTLS (Apache-2.0), libdatachannel (MPL-2.0)
with libjuice (MPL-2.0), usrsctp (BSD) and plog (MIT).


Credit to [Dan Motzenbecker](https://github.com/dmotz), original author of [Trystero](https://github.com/dmotz/trystero)
