# Testing a platform

A platform port is trustworthy when the same scenarios that protect the desktop builds pass on it. This page describes the test ladder, from the quick checks you run while
bringing a platform up to the real-hardware release gate. The tests live in the core repository, so a platform repository reuses them instead of copying them.

| Rung | What it proves | Where it runs |
| --- | --- | --- |
| 1. Unit tests | the core's logic, with golden fixtures from the real Trystero packages | the host (or the platform, if host-runnable) |
| 2. Interoperability suite | discovery, handshake, actions and transfers against unmodified Trystero | the host (the reference run) |
| 3. Hardware test kit | the *same* interop scenarios with your platform's peer on the device or emulator | your platform |
| 4. Release gate | the above on a real device, plus soak, TURN and cross-network checks | real hardware |

Rungs 1 and 2 are the core's own test suite ([Building from source](../getting-started/building-from-source.md#running-the-tests)); a new platform does not modify them but
inherits their guarantees, because the core is shared. Rungs 3 and 4 are what a platform adds.

## Rung 1 and 2: the core's tests

```sh
ctest --preset hosted-release                    # unit tests (about 25), no network except one loopback test
cmake --preset null && cmake --build --preset null -j && ctest --preset null    # the core with no real platform
python scripts/check_layering.py                 # no platform names or OS includes in the core
```

### Golden fixtures

```sh
cd tests/interop && npm install                  # pins trystero 0.27.0 and libwebrtc (@roamhq/wrtc)
node ../fixtures/generate.mjs                    # regenerates tests/fixtures/generated/trystero-0.27.0.json
```

The fixtures come straight from the Trystero packages: topic hashes, AES-GCM ciphertexts with and without a password, identity key material and signatures, relay shuffles
and the exact action frames the real wire manager emits. The unit tests check Wiistero byte for byte against them.

### Interoperability and robustness

```sh
cd tests/interop
node run-interop.mjs --both-directions           # every strategy x trickle / non-trickle / password, both offer roles
node run-interop.mjs --public --only PUBLIC      # the same flow over the real public Nostr relays and MQTT brokers
node run-robustness.mjs                          # failure modes
```

Set `WIISTERO_PEER` to the built `wiistero_interop_peer` if it is not in `build/tests/interop`.

`run-interop.mjs` starts local NIP-01 and MQTT servers (the Nostr relay verifies event IDs and BIP-340 signatures), Trystero's own ws-relay server, a Supabase Realtime
(Phoenix) mock, the real `bittorrent-tracker` package and, when Java and `firebase-tools` are installed, the Firebase Realtime Database emulator. It spawns
`wiistero_interop_peer`, joins the room with **unmodified `trystero` / `@trystero-p2p/{mqtt,ws-relay,supabase,torrent,firebase}` 0.27.0** and checks:

* peer and user IDs derived from keys, `onPeerJoin` and `onUserJoin`,
* text, JSON and binary echo both ways, with metadata and targeting,
* 300 KB and 200 KB chunked transfers with checksums,
* request/response both ways, `ping` both ways, and disconnect detection.

`run-robustness.mjs` covers a wrong password, a malformed signaling flood (junk JSON, oversize or undecryptable offers, fake peers), relay restart and rejoin, `maxUsers`
room-full in both directions, `wss://` with an untrusted certificate, a trusted CA and verification off, 500 ordered messages with repeated bulk transfers, and abrupt process death.

Node has no WebRTC, so the Trystero side runs on Google's libwebrtc through `@roamhq/wrtc` (the engine inside Chromium) wrapped by `rtc-shim.mjs`. `selftest-trystero.mjs` checks that
environment with two plain Trystero peers.

If your platform is **host-runnable** (`WIISTERO_PLATFORM_HOST_RUNNABLE ON`), the unit tests and the interop peer are built for it and these suites run directly. Otherwise they run on
the desktop build, and your platform proves itself with rung 3.

## Rung 3: the hardware test kit

The same interoperability scenario (`tests/interop/scenario.mjs`) runs against a peer on your **device**, driven by an orchestrator on your PC:

```
PC:  node tests/hardware/run-hardware.mjs   (orchestrator, runs Trystero locally and a control server)
 ▲
 │ TCP control connection (the device connects OUT to the PC)
 ▼
device:  hardware test agent  (your platform's build of tests/hardware/agent.hpp)
```

