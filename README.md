# Wiistero

**Real-time peer-to-peer multiplayer for C++ games, wire-compatible with [Trystero](https://github.com/dmotz/trystero) 0.27.0.**

A game built with Wiistero can share a room with a browser page that uses the unmodified `trystero` npm package, and with games on
other platforms: Windows, Linux, macOS, the Nintendo Wii, 3DS and Wii U, Android and iOS. No game server is required; players find
each other through public signaling relays and then talk directly over WebRTC data channels.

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

## Features

* **Rooms and actions**: named message channels with text, JSON and binary payloads, broadcast or targeted sends, metadata,
  progress, receive gates, cancellation, chunked transfers of large payloads and request/response.
* **Seven signaling strategies**: Nostr, MQTT, ws-relay, Supabase, Torrent, Firebase and a custom one for your own backend.
* **Secure by default**: encrypted signaling, optional room passwords, ECDSA identities and a DTLS-bound handshake. A peer is
  invisible to your game until it is verified.
* **Built for constrained hardware**: a single-threaded callback model (everything runs inside `update()`), bounded queues and
  explicit resource limits. It runs on the Wii and the 3DS.
* **Portable**: one C++17 core and a small C Platform SPI. A new platform is a directory of code, not a change to the core.

## Get started

Wiistero is consumed as the CMake target `wiistero::wiistero`. The quickest way is a pre-built pack, so that nothing but your game is compiled:

```cmake
include(cmake/WiisteroFetch.cmake)            # one file from this repository; copy it into your project
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a7)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

Requirements: CMake 3.21+ and a C++17 compiler. Other ways to get the library (building from source with `FetchContent`, local builds, the
console, Android and iOS packs) are in [Installation](docs/getting-started/installation.md). Then follow
[Quick start](docs/getting-started/quick-start.md) and [Build your first game](docs/getting-started/first-game.md).

## Supported platforms

| Platform | Target IDs | Status | Details |
| --- | --- | --- | --- |
| Windows, Linux | `windows-x64`, `linux-x64-gnu` | ✅ | [Desktop](docs/platforms/desktop.md) |
| macOS | `macos-arm64`, `macos-x64`, `macos-universal` | 🧪 | [Desktop](docs/platforms/desktop.md) |
| Windows UWP | `windows-uwp-x64`, `windows-uwp-arm64` | 🧪 | [UWP](docs/platforms/uwp.md) |
| Nintendo Wii | `wii-ppc` | ✅ | [Wii](docs/platforms/wii.md) |
| Nintendo 3DS | `3ds-armv6k` | ✅ | [3DS](docs/platforms/3ds.md) |
| Nintendo Wii U | `wiiu-ppc` | 🧪 | [Wii U](docs/platforms/wiiu.md) |
| Android | `android-arm64-v8a`, `android-armeabi-v7a`, `android-x86_64`, `android-x86` | 🧪 | [Android](docs/platforms/android.md) |
| iOS | `ios-arm64`, `ios-arm64-sim`, `ios-x64-sim` | 🧪 | [iOS](docs/platforms/ios.md) |
| tvOS, visionOS | `tvos-*`, `visionos-*` | ❌ | [iOS](docs/platforms/ios.md#tvos-and-visionos) |
| PS Vita, PS3, PSP, WASM | | 🚧 | [Roadmap](docs/roadmap.md) |
| Switch, PlayStation 4/5, Xbox | | 🔭 | private platform modules are possible, see [Platform development](docs/platform-development/README.md) |

✅ verified on real hardware or the platform's CI · 🧪 builds, verified in an emulator or not yet run on real hardware · ❌ written, not built or run yet ·
🚧 coming soon · 🔭 potential future support. The details behind each rating are on the platform pages.

The console, Android and iOS platform modules live in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) and
[wiistero-mobile](https://github.com/faqro/wiistero-mobile); their documentation is part of this repository's [docs](docs/README.md).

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

* **[glimmerdeep-3ds](https://github.com/faqro/glimmerdeep-3ds) / [glimmerdeep-wii](https://github.com/faqro/glimmerdeep-wii)**: a Nintendo 3DS / Wii action roguelike with online co-op and cross-play with its browser version, built on Wiistero.

## License

Wiistero is MIT-licensed ([LICENSE](LICENSE)). Trystero is MIT (© Dan Motzenbecker); Wiistero is an independent implementation of its
wire protocol and contains no Trystero source code. Dependencies fetched at build time: mbedTLS (Apache-2.0), libdatachannel (MPL-2.0)
with libjuice (MPL-2.0), usrsctp (BSD) and plog (MIT).
