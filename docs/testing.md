# Testing

Windows (MSYS2/MinGW GCC 13) and Linux (Ubuntu 22.04, GCC 11, CMake 3.22) are the tested hosts; the full unit, interop and
robustness suites pass on both. MSVC and macOS are untested.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release        # fetches mbedTLS + libdatachannel
cmake --build build -j
ctest --test-dir build --output-on-failure                     # 23 unit tests, no network needed except one loopback test
```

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
node run-interop.mjs --both-directions           # nostr + mqtt × trickle / non-trickle / password, both offer roles
node run-interop.mjs --public --only PUBLIC      # same flow over the real public Nostr relays and MQTT brokers
node run-robustness.mjs                          # failure modes (see below)
```

`run-interop.mjs` starts local NIP-01 / MQTT servers (the Nostr relay verifies event ids and BIP-340 signatures),
spawns `wiistero_interop_peer`, joins the room with **unmodified `trystero`/`@trystero-p2p/mqtt` 0.27.0**, and checks:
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

## Hardware tests (Wii)

The same interop scenario (`tests/interop/scenario.mjs`) runs against a peer on a **console**, driven by an orchestrator on
your PC (`tests/hardware/run-hardware.mjs`): the Wii app (`tests/hardware/wii_main.cpp`) connects *out* to the PC,
receives session configs and streams the peer's protocol lines back, so the scenarios need no changes. Procedure,
options and the release-gate checklist: [hardware-testing.md](hardware-testing.md).

Three ways to run the agent: on a Wii, in the **Dolphin** emulator (the real PowerPC `boot.dol`; how it was verified,
see [wii.md](wii.md)), and as a **desktop build** (`wiistero_hwtest_agent`) that CI runs to keep the orchestrator and
agent protocol honest:

```sh
cd tests/hardware
node rehearse.mjs --quick                        # desktop agent + orchestrator over loopback
```

## Consumer import test

```sh
cmake -S tests/consumer -B build-consumer -DFETCHCONTENT_SOURCE_DIR_WIISTERO=$PWD   # a game importing Wiistero
```

## What is not covered

Real Wii **hardware** (the tooling is ready: [hardware-testing.md](hardware-testing.md)), and browsers other than
libwebrtc-in-Node (`tests/hardware/browser.html`, served by `run-hardware.mjs --manual`, tests a real browser against the
Wii or the desktop agent).

`tests/fixtures/tls/` holds a self-signed **test-only** certificate and key for the `wss://` scenarios. They protect nothing.
