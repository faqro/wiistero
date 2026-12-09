# Using Wiistero in a project

Wiistero is consumed as the CMake target `wiistero::wiistero` (C++17, a static library plus its dependencies). You can get it in
three ways; all of them end with the same `target_link_libraries(mygame PRIVATE wiistero::wiistero)`.

| | Pre-built pack | Build from source (`FetchContent`) | Local build |
| --- | --- | --- | --- |
| Compiles Wiistero, mbedTLS, libdatachannel? | **No** | yes, in your build | yes, once |
| Needs the platform's toolchain? | only to build *your* game | yes | yes |
| Pin | git URL + release tag | git URL + tag (or commit) | your checkout |
| Best for | games, CI | when you need to patch or change options | developing Wiistero or a platform module |

There is **no registry**. A component (a pack, a platform module) is identified by *where its source lives and which tag you
want*: a git URL and a tag. Nothing has to be registered anywhere for a repository to work.

## 1. Pre-built packs

A pack is one target's complete library: headers, static libraries in link order, a CMake config file and a manifest. Every
release of the core publishes the hosted targets; [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) publishes
`wii-ppc`, `3ds-armv6k` and `wiiu-ppc` and [wiistero-mobile](https://github.com/faqro/wiistero-mobile) the Android and iOS targets
for the same version tag; any other platform repository publishes its own targets the same way
([packs.md](packs.md) lists the target IDs and the file layout).

### With CMake (recommended)

Copy [`cmake/WiisteroFetch.cmake`](../cmake/WiisteroFetch.cmake) into your project (it is a single file) and:

```cmake
cmake_minimum_required(VERSION 3.21)
project(mygame LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

include(cmake/WiisteroFetch.cmake)
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a4)      # hosted targets: published by github.com/faqro/wiistero
# wiistero_use_prebuilt(TARGET wii-ppc TAG v0.27.0a4)         # console targets: github.com/faqro/wiistero-homebrew
# wiistero_use_prebuilt(TARGET android-arm64-v8a TAG v0.27.0a4)   # mobile targets (android-*, ios-*): github.com/faqro/wiistero-mobile
# wiistero_use_prebuilt(TARGET vita-armv7 GIT https://github.com/someone/wiistero-vita TAG v0.27.0a4)   # any other platform (hypothetical example)

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

What it does: derives `https://github.com/<owner>/<repo>/releases/download/<tag>/wiistero-<version>-<target>.pack.json` from the
URL and tag, checks that the manifest is for the target you asked for, downloads the archive and verifies its SHA-256, unpacks it
into `<build>/_wiistero/<target>-<tag>` (reused on later configures) and calls `find_package(wiistero CONFIG)` on it.

| Argument | Meaning |
| --- | --- |
| `TARGET <id>` | required: `windows-x64`, `linux-x64-gnu`, `wii-ppc`, `3ds-armv6k`, ... |
| `GIT <url>` | the repository that publishes the pack; default: the first-party repository for the target |
| `TAG <tag>` | the release tag. Without it the newest *stable* tag is used (`git ls-remote`); add `PRE` to allow `a`/`b`/`rc`. **Pin a tag in real projects** |
| `SHA256 <hash>` | the archive hash you expect (from the manifest, or a lock file you keep); a mismatch means the tag was moved |
| `BASE_URL <url>` | where the release assets live for hosts that are not GitHub (`<url>/<tag>/<asset>`) |
| `VARIANT <name>` | pack variant, if the repository publishes several |
| `MODE source` | build the repository at the tag with `FetchContent` instead of downloading a pack |
| `DEST <dir>` | where to unpack |

Cross-compiling for a console: pass the console's toolchain file when you configure *your* project (the pack only contains static
libraries; it brings no toolchain). For the Wii, 3DS and Wii U that is `toolchains/WiiToolchain.cmake` / `toolchains/3DSToolchain.cmake` / `toolchains/WiiUToolchain.cmake`
from wiistero-homebrew, or devkitPro's own. The pack's link line already contains the platform libraries (`ogc m`, `ctru m`, `wut m`) and
the `--wrap` options.

### Without the helper

Download and unpack a release asset yourself (`wiistero-<version>-<target>.tar.xz`, `.zip` for Windows) and point CMake at it:

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/unpacked/pack
```
```cmake
find_package(wiistero 0.27 CONFIG REQUIRED)         # 0.27 = the Trystero protocol version; any 0.27.0<stage><N> release matches
message(STATUS "Wiistero ${wiistero_VERSION_STRING}")   # the full release version, e.g. 0.27.0a4
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

`find_package` versions are numeric, so they select the *protocol* version; the full release version is `wiistero_VERSION_STRING`.

### Plain Makefiles (Nintendo 3DS / devkitARM)

The `3ds-armv6k` pack contains `wiistero.mk` at its root:

```make
include path/to/wiistero-3ds-pack/wiistero.mk
CXXFLAGS += $(WIISTERO_CXXFLAGS)
LDFLAGS  += $(WIISTERO_LDFLAGS)
LIBS     += $(WIISTERO_LIBS)
```

### Updating

Change the tag. Release notes state the Platform SPI version; the manifest (`wiistero-pack.json`) declares everything a pack was
built from. See [versioning.md](versioning.md) for what the version string means and which tags are safe to follow.

## 2. Build from source with `FetchContent`

