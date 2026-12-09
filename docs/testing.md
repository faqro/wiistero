# Testing

Windows (MSYS2/MinGW GCC 13) and Linux (Ubuntu 22.04, GCC 11, CMake 3.22) are the tested hosts; the full unit, interop and
robustness suites pass on both. The macOS sources were compiled for `arm64-macos` with Clang and libc++ (through `zig c++`) and the UWP build was built and linked with MSVC locally, but no macOS binary has been run during development: CI (`macos-15`, `macos-15-intel`) is where the macOS unit, interop and robustness suites run. UWP binaries cannot be run unpackaged (see [platforms.md](platforms.md#uwp-windows-uwp)).

```sh
cmake --preset hosted-release                                  # fetches mbedTLS + libdatachannel (or: cmake -S . -B build -G Ninja ...)
cmake --build --preset hosted-release -j
ctest --preset hosted-release                                  # 25 unit tests, no network needed except one loopback test
cmake --preset null && cmake --build --preset null -j && ctest --preset null   # the core with no real platform
python scripts/check_layering.py                               # no platform names / OS includes in the core
python scripts/test_wiistero_version.py                        # version tooling (cd scripts first)
```

Which CI job runs on which change: [ci.md](ci.md).

## Golden fixtures

```sh
cd tests/interop && npm install                  # pins trystero 0.27.0 + libwebrtc (@roamhq/wrtc)
node ../fixtures/generate.mjs                    # regenerates tests/fixtures/generated/trystero-0.27.0.json
```

The fixtures come straight from the Trystero packages (topic hashes, AES-GCM ciphertexts with and without a password,
identity key material and signatures, relay shuffles, the exact action frames the real wire manager emits).

## Interoperability (the important ones)

```sh
cd tests/interop
node run-interop.mjs --both-directions           # every strategy × trickle / non-trickle / password, both offer roles
node run-interop.mjs --public --only PUBLIC      # same flow over the real public Nostr relays and MQTT brokers
node run-robustness.mjs                          # failure modes (see below)
```

Set `WIISTERO_PEER` to the built `wiistero_interop_peer` if it is not in `build/tests/interop` (for example with a preset build).

`run-interop.mjs` starts local NIP-01 / MQTT servers (the Nostr relay verifies event ids and BIP-340 signatures) and Trystero's own
ws-relay server, a Supabase Realtime (Phoenix) mock, the real `bittorrent-tracker` package and, when Java and `firebase-tools` are installed (or an emulator already listens on `WIISTERO_FIREBASE_EMULATOR`, default `127.0.0.1:9000`), the Firebase Realtime Database emulator (a full run skips Firebase otherwise; `--strategy firebase` requires it),
spawns `wiistero_interop_peer`, joins the room with **unmodified `trystero` / `@trystero-p2p/{mqtt,ws-relay,supabase,torrent,firebase}` 0.27.0**, and checks:
peer/user IDs derived from keys, `onPeerJoin`/`onUserJoin`, text/JSON/binary echo both ways with metadata and
targeting, 300 KB / 200 KB chunked transfers with checksums, request/response both ways, `ping` both ways, and
disconnect detection.

`run-robustness.mjs`: wrong password, malformed signaling flood (junk JSON, oversize/undecryptable offers, fake peers),
relay restart + rejoin, `maxUsers` room-full in both directions, `wss://` with an untrusted certificate / trusted CA /
verification off, 500 ordered messages + repeated bulk transfers, abrupt process death.

### About the Trystero side in Node

Node has no WebRTC. The tests use Google's libwebrtc through `@roamhq/wrtc` (the same engine as Chromium) wrapped by
`rtc-shim.mjs`, which only adds the implicit `setLocalDescription()` Trystero expects. (`node-datachannel`'s polyfill
negotiates eagerly and does not work with Trystero's offerer path; `selftest-trystero.mjs` checks the environment with
two plain Trystero peers.)

## Hardware tests (consoles)

The same interop scenario (`tests/interop/scenario.mjs`) runs against a peer on a **console**, driven by an orchestrator on
your PC (`tests/hardware/run-hardware.mjs`): the console app (for the Wii, 3DS and Wii U in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew),
which builds it from this repository's `tests/hardware/agent.hpp`) connects *out* to the PC,
receives session configs and streams the peer's protocol lines back, so the scenarios need no changes. Procedure,
options and the release-gate checklist: `docs/hardware-testing.md` in wiistero-homebrew.

The agent also exists as a **desktop build** (`wiistero_hwtest_agent`) that CI runs to keep the orchestrator and
agent protocol honest:

```sh
cd tests/hardware
node rehearse.mjs --quick                        # desktop agent + orchestrator over loopback
```

## Consumer import tests

```sh
cmake -S tests/consumer -B build-consumer -DFETCHCONTENT_SOURCE_DIR_WIISTERO=$PWD   # a game building Wiistero from source
cmake --build build --target wiistero_pack
cmake -S tests/consumer-pack -B build-consumer-pack -DCMAKE_PREFIX_PATH=$PWD/build/pack/stage   # a game using a staged pack
cmake -S tests/consumer-fetch -B build-consumer-fetch -DWIISTERO_TARGET=linux-x64-gnu -DWIISTERO_TAG=v0.27.0a4 \
      -DWIISTERO_BASE_URL=file:///path/to/dir-with-the-tag-folder                    # WiisteroFetch.cmake against a local "release"
```

## Benchmarks

`cmake --preset bench` builds `wiistero_bench` ([performance.md](performance.md)).

## What is not covered

Real console **hardware** (the tooling is ready), and browsers other than
libwebrtc-in-Node (`tests/hardware/browser.html`, served by `run-hardware.mjs --manual`, tests a real browser against a console
or the desktop agent). The Supabase, Torrent and Firebase strategies are verified against local servers only (a Phoenix mock, `bittorrent-tracker`, the Firebase emulator), never against the public services.

`tests/fixtures/tls/` holds a self-signed **test-only** certificate and key for the `wss://` scenarios. They protect nothing.
