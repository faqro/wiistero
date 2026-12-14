# Installation

Wiistero is consumed as the CMake target `wiistero::wiistero` (C++17; a static library plus its dependencies). There are three ways to
get it, and all of them end with the same line:

```cmake
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

| | Pre-built pack | Build from source (`FetchContent`) | Local build |
| --- | --- | --- | --- |
| Compiles Wiistero, mbedTLS and libdatachannel? | **No** | yes, in your build | yes, once |
| Needs the platform's toolchain? | only to build *your* game | yes | yes |
| Pinned by | git URL + release tag | git URL + tag (or commit) | your checkout |
| Best for | games, CI | patching Wiistero or changing its build options | developing Wiistero or a platform module |

**Requirements:** CMake 3.21 or newer and a C++17 compiler (GCC, Clang or MSVC), or the platform's own toolchain (devkitPro for the
Nintendo consoles, VitaSDK for the PS Vita, the NDK for Android, Xcode for Apple platforms: see [Platforms](../platforms/README.md)).

There is **no package registry.** A component (a pack, a platform module) is identified by where its source lives and which tag you want:
a git URL and a tag. Nothing has to be registered anywhere for a repository to work.

## 1. Pre-built packs (recommended)

A pack is one target's complete library: headers, static libraries in link order, a CMake config file and a manifest
([what is inside](../reference/packs.md)). Each release of the core publishes the desktop targets. The console packs are published by
[wiistero-homebrew](https://github.com/faqro/wiistero-homebrew), the Android and iOS packs by
[wiistero-mobile](https://github.com/faqro/wiistero-mobile), at the same version tag. A third-party platform publishes its own.

### With CMake

Copy [`cmake/WiisteroFetch.cmake`](../../cmake/WiisteroFetch.cmake) into your project (it is a single file) and:

```cmake
cmake_minimum_required(VERSION 3.21)
project(mygame LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

include(cmake/WiisteroFetch.cmake)
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a7)          # desktop targets: github.com/faqro/wiistero
# wiistero_use_prebuilt(TARGET wii-ppc TAG v0.27.0a7)             # wii-ppc, 3ds-armv6k and vita-armv7: github.com/faqro/wiistero-homebrew
# wiistero_use_prebuilt(TARGET wiiu-ppc GIT https://github.com/faqro/wiistero-homebrew TAG v0.27.0a7)
# wiistero_use_prebuilt(TARGET android-arm64-v8a GIT https://github.com/faqro/wiistero-mobile TAG v0.27.0a7)
# wiistero_use_prebuilt(TARGET ps3-ppc64 GIT https://github.com/someone/wiistero-ps3 TAG v0.27.0a7)      # any other platform (hypothetical)

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

The helper derives `https://github.com/<owner>/<repo>/releases/download/<tag>/wiistero-<version>-<target>.pack.json` from the git URL and
the tag, checks that the manifest is for the target you asked for, downloads the archive and verifies its SHA-256, unpacks it into
`<build>/_wiistero/<target>-<tag>` (reused on later configures) and calls `find_package(wiistero CONFIG)` on it.