The agent connects out to the PC, receives session configurations (strategy, trickle, password, relay URLs, ...), runs the Wiistero peer and streams the protocol lines back.
The scenarios need no changes.

### Writing the agent front end for your platform

`tests/hardware/agent.hpp` is a header-only kit. A platform provides a small `main` that fills in `AgentHooks` and calls `Agent::run(host, port, caBundlePem)`:

```cpp
wiistero_test::AgentHooks hooks;
hooks.platformName = "myplatform";                       // announced to the orchestrator
hooks.log = [](const std::string& s) { /* screen, stdout, a log file */ };
hooks.pump = [] { /* read input, return false to leave (HOME pressed) */ return true; };
hooks.memoryReport = [] { return std::string("heap=..."); };       // optional, used by --bench
hooks.updateMs = 5;
wiistero_test::Agent(hooks).run(host, port, caBundle);
```

Add `tests/hardware`, `tests/interop` and the core's `src/` to the include path (the kit uses `platform/platform.hpp`). `tests/hardware/desktop_main.cpp` is the smallest example;
wiistero-homebrew's `tests/hardware/{wii,3ds,wiiu,vita}_main.cpp` and wiistero-mobile's `{android,ios}_main.*` are real ones. The control protocol (text lines over TCP: `SESSION`,
`ABORT`, `BENCH`, `PING`, `QUIT` one way; `AGENT`, protocol lines, `SESSION_END`, `BENCH`, `PONG` the other) is documented at the top of `agent.hpp`.

The agent also exists as a desktop build (`wiistero_hwtest_agent`) that CI runs to keep the orchestrator and the agent protocol honest:

```sh
cd tests/hardware
node rehearse.mjs --quick                        # desktop agent + orchestrator over loopback
```

### Running the orchestrator

You need a PC on the **same LAN** as the device with Node.js 18 or newer (22 recommended) and the core repository:

```sh
git clone https://github.com/faqro/wiistero && cd wiistero/tests/interop && npm install
cd ../hardware
node run-hardware.mjs                  # prints this PC's LAN address and waits for the device
```

Then start the agent on the device. It connects to the PC, which runs every scenario. The orchestrator opens the control port (default 7777) and two local signaling servers on
random ports: allow `node` through the firewall for *private* networks.

| Scenario | What it proves |
| --- | --- |
| `nostr trickle`, `nostr non-trickle`, `nostr password room` | discovery over a Nostr relay, authenticated handshake, text/JSON/binary/metadata echo, broadcast, 300 KB and 200 KB chunked transfers, request/response, ping, disconnect detection, with and without trickle ICE and with a room password |
| `mqtt ...` (the same three) | the same over an MQTT 3.1.1 broker |

| Option | Effect |
| --- | --- |
| `--quick` | skip the password scenarios (slow devices need a while for the 600 000-iteration key derivation) |
| `--strategy nostr` / `mqtt` | one strategy only |
| `--both-directions` | repeat until the device has been the offerer *and* the answerer (peer IDs are random; the lower one offers) |
| `--public` | also run against the **public** relays with the library defaults (`wss://` with certificate verification) |
| `--timeout-scale 3` | multiply every wait; the default 3 suits a console, raise it on a slow network |
| `--lan-ip 192.168.1.50` | the PC address the device can reach, when the PC has several |
| `--turn-url turn:host:3478 --turn-user u --turn-pass p` | add a **TURN-assisted** scenario (`iceTransportPolicy=relay` on both sides) |
| `--bench` | crypto and memory benchmark on the device (PBKDF2, ECDSA, SHA-256, AES-GCM, heap) and exit |
| `--manual` | do not run scenarios; keep the device in a room and serve a browser page |
| `--debug`, `--show-lines`, `--rtc-verbose` | print the device's log, protocol lines, or every ICE/DTLS/SCTP packet |
| `--fix-clock` | test the manual clock-offset path |

A passing run ends with `ALL HARDWARE SCENARIOS PASSED` and exit code 0. On failure the orchestrator prints what the device itself reported (`peer reported:`).

### Browser to device

```sh
node run-hardware.mjs --manual                 # a local relay on your LAN
node run-hardware.mjs --manual --public        # the public relays instead
```

