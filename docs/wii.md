# Nintendo Wii port

## Status (read this first)

| Piece | State |
| --- | --- |
| Protocol, crypto, signaling, actions, room logic | **Verified on desktop** (Windows/MinGW) against Trystero 0.27.0 |
| Platform layer for libogc (`src/platform/wii/platform_wii.cpp`) | **Written, not compiled or run**: no devkitPPC toolchain was available when it was written |
| devkitPPC toolchain file, mbedTLS Wii config | **Written, not exercised** |
| WebRTC engine on the Wii (libdatachannel → libjuice, usrsctp, mbedTLS on libogc sockets) | **Not ported / not verified.** This is the feasibility risk named in the design plan |
| Real Wii hardware ↔ browser test | **Not done** |

Do not treat Wiistero as Wii-ready until the hardware test in the checklist below passes. Everything that can be
verified without a console (and without devkitPPC) has been, on the desktop build, which uses the same core.

## Building (once the toolchain is installed)

```sh
export DEVKITPRO=/opt/devkitpro          # devkitPro pacman group: wii-dev
cmake -S . -B build-wii -DCMAKE_TOOLCHAIN_FILE=cmake/WiiToolchain.cmake \
      -DWIISTERO_BUILD_TESTS=OFF -DWIISTERO_BUILD_TOOLS=OFF
cmake --build build-wii
```

From a game, use `FetchContent` (see the README) and pass the same toolchain file for the whole project. Link
`libwiistero.a` and the Wii libraries (`fat`, `wiiuse`, `bte`, `ogc`, `m`) – see `examples/CMakeLists.txt`.

## Porting checklist (in this order)

1. **Toolchain smoke test.** Build the static library with `-DWIISTERO_BUILD_WEBRTC=OFF`. Expected issues: none in the
   protocol code (C++17, no exceptions required except in the WebRTC backend), mbedTLS needs
   `cmake/wiistero_mbedtls_config_wii.h` (selected automatically when `WII` is set).
2. **Networking.** Verify `networkInit()` (async `net_init`), DNS (`net_gethostbyname`), blocking `net_connect` then
   non-blocking I/O, `net_send`/`net_recv` error codes (`-EAGAIN`…). Test with `basic-room/wii_main.cpp` using
   `WiisteroConfig::strategy = MQTT` and a local plain-`ws://` broker before touching TLS.
3. **TLS.** The Wii has no trust store. Ship Mozilla's `cacert.pem` on the SD card (`tls.caBundlePem`) or point at
   your own relays. Certificate validation needs a correct console clock (set it in the Wii menu). `tls.verifyPeer=false`
   is available for debugging and is *not* recommended: signaling payloads are end-to-end encrypted, but an
   unverified relay can still censor/deny service.
4. **Entropy.** The Wii exposes no documented hardware RNG. `platform_wii.cpp` seeds from CPU-timing jitter, the
   console ID and the time base only so that mbedTLS can start. **Feed more entropy** from controller input timing with
   `wiistero::addEntropy()` before `Client::initialize()` (the internal CSPRNG is a CTR-DRBG, so all additions are
   mixed in). Key generation uses this RNG.
5. **WebRTC backend.** Port in this order: libjuice (UDP sockets, `poll()` → `net_poll`/`net_select`), usrsctp
   (`SCTP_STDINT_INCLUDE`, big-endian, no raw sockets – it runs over the DTLS transport), libdatachannel
   (`USE_MBEDTLS=ON NO_MEDIA=ON NO_WEBSOCKET=ON`, thread pool sizes, `std::thread` on libogc pthreads). Verify UDP
   hole punching and a DTLS handshake against a browser **before** debugging Wiistero. If libdatachannel cannot be
   ported at reasonable cost, implement another `webrtc::RtcConnection` (the backend interface in
   `src/webrtc/webrtc_backend.hpp` is the only coupling point) rather than inventing a non-WebRTC transport.
6. **Memory and CPU.** Start with `limits.maxPeers = 2..4`, `maxMessageBytes = 256 KiB`, `maxReceiveBytes = 1 MiB`.
   Password-protected rooms derive their key with 600 000 PBKDF2 iterations (≈10-15 s on the PowerPC, off the game
   thread); prefer no password for casual rooms or derive once and share the room code instead.
7. **Hardware test (release gate).** Unmodified Phaser + Trystero 0.27.0 ↔ Wii: same `appId`/room/strategy, both
   directions of connection, text + binary messages, disconnect detection, STUN-only and TURN-assisted.

## Threading model

`Client::update()` is the only place callbacks run, so game code never executes on a network thread:

* worker thread: relays, TLS, timers, handshake, actions
* libdatachannel threads: ICE/DTLS/SCTP (they only post work to the worker)
* game thread: your loop calling `client.update()`

`WiisteroConfig::useWorkerThread = false` runs the engine inside `update()` instead (single-threaded; blocking DNS/
connect still happen on short-lived helper threads).

## Wii-specific notes

* Persist the identity with `identityPath = "sd:/…/identity.key"` (libfat). The same file contents import into a
  browser via `importUserIdentity`.
* mDNS `.local` ICE candidates from browsers are not resolvable by libjuice; on a LAN rely on server-reflexive candidates
  or expose host candidates in the browser.
* Only IPv4 is used by libogc.
