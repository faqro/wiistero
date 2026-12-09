# Wiistero

**A native C++ networking library for games that ports the [Trystero](https://github.com/dmotz/trystero) 0.27.0 wire protocol.**

A browser app using the unmodified `trystero` (Nostr) or the `@trystero-p2p/mqtt`, `ws-relay`, `supabase`, `torrent` or `firebase` npm package and a game built with Wiistero can share a room. One shared C++ core; everything operating-system specific is a *platform module* behind a small Platform SPI ([docs/platforms.md](docs/platforms.md)). This repository contains the core, the **hosted** platform (Windows, Linux, macOS) and the **uwp** platform (Windows UWP); the Nintendo Wii, 3DS and Wii U platforms live in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew), and any other platform can live in any repository (see [Platforms](#platforms)).

```cpp
#include <wiistero/wiistero.hpp>
using namespace wiistero;

WiisteroConfig config;
config.appId = "my-game";
config.strategy = SignalingStrategy::Nostr;
config.trickleIce = false;                      // optional, like Trystero's trickleIce

Client client(config);
client.initialize();                            // never blocks on the network
auto room = client.joinRoom("my-room");

room->onPeerJoin([](const PeerEvent& e) { /* authenticated peer */ });
Action pstate = room->makeAction("pstate");
pstate.onMessage([](const Payload& data, const PeerContext& ctx) { /* ctx.peerId is verified */ });

while (running) {
    client.update();                            // all callbacks run here, on your thread
    Json state = Json::object(); state.set("x", 1.5);
    pstate.send(state);                         // broadcast; pstate.sendTo(peerId, ...) to target
    /* game logic, rendering */
}
room->leave();
```

## Status

| | |
| --- | --- |
| Protocol compatibility with Trystero 0.27.0 (Nostr, MQTT, ws-relay, Supabase, Torrent and Firebase signaling, encryption, identities, handshake, v3 actions) | **Implemented and verified** against the real packages on hosted platforms (Windows/MinGW and Linux/GCC) |
| Cross-play verified | unmodified Trystero on Google's libwebrtc ↔ Wiistero, both offer directions, trickle/non-trickle, password rooms, local **and real public** relays/brokers with TLS verification |
| Nintendo Wii, 3DS and Wii U | In [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) (built and published together). All three build with the complete WebRTC stack and passed the interop scenarios in Dolphin / Azahar / Cemu. The Wii and 3DS **passed the real-hardware release gate** (release `v0.27.0a5`); the Wii U (devkitPPC + WUT, core `v0.27.0a7` or later) has been verified in the Cemu emulator only and awaits the hardware gate (see that repository's `docs/`) |
| Android and iOS | In [wiistero-mobile](https://github.com/faqro/wiistero-mobile) (built and published together). Android builds for all four ABIs and passed the interop scenarios (including the public `wss://` relays with the system trust store) in an API 34 emulator; no physical device yet. iOS builds but has not been run on a simulator or device yet |
| Pre-built packs | Hosted packs (`windows-x64`, `linux-x64-gnu`) are built by this repository's release workflow; console packs by wiistero-homebrew |

Version `0.27.0a4` is an alpha: the platform restructuring (platform modules, packs) is new. See [docs/versioning.md](docs/versioning.md).

## Using Wiistero in a project

Wiistero is consumed as CMake target `wiistero::wiistero`. Pick one way ([docs/using.md](docs/using.md) has the details and
every variant):

**1. A pre-built pack: no Wiistero, mbedTLS or libdatachannel compile (recommended for games).**

```cmake
include(WiisteroFetch.cmake)   # cmake/WiisteroFetch.cmake from this repository at the tag you use (copy it into your project)
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a4)          # a pack is published per target; the repository defaults to this one
wiistero_use_prebuilt(TARGET wii-ppc TAG v0.27.0a4)              # console targets default to wiistero-homebrew
wiistero_use_prebuilt(TARGET vita-armv7 GIT https://github.com/someone/wiistero-vita TAG v0.27.0a4)  # any other platform: its git URL (hypothetical example)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

There is no registry: a component is a **git URL plus a tag**, and the helper derives the release asset URLs from them.

**2. Build it from source with `FetchContent` (hosted platforms).**

```cmake
include(FetchContent)
FetchContent_Declare(wiistero GIT_REPOSITORY https://github.com/faqro/wiistero.git GIT_TAG v0.27.0a4)
FetchContent_MakeAvailable(wiistero)       # downloads and builds mbedTLS and libdatachannel as well

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

**3. Build it yourself from a checkout** (developing Wiistero, or a platform module that is not published yet):
`cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`, then `cmake --build build --target wiistero_pack` to
get the same pack the release workflow publishes (`build/pack/stage`); [CMakePresets.json](CMakePresets.json) has `hosted-release`,
`hosted-debug` and `null` presets.

Requirements: CMake ≥ 3.21 and a C++17 compiler (GCC/Clang/MSVC). The platform is a module chosen by whoever configures the
build, never by the core: the **hosted** module (Windows/Linux/macOS) is the default, `-DWIISTERO_PLATFORM=uwp` builds for the Universal Windows Platform, `-DWIISTERO_PLATFORM=null` builds without
any network, and `-DWIISTERO_PLATFORM_MODULE_DIR=<dir>` builds with a module from anywhere (another repository, a private checkout).
For the Nintendo consoles use [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew), which pulls this core in itself.
Options: `WIISTERO_FETCH_DEPS=OFF` to provide your own mbedTLS/libdatachannel targets, `WIISTERO_BUILD_WEBRTC=OFF` for a
signaling-only build. `tests/consumer/`, `tests/consumer-pack/` and `tests/consumer-fetch/` are working examples of the three ways.

## Platforms

| Platform | Status | Location |
| --- | --- | --- |
| Windows (`hosted`) | ✅ | core |
| Windows UWP (`uwp`) | 🧪 | core |
| Linux (`hosted`) | ✅ | core |
| macOS (`hosted`) | 🧪 | core |
| Nintendo Wii (`wii-ppc`) | ✅ | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Nintendo 3DS (`3ds-armv6k`) | ✅ | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Nintendo Wii U (`wiiu-ppc`) | 🧪 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Android (`android-*`) | 🧪 | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) |
| iOS (`ios-*`) | 🧪 | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) |
| tvOS (`tvos-*`) | ❌ | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) (written, not built yet) |
| visionOS (`visionos-*`) | ❌ | [faqro/wiistero-mobile](https://github.com/faqro/wiistero-mobile) (written, not built yet) |
| PS Vita | 🚧 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| PS3 | 🚧 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| PSP | 🚧 | [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| WASM | 🚧 | faqro/wiistero-platform-wasm (planned) |
| Nintendo Switch/Switch 2 | 🔭 | . |
| Playstation 4/5 | 🔭 | . |
| Xbox One/Series | 🔭 | . |

✅ fully functional · 🧪 untested · ⚠️ working with known problems · ❌ not working · 🚧 coming soon · 🔭 potential future support

macOS (arm64, Intel and universal) and Windows UWP (x64, ARM64) are implemented and build in CI, but their binaries have not been run on real hardware yet, hence ⚠️: [docs/platforms.md](docs/platforms.md) lists what is verified and what is not.

## What you get

* **Room API**: `Client` / `Room` / `Action` / `RequestAction`, `getSelf/getPeers/getUsers/ping/leave`, events
  `onPeerJoin/Leave`, `onUserJoin/Leave`, `onError`, `onConnectionState`, `onRelayState`.
* **Actions**: text, JSON and binary payloads, broadcast and targeted sends, metadata, progress, receive gates,
  cancellation, chunked transfers up to the configured limit, request/response.
* **Signaling**: Nostr (30 default relays, same per-app selection as Trystero), MQTT-over-WebSocket (4 default brokers) and
  ws-relay (self-hosted, `RelayConfig::urls` required), Supabase (Realtime broadcast), Torrent (WebTorrent trackers),
  Firebase (Realtime Database over REST + SSE) and a **custom** strategy (`RelayConfig::customFactory`: your own
  `TopicTransport` for any backend); `ws://` and `wss://` with certificate verification, automatic reconnect with back-off.
  IPFS is not implemented (Trystero's package stops at 0.26.0).
* **Security**: AES-256-GCM signaling encryption, optional PBKDF2 room passwords, ECDSA P-256 endpoint and user
  identities, DTLS-bound dual-signature handshake – a peer is invisible until verified. User identities import/export in
  Trystero's `trystero_uk_…` format and persist via `identityPath`.
* **ICE**: Google ×3 + Cloudflare STUN by default; add STUN/TURN, replace the list, relay-only policy, gathering timeout.
* **Signaling backends**: one initialized `Client` serves every strategy; `setStrategy(strategy, relayUrls)` switches the backend for rooms joined from then on.
* **Threading**: networking runs on a worker thread; user callbacks run only inside `update()`. Bounded queues, backpressure,
  explicit resource limits (`ResourceLimits`).

### Configuration at a glance

```cpp
config.ice.useDefaultServers = true;                      // Google + Cloudflare STUN
IceServer turn; turn.urls = {"turn:turn.example.com:3478", "turns:turn.example.com:5349"};
turn.username = "short-lived-user"; turn.credential = "short-lived-secret";   // never hard-code these
config.ice.additionalServers.push_back(turn);             // Trystero's turnConfig
config.ice.relayOnly = false;
config.ice.dtlsRole = DtlsRole::Client;                   // default: always the DTLS client (see docs/protocol/sdp-ice.md)
config.relay.urls = {"wss://relay.example/"};             // override defaults (relayConfig.urls)
config.password = "room secret";                          // optional, interoperates with Trystero's `password`
config.identityPath = "sd:/mygame/identity.key";          // persistent userId
config.limits.maxPeers = 4;                               // see ResourceLimits
config.tls.caBundlePem = /* contents of cacert.pem on the Wii */;
config.clock.syncFromRelays = true;                       // the Wii clock is local time: learn the offset from relays (default)
```

## Documentation

* [Using Wiistero in a project](docs/using.md): pre-built packs, building from source, building locally, per platform
* [Packs: what a pre-built pack is, target IDs, the manifest, the fetch helper](docs/packs.md)
* [Platforms: the Platform SPI, platform modules, writing a new platform](docs/platforms.md)
* [Versioning: `0.27.0r5` and what it means](docs/versioning.md)
* [CI and releases: path-filtered CI, release automation, cross-repository builds](docs/ci.md)
* [Performance: benchmarks and the optimizations behind them](docs/performance.md)
* [Protocol audit and wire formats](docs/protocol/overview.md) – every byte, with the Trystero source it comes from
* [Compatibility: what is and is not supported](docs/protocol/compatibility.md)
* [Testing](docs/testing.md)
* [Design plan](DESIGNPLAN.md): what is still planned (implemented items are documented in the guides above)
* Console ports (Wii, 3DS, Wii U: status, porting notes, hardware testing) are documented in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew/tree/main/docs)
* [Examples](examples/): a console chat and a browser page using Trystero 0.27.0 (console examples are in wiistero-homebrew)

## Games using Wiistero

* **[glimmerdeep-3ds](https://github.com/faqro/glimmerdeep-3ds)/[glimmerdeep-wii](https://github.com/faqro/glimmerdeep-wii)**: a Nintendo 3DS/Nintendo Wii action roguelike with online co-op, built on Wiistero (Nostr / MQTT signaling and cross-play with a browser version using Trystero).

## Repository layout

```
include/wiistero/   public headers (+ spi/: the Platform SPI for platform modules, version.hpp.in)
src/core            room logic, peer sessions, public API       src/protocol  topics, crypto glue, identity, handshake, v3 action frames
src/signaling       WebSocket+TLS, Nostr, MQTT, ws-relay, Supabase, Torrent, Firebase, custom   src/webrtc    libdatachannel backend + Trystero peer semantics
src/crypto          mbedTLS wrappers (AES-GCM, PBKDF2, ECDSA, BIP-340)     src/platform  the core's view of the active platform
platforms/          hosted/ (Windows, Linux, macOS), uwp/ (Windows UWP) and null/ (no network): platform modules, see docs/platforms.md
cmake/              platform loader, version parsing, pack staging (WiisteroPack), fetch helper (WiisteroFetch), dependency patches
scripts/            version tooling, pack builder, layering lint
tests/              unit, golden fixtures, interop + robustness against real Trystero, hardware/ (test kit), bench/, consumer*/
.github/workflows   path-filtered CI, release (packs), see docs/ci.md
```

## Licenses

Wiistero: MIT ([LICENSE](LICENSE)). Trystero is MIT (© Dan Motzenbecker); Wiistero is an independent implementation of its
wire protocol and contains no Trystero source code. Dependencies fetched at build time: mbedTLS (Apache-2.0),
libdatachannel (MPL-2.0) with libjuice (MPL-2.0), usrsctp (BSD) and plog (MIT).