| Argument | Meaning |
| --- | --- |
| `TARGET <id>` | required: `windows-x64`, `linux-x64-gnu`, `wii-ppc`, `3ds-armv6k`, ... ([all target IDs](../reference/packs.md#target-ids)) |
| `GIT <url>` | the repository that publishes the pack; default: the first-party repository for the target |
| `TAG <tag>` | the release tag. Without it the newest *stable* tag is used; add `PRE` to allow `a`/`b`/`rc`. **Pin a tag in real projects** |
| `SHA256 <hash>` | the archive hash you expect (from the manifest, or a lock file you keep); a mismatch means the tag was moved |
| `BASE_URL <url>` | where the release assets live for hosts that are not GitHub (`<url>/<tag>/<asset>`) |
| `VARIANT <name>` | pack variant, if the repository publishes several |
| `MODE source` | build the repository at the tag with `FetchContent` instead of downloading a pack |
| `DEST <dir>` | where to unpack |

**Cross-compiling.** Pass the target's toolchain file when you configure *your* project: a pack contains only static libraries and
brings no toolchain. The pack's link line already contains the platform libraries (`ogc m`, `ctru m`, `wut m`, ...) and any `--wrap`
link options it needs. Per-platform toolchain instructions are on the [platform pages](../platforms/README.md).

### Without the helper

Download and unpack a release asset yourself (`wiistero-<version>-<target>.tar.xz`, `.zip` for Windows) and point CMake at it:

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/unpacked/pack
```
```cmake
find_package(wiistero 0.27 CONFIG REQUIRED)            # 0.27 = the Trystero protocol version; any 0.27.0<stage><N> release matches
message(STATUS "Wiistero ${wiistero_VERSION_STRING}")  # the full release version, e.g. 0.27.0a7
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

`find_package` versions are numeric, so they select the *protocol* version; the full release version is `wiistero_VERSION_STRING`.

### Plain Makefiles (Nintendo 3DS)

The `3ds-armv6k` pack contains `wiistero.mk` at its root:

```make
include path/to/wiistero-3ds-pack/wiistero.mk
CXXFLAGS += $(WIISTERO_CXXFLAGS)
LDFLAGS  += $(WIISTERO_LDFLAGS)
LIBS     += $(WIISTERO_LIBS)
```

See [Nintendo 3DS](../platforms/3ds.md#plain-devkitarm-makefile) for why `WIISTERO_LDFLAGS` matters.

### Android Studio and Xcode

The Android release carries a Prefab `.aar` and the iOS release a `Wiistero.xcframework`; see [Android](../platforms/android.md) and
[iOS](../platforms/ios.md).

### Updating

Change the tag. The release notes state the Platform SPI version, and the manifest (`wiistero-pack.json`) declares everything a pack
was built from. [Versioning](../reference/versioning.md) explains what the version string means and which tags are safe to follow.

## 2. Build from source with `FetchContent`

```cmake
include(FetchContent)
FetchContent_Declare(wiistero GIT_REPOSITORY https://github.com/faqro/wiistero.git GIT_TAG v0.27.0a7)
FetchContent_MakeAvailable(wiistero)         # downloads and builds mbedTLS and libdatachannel too
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

This builds the **desktop** platform (Windows, Linux, macOS). Set options before `FetchContent_MakeAvailable`:

| Option | Default | Meaning |
| --- | --- | --- |
| `WIISTERO_FETCH_DEPS` | `ON` | `OFF`: you provide the `MbedTLS::MbedTLS` and `datachannel-static` targets |
| `WIISTERO_BUILD_WEBRTC` | `ON` | `OFF`: signaling-only build (no WebRTC) |
| `WIISTERO_PLATFORM` | `hosted` | `hosted` (desktop), `uwp` or `null` (no network) |
| `WIISTERO_PLATFORM_MODULE_DIR` | | directory of a platform module from another repository |
| `WIISTERO_BUILD_TESTS` / `_TOOLS` / `_EXAMPLES` / `_BENCH` | on for a top-level desktop build only | unit tests, interop peer, examples, microbenchmarks |

macOS needs `-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0` and `-DCMAKE_OSX_ARCHITECTURES` ([Desktop](../platforms/desktop.md#macos)). For a Universal
Windows Platform app use `-DWIISTERO_PLATFORM=uwp` in a UWP build environment ([UWP](../platforms/uwp.md)).

For a **console, Android or iOS**, build the platform repository instead: it knows the toolchains and fetches the core at the
version it pins.

```cmake
# the toolchain file must be set when configuring your project: -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/WiiToolchain.cmake
include(FetchContent)
FetchContent_Declare(wiistero GIT_REPOSITORY https://github.com/faqro/wiistero-homebrew.git GIT_TAG v0.27.0a7)
FetchContent_MakeAvailable(wiistero)         # builds Wii, 3DS, Wii U or Vita depending on the toolchain; links as wiistero::wiistero
```

### A platform from another repository

A platform module is a directory with a `platform.cmake` and the sources it lists. A repository that provides one normally adds the core
itself, like wiistero-homebrew does, so you only fetch that repository:

```cmake
include(FetchContent)
FetchContent_Declare(wiistero_vita GIT_REPOSITORY https://github.com/someone/wiistero-vita.git GIT_TAG v0.27.0a7)
FetchContent_MakeAvailable(wiistero_vita)
```

If the repository is only a module without its own top-level project, build the core with `-DWIISTERO_PLATFORM_MODULE_DIR=/path/to/module`
([Platform development](../platform-development/README.md)). Private platforms work the same way with a private git URL.

## 3. Local builds

**Desktop, from a checkout of this repository:**

```sh
cmake --preset hosted-release            # or: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build --preset hosted-release -j
ctest --preset hosted-release            # unit tests
cmake --build --preset pack              # stage the pack in build/hosted-release/pack/stage
```

Use the staged pack exactly like a downloaded one (`-DCMAKE_PREFIX_PATH=build/hosted-release/pack/stage`).
[Building from source](building-from-source.md) has the details, including the presets and turning a staged pack into release assets.

**A console, Android or iOS platform with a local core** (developing both at once):

```sh
git clone https://github.com/faqro/wiistero
git clone https://github.com/faqro/wiistero-homebrew
cd wiistero-homebrew
cmake -S . -B build-wii -DCMAKE_TOOLCHAIN_FILE=toolchains/WiiToolchain.cmake -DWIISTERO_CORE_DIR=../wiistero
cmake --build build-wii -j
cmake --build build-wii --target wiistero_pack     # build-wii/wiistero-core/pack/stage
```

In a game project, `-DFETCHCONTENT_SOURCE_DIR_WIISTERO=<checkout>` makes `FetchContent` use a local checkout instead of cloning.

## Checking the installation

```cpp
#include <wiistero/wiistero.hpp>
#include <cstdio>

int main() {
    std::printf("Wiistero %s (protocol %s, platform %s)\n",
                WIISTERO_VERSION_STRING, WIISTERO_PROTOCOL_VERSION, WIISTERO_PLATFORM_NAME);
}
```

`WIISTERO_VERSION_STRING`, `WIISTERO_PROTOCOL_VERSION` and the other macros live in `<wiistero/version.hpp>`, which `<wiistero/wiistero.hpp>`
includes. They tell you at run time which release you linked.

## Troubleshooting the build

| Symptom | Cause / fix |
| --- | --- |
| `wiistero_use_prebuilt: could not download .../wiistero-<ver>-<target>.pack.json` | the repository did not publish that target at that tag (check the release page), or the tag has a typo. Packs exist from `v0.27.0a4` on; older tags have none |
| `the pack's SHA-256 differs from the expected` | the tag was moved after you recorded the hash: do not use it |
| `Unknown Wiistero platform module` | `-DWIISTERO_PLATFORM` names a module that is not in `platforms/`: use `hosted`/`null`, or `-DWIISTERO_PLATFORM_MODULE_DIR` |
| MSYS2 + GNU make: `multiple target patterns` in `compiler_depend.make` | configure with `-DCMAKE_DEPENDS_USE_COMPILER=OFF` |

## Next steps

[Quick start](quick-start.md) · [Build your first game](first-game.md) · [Platform pages](../platforms/README.md)
