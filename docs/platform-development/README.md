# Platform development: adding a platform to Wiistero

Wiistero's core (`src/`, `include/`) is platform independent and **names no platform**. Everything that touches the operating system goes
through one small C interface, the **Platform SPI**, implemented by a **platform module**: a directory that can live in the core repository,
in another repository, or in a private checkout. Adding a platform never changes the core.

This section is for you if you want to bring Wiistero to a new console, an embedded OS, a game-engine runtime or any other environment.

| Page | Read it for |
| --- | --- |
| This page | the architecture, the steps to a working port, the layering rule |
| [The Platform SPI](spi.md) | the C interface you implement, function by function |
| [The module build contract](module-reference.md) | `platform.cmake`, `platform.toml` and the hooks that describe your module to the build |
| [Testing a platform](testing.md) | the test ladder from unit tests to a real-hardware release gate |
| [Publishing a platform](publishing.md) | repositories, packs, versions and release workflows |

## Architecture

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
        ┌───────────────┬─┴──────────────┬──────────────────────────────────────┐
  platforms/hosted  platforms/uwp   platforms/null    modules in other repositories
  Windows/macOS/    Windows UWP     no network        (wiistero-homebrew: wii, 3ds, wiiu, vita;
  Linux (POSIX)                                        wiistero-mobile: android, apple-mobile; any other)
```

| Module | Where | Use |
| --- | --- | --- |
| `hosted` | `platforms/hosted/` in the core | Windows (Winsock), Linux, macOS and other POSIX hosts, any CPU architecture. The default |
| `uwp` | `platforms/uwp/` in the core | Universal Windows Platform apps (reuses `net_win32.cpp`) |
| `null` | `platforms/null/` in the core | no network: proves that the core builds and passes its tests with no real platform |
| `wii`, `3ds`, `wiiu`, `vita` | [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) | Nintendo consoles and the PlayStation Vita, built and released together |
| `android`, `apple-mobile` | [wiistero-mobile](https://github.com/faqro/wiistero-mobile) | Android (NDK) and iOS/tvOS/visionOS (Xcode); both reuse `platforms/hosted/net_posix.cpp` for sockets |
| anything else | any repository, public or private | this section |

The core, the public API and the wire protocol are identical on every target, so a console, a PC and a browser running Trystero can share a room.

## What a platform must provide

A module implements the SPI:

* **networking:** bring the stack up, make a TCP connection (with a timeout), non-blocking send and receive, close;
* **sleep**;
* optionally **entropy** (where mbedTLS has no OS source) and a **CA bundle** (where there is a trust store).

The **WebRTC engine** (libdatachannel with libjuice and usrsctp) talks to the operating system directly through POSIX sockets, threads and
`poll()`. A platform that lacks pieces of POSIX fills the gaps itself with small C shims, link-time `--wrap`s and dependency patches. The console
ports in [Wii](../platforms/wii.md#implementation-notes-for-platform-developers), [3DS](../platforms/3ds.md#implementation-notes-for-platform-developers) and
[Wii U](../platforms/wiiu.md#implementation-notes-for-platform-developers) and [PS Vita](../platforms/vita.md#implementation-notes-for-platform-developers) are worked examples of what that takes.

## Steps to a working port

1. **Start from an existing module:** `platforms/null/` (the smallest), `platforms/hosted/` (a real one), `platforms/uwp/` (a module that reuses another module's source
   files) in the core, or wiistero-homebrew for a toolchain family.
2. **Implement the SPI** in a C++ file with `WIISTERO_SPI_DEFINE_PLATFORM("name")` ([SPI](spi.md)) and list it in `platform.cmake` ([build contract](module-reference.md)).
3. **Build signaling only first.** Configure the core with
   `-DWIISTERO_PLATFORM_MODULE_DIR=<your module> -DWIISTERO_BUILD_WEBRTC=OFF`. That proves the toolchain, the sockets, TLS and entropy. Run the unit tests if the platform is host-runnable.
4. **Bring up the WebRTC engine.** Expect to add shims for missing POSIX functions (`pipe`, `getifaddrs`, `getaddrinfo`, thread creation, and so on), dependency patches and an mbedTLS
   configuration. Keep them in your module.
5. **Run the interoperability scenarios** against unmodified Trystero, from an emulator or the real device ([Testing](testing.md)).
6. **Make a repository** (or add the module to an existing family repository), give it a `CMakeLists.txt` that sets the module and adds the core at a pinned tag (`core.lock`),
   and a release workflow that builds your targets and publishes packs ([Publishing](publishing.md)). The repository is then usable by anyone as a **git URL plus a tag**: no
   registration exists or is needed. A private repository works the same way for platforms whose SDKs cannot be public.
7. **Keep platform-specific code and patches in the module, never in the core:** the core must build and pass its tests with none (CI runs the `null` module for this).

## Choosing the platform at configure time

The caller chooses, never the core ([`cmake/wiistero_platform.cmake`](../../cmake/wiistero_platform.cmake)):

| You pass | Result |
| --- | --- |
| nothing | `hosted` |
| `-DWIISTERO_PLATFORM=hosted`, `uwp` or `null` | a module shipped with the core (`desktop`, the old name of `hosted`, is accepted) |
| `-DWIISTERO_PLATFORM_MODULE_DIR=<dir>` | the module in `<dir>` (must contain `platform.cmake`); its name is `-DWIISTERO_PLATFORM=<name>` or the directory name |

A platform *repository* (wiistero-homebrew, wiistero-mobile) normally has its own `CMakeLists.txt` that sets these and adds the core with
`add_subdirectory()` or `FetchContent`; that is why games never pass them.

## The layering rule

`scripts/check_layering.py` (run by CI) rejects, in the core's own files: platform and SDK names (consoles, their libraries and toolchains), and `#include` of anything other than
the core's headers, the C/C++ standard library, mbedTLS and libdatachannel. Operating-system headers belong in `platforms/hosted/`, `platforms/uwp/` or another module.
If you find that your port needs a change in the core, the right outcome is usually a new hook in the SPI or in `platform.cmake`, not a platform conditional in the core:
open an issue describing what you need.

## Platforms whose code cannot be public

Nothing in the core lists platforms, so a private repository with a platform module for a restricted SDK works exactly like a public one: the game points
`wiistero_use_prebuilt(TARGET <id> GIT <private url> TAG <tag>)` at it. Such a pack declares `"distribution": "restricted"` in its manifest
([Packs](../reference/packs.md#the-manifest)).