Open the printed `http://<pc>:8080/?...` URL in a browser on any machine of the LAN (the page loads unmodified **Trystero 0.27.0** from esm.sh) and click *Join*. Buttons send text,
JSON, binary, a 300 KB blob, pings and requests, and ask the device for 200 KB or to leave. Everything the device receives is echoed on screen and in the terminal.

* **STUN-only across NATs:** use `--manual --public` and open the page from a different network (for example a phone on mobile data). The peers can only meet through server-reflexive candidates.
* **TURN-assisted:** add `--turn-url ... --relay-only`. A quick server: `docker run --network host coturn/coturn -n --lt-cred-mech --realm test -u u:p --listening-port 3478`.

### Emulators

The identical code runs in emulators, which is what development and CI use: Dolphin (Wii), Azahar (3DS), Cemu (Wii U), Vita3K (PS Vita), the Android emulator (an x86_64 AVD) and the iOS simulator. In an
emulator `host=127.0.0.1` reaches the orchestrator on the host (the Android emulator is the exception: use the PC's LAN address). Per-platform instructions are on the
[platform pages](../platforms/README.md). Emulators prove the code, not the device: they cannot show real Wi-Fi behaviour, CPU speed, memory pressure or the real clock.

### Troubleshooting the kit

| Symptom | Likely cause |
| --- | --- |
| the agent prints `connect failed` | wrong `host=`, PC firewall, different subnets, or Wi-Fi client isolation. (An emulator's `127.0.0.1` can be the emulator itself) |
| connected, but a scenario times out before `SELF` | the PC's firewall blocks the device from the relay port; allow `node` on private networks |
| `RELAY ... connected` but no peer joins | clock far off and the relay sends no `Date` header: use `--fix-clock` or `clock.offsetSeconds` |
| `peer-connect-failed ... configure TURN` | the devices cannot reach each other over UDP (AP isolation, VPN, an emulator behind two NATs): same Wi-Fi, a real device, or TURN |
| `--public` scenarios fail with `relay-failed` | a missing or stale CA bundle, or the device clock is years off (certificate validity) |

## Rung 4: the release gate

Before a platform is called ✅, run the scenarios on a **real device** and record the results (copy the checklist into the pull request or release notes):

- [ ] `nostr` scenarios pass (trickle, non-trickle, password), both offer directions (`--both-directions`)
- [ ] `mqtt` scenarios pass (the same set)
- [ ] `--public` passes (default relays, `wss://` verification, no `verifyPeer = false`)
- [ ] browser to device on the LAN (`--manual`)
- [ ] STUN-only across two networks (`--manual --public`)
- [ ] TURN-assisted (`--turn-url ... --relay-only`)
- [ ] `--bench`: record `pbkdf2_600k_ms` (it drives the "use a password room?" advice) and the heap figures
- [ ] a 10-minute soak: leave `--manual` running; confirm nothing crashed and memory (`--bench` after) did not grow

Repeat the gate before each release of the platform. The Wii and 3DS have passed it; the other platforms' status is on the [platform pages](../platforms/README.md).

## Consumer import tests

These check that games can *use* a build, not only that it works:

```sh
cmake -S tests/consumer -B build-consumer -DFETCHCONTENT_SOURCE_DIR_WIISTERO=$PWD                  # a game building Wiistero from source
cmake --build build --target wiistero_pack
cmake -S tests/consumer-pack -B build-consumer-pack -DCMAKE_PREFIX_PATH=$PWD/build/pack/stage        # a game using a staged pack
cmake -S tests/consumer-fetch -B build-consumer-fetch -DWIISTERO_TARGET=linux-x64-gnu -DWIISTERO_TAG=v0.27.0a7 \
      -DWIISTERO_BASE_URL=file:///path/to/dir-with-the-tag-folder                                   # WiisteroFetch.cmake against a local "release"
```

A platform repository's CI should at least build the library, build its test app, stage the pack and link a test game against the pack without compiling Wiistero
(`tests/consumer-pack` is that game).

## What is not covered

Real hardware for the platforms that have not passed the gate, and browsers other than libwebrtc-in-Node (the `--manual` page is how you test a real browser). The Supabase,
Torrent and Firebase strategies are verified against local servers only (a Phoenix mock, `bittorrent-tracker`, the Firebase emulator), never against the public services.

`tests/fixtures/tls/` holds a self-signed **test-only** certificate and key for the `wss://` scenarios. They protect nothing.
