# Platform backends

Wiistero is a shared C++ core plus one small **platform backend** per target. The core never includes an operating
system or console header; it talks to the platform through one interface, and each backend lives in its own directory
with its own build description.

```
                      your game
                          │
              include/wiistero/*.hpp          public API (Client, Room, Action, ...)
                          │
   src/core  src/protocol  src/crypto  src/signaling  src/webrtc  src/utils        shared core (platform independent)
                          │
                src/platform/platform.hpp      the interface (6 functions)
        ┌─────────────┬───┴───────────┬──────────────┐
  platform/desktop  platform/wii  platform/3ds   platform/common (code shared by the two consoles)
  Winsock / POSIX   libogc        libctru
```

| Backend | Directory | Toolchain file | Selected when | Doc |
| --- | --- | --- | --- | --- |
| `desktop` | `src/platform/desktop/` | (the host compiler) | no console toolchain | [testing.md](testing.md) |
| `wii` | `src/platform/wii/` | `cmake/WiiToolchain.cmake` (devkitPPC) | `WII` is set | [wii.md](wii.md) |
| `3ds` | `src/platform/3ds/` | `cmake/3DSToolchain.cmake` (devkitARM) | `NINTENDO_3DS` is set | [3ds.md](3ds.md) |

The backend is picked automatically from the toolchain (`cmake/wiistero_platform.cmake`); force one with
`-DWIISTERO_PLATFORM=<name>`. The core, the public API and the wire protocol are identical on every target, so a Wii, a
3DS, a desktop build and a browser running Trystero 0.27.0 can share a room.

## The interface

[`src/platform/platform.hpp`](../src/platform/platform.hpp) is everything the core needs from the OS:

| Function | Purpose |
| --- | --- |
| `networkInit()` / `networkShutdown()` | Bring the network stack up/down (reference counted, must not block on the network) |
| `connectTcp()` | Resolve and connect (called from a helper thread; leaves the socket non-blocking) |
| `sockSend()` / `sockRecv()` / `sockClose()` | Non-blocking socket I/O with `kWouldBlock` / `kSockError` results |
| `gatherEntropy()` | The platform's entropy source, for the CSPRNG that backs every key, nonce and ICE credential |
| `sleepMs()` | Sleep the calling thread |
| `systemCaBundlePem()` | Root certificates for `wss://`, if the platform has a trust store |

mbedTLS on the consoles also needs `mbedtls_ms_time()` (a monotonic clock), which each console backend defines.

The WebRTC engine (libdatachannel with libjuice and usrsctp) talks to the OS directly through POSIX sockets, threads
and `poll()`. A backend therefore also has to make those work: the console backends do it with small C shims
(`compat/`), link-time `--wrap`s, and a few patches applied to libdatachannel when it is fetched.

## What a backend directory contains

```
src/platform/<name>/
    platform.cmake          describes the backend to the build (see below)
    platform_<name>.cpp     implements platform.hpp
    mbedtls_config.h        mbedTLS user config for this target (optional)
    compat/                 C shims for libjuice / usrsctp / libdatachannel and thread support (optional)
```

`platform.cmake` is included by `cmake/wiistero_platform.cmake`. It defines:

| | |
| --- | --- |
| `WIISTERO_PLATFORM_SOURCES` | sources compiled into `libwiistero.a` (required) |
| `WIISTERO_PLATFORM_MBEDTLS_CONFIG` | the mbedTLS user config file |
| `WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH` | `PATCH_COMMAND` arguments for libdatachannel's `FetchContent` |
| `WIISTERO_PLATFORM_PIC` | position-independent code on/off |
| `wiistero_platform_prepare_dependencies()` | runs before libdatachannel is fetched (cache variables, include paths) |
| `wiistero_platform_configure_dependencies()` | runs after it is available (adapt its targets) |
| `wiistero_platform_configure(<target>)` | libraries, link options and definitions for the `wiistero` target |

The root `CMakeLists.txt` and `cmake/dependencies.cmake` contain no platform conditionals; everything platform
specific is reached through these hooks.

## Code shared by the consoles

`src/platform/common/` holds what the Wii and 3DS backends have in common (both are newlib-based consoles that lack the
same POSIX pieces):

| File | |
| --- | --- |
| `console.cmake` | wires libjuice/usrsctp to the compat library and gives them Wiistero's CSPRNG |
| `compat/fake_pipe.c` | in-process `pipe()` and `poll`/`read`/`write`/`close` wrappers (libjuice's wake-up pipe) |
| `compat/console_random.c` | `wiistero_console_random_buf()`, the random source of libjuice and usrsctp |
| `compat/include/` | headers the SDKs lack: `sys/uio.h`, `ifaddrs.h`, `netinet/ip.h`, `netinet/in_systm.h` |
| `console_mbedtls.cpp`, `mbedtls_config_console.h` | PSA random source and the mbedTLS configuration shared by both |
| `patch_libdatachannel.cmake` | patches applied to libdatachannel when it is fetched |

## Adding a backend

1. Create `src/platform/<name>/` with `platform_<name>.cpp` implementing `platform.hpp`, and a `platform.cmake`.
2. Add a toolchain file in `cmake/` that sets a variable identifying the target, and teach
   `cmake/wiistero_platform.cmake` to map it to `<name>` (or pass `-DWIISTERO_PLATFORM=<name>`).
3. Build with `-DWIISTERO_BUILD_WEBRTC=OFF` first (signaling only), then bring up the WebRTC engine.
