# Building Wiistero from source

Most games should use a [pre-built pack](installation.md) and never build Wiistero. Build it yourself when you want to change Wiistero,
change its build options, debug into it, or work on a platform module.

## Requirements

* CMake 3.21 or newer and a C++17 compiler: GCC 11+, Clang, MSVC 2019+ (the tested desktop hosts are MSYS2/MinGW GCC 13 and Ubuntu 22.04 with GCC 11).
* Git and network access: the build downloads mbedTLS and libdatachannel (with libjuice, usrsctp and plog) with `FetchContent`.
* Optional, for the interoperability tests: Node.js 18 or newer.

## Desktop build

```sh
git clone https://github.com/faqro/wiistero && cd wiistero
cmake --preset hosted-release                  # or: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build --preset hosted-release -j
ctest --preset hosted-release                  # the unit tests; no network needed except one loopback test
```

The result is the static library `libwiistero.a` (or `wiistero.lib`) and, for a top-level desktop build, the examples
(`build/hosted-release/examples/basic_room`, `first_game`), the unit tests and the interoperability peer.

### Presets

| Preset | What it does |
| --- | --- |
| `hosted-release`, `hosted-debug` | the desktop platform (Windows, Linux, macOS) in `build/hosted-release` and `build/hosted-debug` |
| `macos-arm64`, `macos-x64`, `macos-universal` | macOS builds with deployment target 11.0 (macOS hosts only) |
| `null` | the core with no network at all, to prove it needs no real platform; runs the unit tests |
| `bench` | `hosted-release` plus the microbenchmarks |
| `pack` (a build preset) | stages the pack: `cmake --build --preset pack` |

Use `-G Ninja` (or your generator of choice) with `cmake -S . -B build` if you do not use presets. MSYS2 with GNU make needs
`-DCMAKE_DEPENDS_USE_COMPILER=OFF`.

## Build options

| Option | Default | Meaning |
| --- | --- | --- |
| `WIISTERO_PLATFORM` | `hosted` | the platform module: `hosted` (Windows, Linux, macOS), `uwp`, `null` |
| `WIISTERO_PLATFORM_MODULE_DIR` | | build with a platform module from any directory ([platform development](../platform-development/README.md)) |
| `WIISTERO_FETCH_DEPS` | `ON` | `OFF`: provide your own `MbedTLS::MbedTLS` and `datachannel-static` targets |
| `WIISTERO_BUILD_WEBRTC` | `ON` | `OFF`: signaling-only build, no libdatachannel |
| `WIISTERO_BUILD_TESTS` | on for a desktop top-level build | the unit tests |
| `WIISTERO_BUILD_TOOLS` | the same | the interoperability peer (`tests/interop`) |
| `WIISTERO_BUILD_EXAMPLES` | the same | `basic_room` and `first_game` |
| `WIISTERO_BUILD_HARDWARE_TEST` | the same | the hardware test agent's desktop build |
| `WIISTERO_BUILD_BENCH` | `OFF` | microbenchmarks |

The platform is chosen by whoever configures the build, never by the core. For other platforms see the [platform pages](../platforms/README.md).

## Making a pack

```sh
cmake --build --preset pack                    # stages build/hosted-release/pack/stage
```

The stage directory is a usable pack: point `-DCMAKE_PREFIX_PATH` at it from your game, exactly like a downloaded pack. To produce
the release archives (archive, `.pack.json` manifest, `.sha256`):

```sh
python scripts/make_pack.py --stage build/hosted-release/pack/stage --target linux-x64-gnu --out dist --git <url> --tag v0.27.0a7 --commit <sha>
```

What is in a pack and how the manifest looks: [Packs](../reference/packs.md).

## Running the tests

```sh
ctest --preset hosted-release                                          # unit tests
cmake --preset null && cmake --build --preset null -j && ctest --preset null   # the core with no real platform
python scripts/check_layering.py                                       # the core names no platform and includes no OS headers
python scripts/test_wiistero_version.py                                # version tooling tests (run from the scripts directory)
```

The **interoperability suite** checks Wiistero against the real Trystero packages; it is the test that proves wire compatibility:

```sh
cd tests/interop && npm install                  # pins trystero 0.27.0 and libwebrtc (@roamhq/wrtc)
node run-interop.mjs --both-directions           # every strategy x trickle / non-trickle / password, both offer roles
node run-robustness.mjs                          # failure modes: wrong password, junk signaling, relay restart, TLS trust, ...
```

[Testing a platform](../platform-development/testing.md) explains the full test ladder, including golden fixtures, public-relay runs and the
console test kit.

## Using your build in a game

* **As a pack:** stage it and use `CMAKE_PREFIX_PATH` ([Installation](installation.md)).
* **From a checkout, without staging:** `-DFETCHCONTENT_SOURCE_DIR_WIISTERO=<checkout>` in the game's configure command makes `FetchContent` use
  your working tree instead of cloning.
* **A platform repository against a local core:** `-DWIISTERO_CORE_DIR=<checkout>` in the platform repository's configure command.

## Repository layout

```
include/wiistero/   public headers; spi/ holds the Platform SPI, version.hpp.in the generated version header
src/core            room logic, peer sessions, the public API implementation
src/protocol        topics, crypto glue, identity, handshake, v3 action frames
src/signaling       WebSocket + TLS, Nostr, MQTT, ws-relay, Supabase, Torrent, Firebase, custom
src/webrtc          the libdatachannel backend and Trystero's peer semantics
src/crypto          mbedTLS wrappers (AES-GCM, PBKDF2, ECDSA, BIP-340)
src/platform        the core's view of the active platform
platforms/          hosted/ (Windows, Linux, macOS), uwp/ and null/: platform modules
cmake/              platform loader, version parsing, pack staging (WiisteroPack), fetch helper (WiisteroFetch), dependency patches
scripts/            version tooling, the pack builder, the layering lint
tests/              unit, golden fixtures, interop and robustness against Trystero, hardware/ (test kit), bench/, consumer*/
examples/           basic-room, first-game, browser-interoperability
```

The core (`src/`, `include/`, `cmake/`) names no platform. Everything that touches an operating system lives in a platform module
([Platform development](../platform-development/README.md#the-layering-rule)).
