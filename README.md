# Wiistero

**A native C++ networking library for Nintendo Wii and Nintendo 3DS that ports the [Trystero](https://github.com/dmotz/trystero) 0.27.0 wire protocol.**

A browser app using the unmodified `trystero` (Nostr) or `@trystero-p2p/mqtt` npm package and a game built with Wiistero. One shared C++ core; the operating-system layer is a small per-platform backend ([docs/platforms.md](docs/platforms.md)): `desktop`, `wii` and `3ds`.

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
| Protocol compatibility with Trystero 0.27.0 (Nostr + MQTT, encryption, identities, handshake, v3 actions) | **Implemented and verified** against the real packages on desktop (Windows/MinGW and Linux/GCC 11) |
| Cross-play verified | unmodified Trystero on Google's libwebrtc ↔ Wiistero, both offer directions, trickle/non-trickle, password rooms, local **and real public** relays/brokers with TLS verification |
| Nintendo Wii (devkitPPC / libogc) | **Builds in CI and runs in the Dolphin emulator** with the complete WebRTC stack, passing the interop scenarios against unmodified Trystero (Nostr and MQTT, trickle/non-trickle, password rooms, both offer directions, public relays over `wss://`). **Not yet run on real hardware**: the test kit is ready, see [docs/hardware-testing.md](docs/hardware-testing.md) and [docs/wii.md](docs/wii.md) |
| Nintendo 3DS (devkitARM / libctru) | **Builds and runs in the Azahar emulator** with the complete WebRTC stack, passing the interop scenarios against unmodified Trystero (Nostr and MQTT, trickle/non-trickle, password rooms, both offer directions, public relays over `wss://`). **Not yet run on a real 3DS**: see [docs/3ds.md](docs/3ds.md) |

The release-blocking test from the design plan (*an unmodified browser Trystero ↔ real Wii hardware*) is the one remaining
gate for the Wii; run it with `tests/hardware/` (the SD card layout is published by CI as the `wiistero-hwtest-wii` artifact).

## Importing the library (from GitHub)

```cmake
include(FetchContent)
FetchContent_Declare(wiistero
    GIT_REPOSITORY https://github.com/<owner>/wiistero.git
    GIT_TAG        v0.27.0)                 # or a commit hash
FetchContent_MakeAvailable(wiistero)       # downloads mbedTLS and libdatachannel as well

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

Requirements: CMake ≥ 3.21, a C++17 compiler (GCC/Clang/MSVC, or devkitPPC for the Wii / devkitARM for the 3DS: pass
`-DCMAKE_TOOLCHAIN_FILE=<wiistero>/cmake/WiiToolchain.cmake` or `<wiistero>/cmake/3DSToolchain.cmake`; the platform
backend is chosen from the toolchain, see [docs/platforms.md](docs/platforms.md)). On the 3DS also link `ctru m`. Options: `WIISTERO_FETCH_DEPS=OFF` to provide your own
mbedTLS/libdatachannel targets, `WIISTERO_BUILD_WEBRTC=OFF` for a signaling-only build. `tests/consumer/` is a working example.

## What you get

* **Room API**: `Client` / `Room` / `Action` / `RequestAction`, `getSelf/getPeers/getUsers/ping/leave`, events
  `onPeerJoin/Leave`, `onUserJoin/Leave`, `onError`, `onConnectionState`, `onRelayState`.
* **Actions**: text, JSON and binary payloads, broadcast and targeted sends, metadata, progress, receive gates,
  cancellation, chunked transfers up to the configured limit, request/response.
* **Signaling**: Nostr (30 default relays, same per-app selection as Trystero) and MQTT-over-WebSocket (4 default brokers), `ws://` and `wss://` with
  certificate verification, automatic reconnect with back-off.
* **Security**: AES-256-GCM signaling encryption, optional PBKDF2 room passwords, ECDSA P-256 endpoint and user
  identities, DTLS-bound dual-signature handshake – a peer is invisible until verified. User identities import/export in
  Trystero's `trystero_uk_…` format and persist via `identityPath`.
* **ICE**: Google ×3 + Cloudflare STUN by default; add STUN/TURN, replace the list, relay-only policy, gathering timeout.
* **Signaling backends**: one initialized `Client` serves both Nostr and MQTT; `setStrategy(strategy, relayUrls)` switches the backend for rooms joined from then on (see [docs/3ds.md](docs/3ds.md#switching-nostr--mqtt-at-run-time)).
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

* [Protocol audit and wire formats](docs/protocol/overview.md) – every byte, with the Trystero source it comes from
* [Compatibility: what is and is not supported](docs/protocol/compatibility.md)
* [Platform backends: how the shared core and the desktop / Wii / 3DS backends fit together](docs/platforms.md)
* [Nintendo Wii port: status, porting notes, known gaps](docs/wii.md)
* [Nintendo 3DS port: status, porting notes, known gaps](docs/3ds.md)
* [Hardware testing: how to run the Wii ↔ Trystero release gate yourself](docs/hardware-testing.md)
* [Testing](docs/testing.md)
* [Examples](examples/): console chat, a Wii example, a 3DS example, a browser page using Trystero 0.27.0

## Games using Wiistero

* **[glimmerdeep-3ds](https://github.com/faqro/glimmerdeep-3ds)/[glimmerdeep-wii](https://github.com/faqro/glimmerdeep-wii)**: a Nintendo 3DS/Nintendo Wii action roguelike with online co-op, built on Wiistero (the 3DS backend, Nostr / MQTT signaling and cross-play with a browser version using Trystero).

## Repository layout

```
include/wiistero/   public headers        src/core       room logic, peer sessions, public API
src/protocol        topics, crypto glue, identity, handshake, v3 action frames
src/signaling       WebSocket+TLS, Nostr, MQTT          src/webrtc   libdatachannel backend + Trystero peer semantics
src/crypto          mbedTLS wrappers (AES-GCM, PBKDF2, ECDSA, BIP-340)
src/platform        platform.hpp (the interface) + one module per target: desktop/, wii/ (libogc), 3ds/ (libctru),
                    common/ (shared console helpers); each has a platform.cmake, see docs/platforms.md
tests/              unit, golden fixtures, interop + robustness against real Trystero, hardware/ (Wii test agent + orchestrator)
```

## Licenses

Wiistero: MIT ([LICENSE](LICENSE)). Trystero is MIT (© Dan Motzenbecker); Wiistero is an independent implementation of its
wire protocol and contains no Trystero source code. Dependencies fetched at build time: mbedTLS (Apache-2.0),
libdatachannel (MPL-2.0) with libjuice (MPL-2.0), usrsctp (BSD) and plog (MIT).
