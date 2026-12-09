# Platforms: the Platform SPI and platform modules

Wiistero's core (`src/`, `include/`) is platform independent and **names no platform**. Everything that touches the operating system goes
through one small interface, the **Platform SPI**, implemented by a **platform module**: a directory that can live in this
repository, in another repository, or in a private checkout. Adding a platform never changes the core.

```
                      your game
                          │
              include/wiistero/*.hpp          public API (Client, Room, Action, ...)
                          │
   src/core  src/protocol  src/crypto  src/signaling  src/webrtc  src/utils        the core (platform independent)
                          │
              src/platform/platform.cpp       the core's view: calls the active wsp_platform table
                          │
              include/wiistero/spi/platform.h        the Platform SPI (a C struct of function pointers)
        ┌───────────────┬─┴──────────────┬─────────────────────────────┐
  platforms/hosted  platforms/uwp   platforms/null   a module in another repository (wiistero-homebrew: wii, 3ds, wiiu; wiistero-mobile: android, ios; any other)
  Windows/macOS/    Windows UWP    no network
  Linux (POSIX)
```

| Module | Where | Use |
| --- | --- | --- |
| `hosted` | `platforms/hosted/` (this repository) | Windows (Winsock), Linux, macOS and other POSIX hosts, any CPU architecture. The default |
| `uwp` | `platforms/uwp/` (this repository) | Universal Windows Platform apps (AppContainer): see [uwp: Windows UWP](#uwp-windows-uwp) |
| `null` | `platforms/null/` (this repository) | no network: proves that the core builds and passes its tests with no real platform; deterministic tests |
| `wii`, `3ds`, `wiiu` | [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) (`platforms/wii`, `platforms/3ds`, `platforms/wiiu`) | Nintendo Wii, 3DS and Wii U, built and released together |
| `android`, `ios` | [wiistero-mobile](https://github.com/faqro/wiistero-mobile) (`platforms/android`, `platforms/apple-mobile`) | Android (NDK) and iOS/tvOS/visionOS (Xcode), built and released together; both reuse this repository's `platforms/hosted/net_posix.cpp` for their sockets, like `uwp` reuses `net_win32.cpp` |
| anything else | any repository (public or private) | see [Writing a platform module](#writing-a-platform-module) |

The core, the public API and the wire protocol are identical on every target, so a console, a PC and a browser running Trystero can
share a room.

## The modules in this repository

### hosted: Windows, Linux and macOS

One module for every desktop-class OS, split by what differs (`platforms/hosted/`):

| File | Used on | Does |
| --- | --- | --- |
| `net_win32.cpp` | Windows (and UWP) | Winsock: `WSAStartup` reference counting, non-blocking connect with a timeout |
| `net_posix.cpp` | Linux, macOS, other POSIX | BSD sockets, `poll()` for the connect timeout, no `SIGPIPE` (`MSG_NOSIGNAL` on Linux, `SO_NOSIGPIPE` on macOS) |
| `trust_win32.cpp` | Windows | the current user's `ROOT` store through CryptoAPI |
| `trust_macos.cpp` | macOS | the system anchor certificates through the Security framework (`SecTrustCopyAnchorCertificates`), `/etc/ssl/cert.pem` as the fallback |
| `trust_posix.cpp` | Linux, BSD | the distribution's bundle (`/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`, ...) |
| `platform_hosted.cpp` | all | sleep, entropy (mbedTLS uses the OS source), the SPI table |

Windows links `ws2_32 crypt32 bcrypt`; macOS links the `CoreFoundation` and `Security` frameworks (passed as `-Wl,-framework,...` so a
pack's `wiistero-config.cmake` carries them).

**macOS.** Deployment target 11.0 (the first release with Apple silicon). The deployment target and the architectures must be given when
the build directory is first configured (CMake reads them before it detects the compiler):

```sh
cmake --preset macos-arm64        # or macos-x64, macos-universal (arm64 + x86_64 in one fat library)
cmake --build --preset macos-arm64 -j
# without presets:
cmake -S . -B build -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
```

The pack targets are `macos-arm64`, `macos-x64` and `macos-universal`; a universal pack is one build for both architectures (static
libraries are fat), not a `lipo` of two packs. Certificates that a user or administrator added to the keychain are not part of the anchors:
pass your own bundle with `WiisteroConfig::tls.caBundlePem` when a network needs one.

### uwp: Windows UWP

The Universal Windows Platform runs apps in an AppContainer, with a smaller Win32 surface (`WINAPI_FAMILY_APP`) and no way to start an
executable that is not packaged. `platforms/uwp/` is the same Winsock networking as `hosted` (`net_win32.cpp` is shared, not copied) with
a UWP-safe trust store (`trust_uwp.cpp`), and it produces **static libraries for the AppContainer** that a UWP app (C++/WinRT, C++/CX,
Unity IL2CPP, an engine's UWP export) links.

Build it in a UWP-enabled MSVC environment, in a Developer Command Prompt for `x64` (or `amd64_arm64`) with UWP libraries
(`vcvarsall.bat x64 uwp`):

```bat
cmake -S . -B build-uwp -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 -DWIISTERO_PLATFORM=uwp
cmake --build build-uwp
cmake --build build-uwp --target wiistero_pack
```

With the Visual Studio generator (`-G "Visual Studio 17 2022" -A x64`, the "Universal Windows Platform development" workload installed)
the same options work, and Visual Studio defines the UWP macros itself; for Ninja the module defines `WINAPI_FAMILY=WINAPI_FAMILY_APP` and
`_WIN32_UNIVERSAL_APP` for the core and every dependency. `tests/consumer-uwp/` links an AppContainer DLL against the staged pack, which is the
check that nothing outside the UWP API subset is referenced.

What to know when using it:

* **Capabilities.** The app manifest needs `internetClient` (outbound TCP to the signaling relays and the STUN servers).
  WebRTC peers behind NATs and LAN peers also want `internetClientServer` and `privateNetworkClientServer`.
* **Trust store.** `trust_uwp.cpp` reads the `ROOT` store through `CertOpenStore` (the call UWP allows). If an AppContainer cannot read it, the
  build's embedded CA bundle is used: `-DWIISTERO_UWP_CA_BUNDLE=AUTO` (default: curl.se's copy of Mozilla's list, downloaded at configure time),
  a path to a PEM file, or `NONE`. A game can always set `WiisteroConfig::tls.caBundlePem` itself, and the pack's `NOTICE.txt` records the bundle's SHA-256.
* **Loopback.** UWP apps cannot connect to `localhost` unless the app is exempted (`CheckNetIsolation LoopbackExempt`), which affects local
  relays and the local interop tests, not the Internet.
* **Nothing runs on the build machine.** The module is not host-runnable: no unit tests, interop peer or examples are built. The code that is
  specific to the module (the trust store and its fallback bundle) was exercised in a desktop build; running a packaged UWP app is left to
  your own project's tests.
* **Static CRT.** UWP requires the DLL runtime (`/MD`), which the module's builds use by default.

Targets: `windows-uwp-x64` and `windows-uwp-arm64` (cross-built from an x64 host).
## Choosing the platform

The caller chooses, never the core ([`cmake/wiistero_platform.cmake`](../cmake/wiistero_platform.cmake)):

| You pass | Result |
| --- | --- |
| nothing | `hosted` |
| `-DWIISTERO_PLATFORM=hosted`, `uwp` or `null` | a module shipped with the core (`desktop`, the old name of `hosted`, is accepted) |
| `-DWIISTERO_PLATFORM_MODULE_DIR=<dir>` | the module in `<dir>` (must contain `platform.cmake`); its name is `-DWIISTERO_PLATFORM=<name>` or the directory name |

A platform *repository* (wiistero-homebrew) normally has its own `CMakeLists.txt` that sets these and adds the core with
`add_subdirectory()` / `FetchContent`; that is why games never pass them.

## The SPI

[`include/wiistero/spi/platform.h`](../include/wiistero/spi/platform.h) (C, so any language that can export C functions can implement it):

```c
typedef struct wsp_platform {
    uint32_t struct_size, spi_version, caps;          /* sizeof(wsp_platform), WSP_SPI_VERSION, reserved (0) */
    const char* name;
    int  (*net_init)(void);                           /* bring the network stack up (idempotent, ref-counted by the core) */
    void (*net_shutdown)(void);
    int  (*tcp_connect)(const char* host, uint16_t port, uint32_t timeout_ms, intptr_t* sock, char* error, size_t error_capacity);
    int  (*sock_send)(intptr_t sock, const uint8_t* data, size_t len);     /* >= 0, WSP_WOULD_BLOCK, WSP_SOCK_ERROR */
    int  (*sock_recv)(intptr_t sock, uint8_t* buf, size_t capacity);       /* 0 = peer closed */
    void (*sock_close)(intptr_t sock);
    size_t (*entropy)(uint8_t* buf, size_t len);      /* optional: entropy where mbedTLS has no OS source */
    void (*sleep_ms)(uint32_t ms);
    const char* (*ca_bundle_pem)(void);               /* optional: root certificates (PEM) for wss:// */
} wsp_platform;

const wsp_platform* wsp_platform_default(void);       /* implemented by exactly one module linked into the library */
int  wsp_platform_register(const wsp_platform*);      /* run-time override (an engine that owns the network stack) */
void wsp_core_random(void* buf, size_t len);          /* provided BY the core to modules: Wiistero's CSPRNG */
```

| Function | Purpose |
| --- | --- |
| `net_init` / `net_shutdown` | Bring the network stack up/down (reference counted, must not block on the network) |
| `tcp_connect` | Resolve and connect (called from a helper thread; leaves the socket non-blocking) |
| `sock_send` / `sock_recv` / `sock_close` | Non-blocking socket I/O with `WSP_WOULD_BLOCK` / `WSP_SOCK_ERROR` results |
| `entropy` | The platform's entropy source for the CSPRNG behind every key, nonce and ICE credential (optional) |
| `sleep_ms` | Sleep the calling thread |
| `ca_bundle_pem` | Root certificates for `wss://`, if the platform has a trust store (optional) |

Rules: `struct_size` and `spi_version` are validated by the core (`src/platform/platform.cpp`); fields beyond the module's `struct_size`
are treated as absent, so an old module keeps working with a newer core within the same SPI version. The SPI version is independent of the
release version. Link-time selection (a module defines `wsp_platform_default()`) and run-time registration (`wsp_platform_register()`)
both work.

[`include/wiistero/spi/platform_cxx.hpp`](../include/wiistero/spi/platform_cxx.hpp) is a convenience for C++ modules: implement
`networkInit`, `connectTcp`, `sockSend`, ... in `namespace wiistero_spi` and put `WIISTERO_SPI_DEFINE_PLATFORM("name")` in the file.
[`include/wiistero/spi/detached_thread.hpp`](../include/wiistero/spi/detached_thread.hpp) is the join-on-detach thread helper for C
libraries that cannot reclaim a detached thread.

The WebRTC engine (libdatachannel with libjuice and usrsctp) talks to the OS directly through POSIX sockets, threads and `poll()`. A
module for a platform that lacks pieces of POSIX fills the gaps itself with small C shims, link-time `--wrap`s and dependency patches
(wiistero-homebrew's `platforms/common/` and `platforms/wii/compat/` are examples).

## What a module contains

```
<module>/
    platform.cmake          describes the module to the build (below)
    platform.toml           descriptor for tools (name, SPI version, target IDs, runners)
    platform_<name>.cpp     implements the SPI
    mbedtls_config.h        mbedTLS user config (optional; may #include WIISTERO_BASE_MBEDTLS_CONFIG)
    compat/ patches/ ...    shims and dependency patches (optional)
```

`platform.cmake` is included by the core. Everything but the sources is optional:

| | |
| --- | --- |
| `WIISTERO_PLATFORM_SOURCES` | sources compiled into `libwiistero.a` (required) |
| `WIISTERO_PLATFORM_MBEDTLS_CONFIG` | the mbedTLS user config file (default: the core's base config) |
| `WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH` | `PATCH_COMMAND` arguments for libdatachannel's `FetchContent`; chain `WIISTERO_PORTABLE_PATCH_SCRIPT` (the core's platform-neutral fixes, `cmake/patches/libdatachannel_portable.cmake`) with your own |
| `WIISTERO_PLATFORM_PIC` | position-independent code on/off |
| `WIISTERO_PLATFORM_HOST_RUNNABLE` | `ON` if binaries run on the build machine: tests, the interop peer and the rehearsal agent are then built by default |
| `wiistero_platform_prepare_dependencies()` | runs before libdatachannel is fetched (cache variables, include paths) |
| `wiistero_platform_configure_dependencies()` | runs after it is available (adapt its targets) |
| `wiistero_platform_configure(<target>)` | libraries, link options and definitions for the `wiistero` target |
| `WIISTERO_PLATFORM_PACK_TARGETS`, `_LINK_LIBRARIES`, `_LINK_OPTIONS`, `_COMPILE_DEFINITIONS`, `_FIND_DEPENDENCIES`, `_NOTICE` | what a pre-built pack must carry for a consumer ([packs.md](packs.md)) |
| `wiistero_platform_configure_pack(<pack target> <stage dir>)` | add files to the pack (for example a `wiistero.mk`) |

Variables available to a module: `WIISTERO_CORE_DIR`, `WIISTERO_CORE_CMAKE_DIR`, `WIISTERO_PLATFORM_DIR`, `WIISTERO_PORTABLE_PATCH_SCRIPT`.
The core's `CMakeLists.txt` and `cmake/dependencies.cmake` contain no platform conditionals; everything platform specific is reached
through these hooks.

## Writing a platform module

1. Start from `platforms/null/` (smallest), `platforms/hosted/` (a real one) or `platforms/uwp/` (a module that reuses another module's source files) in this repository, or from wiistero-homebrew for a toolchain family.
2. Implement the SPI in a C++ file with `WIISTERO_SPI_DEFINE_PLATFORM`, list it in `platform.cmake`.
3. Build with `-DWIISTERO_PLATFORM_MODULE_DIR=<your module> -DWIISTERO_BUILD_WEBRTC=OFF` first (signaling only), then bring up the WebRTC engine.
4. Make a repository for it (or add it to an existing family repository). Give it a `CMakeLists.txt` like wiistero-homebrew's that sets the
   module and adds the core at a pinned tag (`core.lock`), and a release workflow that builds your targets and publishes packs
   ([packs.md](packs.md), [ci.md](ci.md)). The repository is then usable by anyone as a **git URL + tag**; no registration exists or is
   needed. A private repository works the same way for platforms whose SDKs cannot be public.
5. Keep platform-specific dependency patches in the module, never in the core: the core must build and pass its tests with none (CI runs the `null` module for this).

## The layering rule

`scripts/check_layering.py` (run by CI) rejects, in the core's own files: platform and SDK names (consoles, their libraries and toolchains), and
`#include` of anything other than the core's headers, the C/C++ standard library, mbedTLS and libdatachannel. Operating-system headers
belong in `platforms/hosted/`, `platforms/uwp/` or another module.
