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
  platforms/hosted  platforms/null   a module in another repository (wiistero-homebrew: wii, 3ds; any other)
  Windows/POSIX     no network
```

| Module | Where | Use |
| --- | --- | --- |
| `hosted` | `platforms/hosted/` (this repository) | Windows (Winsock), Linux, macOS and other POSIX hosts, any CPU architecture. The default |
| `null` | `platforms/null/` (this repository) | no network: proves that the core builds and passes its tests with no real platform; deterministic tests |
| `wii`, `3ds` | [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) (`platforms/wii`, `platforms/3ds`) | Nintendo Wii and 3DS, built and released together |
| anything else | any repository (public or private) | see [Writing a platform module](#writing-a-platform-module) |

The core, the public API and the wire protocol are identical on every target, so a console, a PC and a browser running Trystero can
share a room.

## Choosing the platform

The caller chooses, never the core ([`cmake/wiistero_platform.cmake`](../cmake/wiistero_platform.cmake)):

| You pass | Result |
| --- | --- |
| nothing | `hosted` |
| `-DWIISTERO_PLATFORM=hosted` or `null` | a module shipped with the core (`desktop`, the old name of `hosted`, is accepted) |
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
| `WIISTERO_PLATFORM_PACK_TARGETS`, `_LINK_LIBRARIES`, `_LINK_OPTIONS`, `_COMPILE_DEFINITIONS`, `_FIND_DEPENDENCIES` | what a pre-built pack must carry for a consumer ([packs.md](packs.md)) |
| `wiistero_platform_configure_pack(<pack target> <stage dir>)` | add files to the pack (for example a `wiistero.mk`) |

Variables available to a module: `WIISTERO_CORE_DIR`, `WIISTERO_CORE_CMAKE_DIR`, `WIISTERO_PLATFORM_DIR`, `WIISTERO_PORTABLE_PATCH_SCRIPT`.
The core's `CMakeLists.txt` and `cmake/dependencies.cmake` contain no platform conditionals; everything platform specific is reached
through these hooks.

## Writing a platform module

1. Start from `platforms/null/` (smallest) or `platforms/hosted/` (a real one) in this repository, or from wiistero-homebrew for a toolchain family.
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
belong in `platforms/hosted/` or another module.