```cmake
include(FetchContent)
FetchContent_Declare(wiistero GIT_REPOSITORY https://github.com/faqro/wiistero.git GIT_TAG v0.27.0a4)
FetchContent_MakeAvailable(wiistero)         # downloads and builds mbedTLS and libdatachannel too
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

This builds the **hosted** platform (Windows, Linux, macOS; `-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0` and `-DCMAKE_OSX_ARCHITECTURES` for macOS, see [platforms.md](platforms.md)). For a Universal Windows Platform app use `-DWIISTERO_PLATFORM=uwp` in a UWP build environment. Options (set before `FetchContent_MakeAvailable`):

| Option | Default | Meaning |
| --- | --- | --- |
| `WIISTERO_FETCH_DEPS` | `ON` | `OFF`: you provide the `MbedTLS::MbedTLS` and `datachannel-static` targets |
| `WIISTERO_BUILD_WEBRTC` | `ON` | `OFF`: signaling-only build (no WebRTC) |
| `WIISTERO_PLATFORM` | `hosted` | `hosted`, `uwp` or `null` (no network) |
| `WIISTERO_PLATFORM_MODULE_DIR` | | directory of a platform module from another repository (below) |
| `WIISTERO_BUILD_TESTS` / `_TOOLS` / `_EXAMPLES` / `_BENCH` | on for a top-level hosted build only | unit tests, interop peer, examples, microbenchmarks |

For a **console**, build [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) instead: it is the project that knows the
console toolchains, and it fetches this core at the version it pins:

```cmake
# the toolchain file must be set when configuring your project: -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/WiiToolchain.cmake
include(FetchContent)
FetchContent_Declare(wiistero GIT_REPOSITORY https://github.com/faqro/wiistero-homebrew.git GIT_TAG v0.27.0a4)
FetchContent_MakeAvailable(wiistero)         # builds Wii or 3DS depending on the toolchain; links as wiistero::wiistero
```

### A platform from any other repository

A platform module is a directory with a `platform.cmake` (and the sources it lists). Point the build at it:

```cmake
include(FetchContent)
FetchContent_Declare(wiistero_vita GIT_REPOSITORY https://github.com/someone/wiistero-vita.git GIT_TAG v0.27.0a4)
FetchContent_MakeAvailable(wiistero_vita)    # such a repository adds the core itself, like wiistero-homebrew does
```

or, if the repository is just a module without its own top-level project, use the core directly:
`-DWIISTERO_PLATFORM_MODULE_DIR=/path/to/module` (see [platforms.md](platforms.md)). Private/NDA platforms work the same way with a
private git URL; nothing public lists them.

## 3. Local builds

**Hosted, from a checkout of this repository:**

```sh
cmake --preset hosted-release            # or: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build --preset hosted-release -j
ctest --preset hosted-release            # unit tests
cmake --build --preset pack              # stage the pack in build/hosted-release/pack/stage
```

Then use the staged pack exactly like a downloaded one (`-DCMAKE_PREFIX_PATH=build/hosted-release/pack/stage`).
`python scripts/make_pack.py --stage build/hosted-release/pack/stage --target linux-x64-gnu --out dist --git <url> --tag v0.27.0a4 --commit <sha>`
turns it into the release assets (archive, `.pack.json`, `.sha256`).

**A console platform with a local core** (developing both at once):

```sh
git clone https://github.com/faqro/wiistero
git clone https://github.com/faqro/wiistero-homebrew
cd wiistero-homebrew
cmake -S . -B build-wii -DCMAKE_TOOLCHAIN_FILE=toolchains/WiiToolchain.cmake -DWIISTERO_CORE_DIR=../wiistero
cmake --build build-wii -j
cmake --build build-wii --target wiistero_pack     # build-wii/wiistero-core/pack/stage
```

In a game project, `-DFETCHCONTENT_SOURCE_DIR_WIISTERO=<checkout>` makes `FetchContent` use a local checkout instead of cloning.

## A complete minimal game

```cpp
#include <wiistero/wiistero.hpp>
using namespace wiistero;

int main() {
    WiisteroConfig config;
    config.appId = "my-game";
    config.strategy = SignalingStrategy::Nostr;       // or MQTT, or WsRelay with config.relay.urls
    Client client(config);
    client.initialize();                              // never blocks on the network
    auto room = client.joinRoom("my-room");
    Action chat = room->makeAction("chat");
    chat.onMessage([](const Payload& data, const PeerContext& ctx) { /* ctx.peerId is verified */ });
    while (true) {
        client.update();                              // all callbacks run here, on your thread
        /* game logic, rendering, chat.send(...) */
    }
}
```

`wiistero_VERSION_STRING` / `WIISTERO_VERSION_STRING` (`<wiistero/version.hpp>`) tell you at run time which release you linked.
Console specifics (SD card paths, CA bundle, clock) are in the wiistero-homebrew documentation; the configuration reference is in the
[README](../README.md#configuration-at-a-glance).

## Troubleshooting

| Symptom | Cause / fix |
| --- | --- |
| `wiistero_use_prebuilt: could not download .../wiistero-<ver>-<target>.pack.json` | the repository did not publish that target at that tag (check the release page), or the tag has a typo. Packs exist from `v0.27.0a4` on; older tags have none |
| `the pack's SHA-256 differs from the expected` | the tag was moved after you recorded the hash: do not use it |
| `Unknown Wiistero platform module` | `-DWIISTERO_PLATFORM` names a module that is not in `platforms/`: use `hosted`/`null`, or `-DWIISTERO_PLATFORM_MODULE_DIR` |
| MSYS2 + GNU make: `multiple target patterns` in `compiler_depend.make` | configure with `-DCMAKE_DEPENDS_USE_COMPILER=OFF` |
