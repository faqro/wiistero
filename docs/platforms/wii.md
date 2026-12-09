# Nintendo Wii

| | |
| --- | --- |
| Target ID | `wii-ppc` |
| Platform module | `platforms/wii` in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Toolchain | devkitPPC 16.x, libogc (devkitPro package group `wii-dev`) |
| Output | a `boot.dol` for the Homebrew Channel, and the `wii-ppc` pack |
| Status | ✅ verified on a real Wii (release `v0.27.0a5`) and in the Dolphin emulator |

The Wii build includes the complete WebRTC stack (libdatachannel, libjuice, usrsctp, mbedTLS on libogc), `wss://` with certificate
verification, and everything in the public API.

## Use Wiistero in a Wii game

You need devkitPro with `wii-dev`, CMake 3.21+ and `DEVKITPRO` set (for example `/opt/devkitpro`).

```cmake
# configure with: -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/WiiToolchain.cmake   (or devkitPro's own Wii toolchain)
cmake_minimum_required(VERSION 3.21)
project(mygame LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

include(cmake/WiisteroFetch.cmake)                    # copy it from the core repository at the tag you use
wiistero_use_prebuilt(TARGET wii-ppc TAG v0.27.0a7)   # downloaded from wiistero-homebrew

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero fat wiiuse bte)   # + the libogc libraries your game itself uses
```

The pack's link line already carries `ogc m` and the `--wrap` options that make libjuice, usrsctp and libdatachannel run on libogc's
sockets and threads. Turn the ELF into a `boot.dol` with `elf2dol` (in `$DEVKITPRO/tools/bin`):

```cmake
find_program(ELF2DOL elf2dol HINTS $ENV{DEVKITPRO}/tools/bin)
add_custom_command(TARGET mygame POST_BUILD COMMAND ${ELF2DOL} $<TARGET_FILE:mygame> ${CMAKE_CURRENT_BINARY_DIR}/boot.dol)
```

Copy `boot.dol` (with a `meta.xml`) to `apps/<name>/` on the SD card and start it from the Homebrew Channel.

The **toolchain file must be known before `project()`**: pass it on the command line. With a pack none of this affects Wiistero itself,
since a pack only contains static libraries. Building the library from source: [below](#build-the-library-from-source).

## What your game must do

* **Call `client.update()` every frame**, as on every platform.
* **Provide a CA bundle** for `wss://`: the Wii has no trust store. Ship Mozilla's `cacert.pem` on the SD card and pass its contents in
  `config.tls.caBundlePem`.
* **Persist the identity on the SD card:** `config.identityPath = "sd:/mygame/identity.key";` (libfat). The same file imports into a browser
  through `importUserIdentity`.
* **Feed entropy.** The Wii has no documented hardware RNG; the platform seeds the CSPRNG from CPU timing jitter, the console ID and the time
  base. Call `wiistero::addEntropy()` with controller input timing before `Client::initialize()` and periodically afterwards.
* **Mind the clock.** See [Clock](#clock).
* **Keep `limits` modest.** The hardware test app uses `maxPeers = 4`, `maxMessageBytes = 512 KiB`, `maxReceiveBytes = 2 MiB`.
* **Plan for slow password rooms.** See [Performance and memory](#performance-and-memory).
* IPv4 only: libogc has no IPv6, and IPv6 candidates from peers are ignored.

## Clock

The Wii stores **local** time (it has no time zone). Nostr events carry `created_at` and peers subscribe with `since: now`, so a console in
UTC−5 was invisible to everybody. Wiistero corrects its clock from the HTTP `Date` header of the relay connection
(`ClockConfig::syncFromRelays`, on by default) and `wiistero::unixTime()` returns the corrected time. Relays that send no `Date` header need
`ClockConfig::offsetSeconds`. Certificate validity also uses the console clock, so set the date and time in the Wii settings.

## Performance and memory

Measured in the Dolphin emulator's time base (an estimate of console speed; run the hardware test app with `--bench` on the real console for real numbers):

| Operation | Time |
| --- | --- |
| PBKDF2-SHA256, 600 000 iterations (a **password room**) | ≈ 30 s measured in the emulator before the key-schedule optimization; an estimated 17 s now |
| P-256 sign / verify / key generation | 28 ms / 98 ms / 25 ms |
| SHA-256 of 1 MiB | 191 ms |
| AES-256-GCM of 1 MiB | 1.5 s |

A session uses about 3.9 MB of heap, with about 13 MB of MEM1 and 55 MB of MEM2 still free while it runs. Key derivation runs off the game
thread, but avoid password rooms for casual play: the 600 000 iterations are Trystero's protocol constant and cannot be lowered.

Every default-attribute thread costs 256 KiB of heap (libogc's fixed 64 KiB stack overflowed, so the module raises it).

## Threads

`Client::update()` is the only place callbacks run. Behind it: the Wiistero worker thread (relays, TLS, timers, handshake, actions),
libdatachannel's threads (ICE, DTLS, SCTP; they only post work to the worker) and libjuice's poll thread. `WiisteroConfig::useWorkerThread = false`
runs the engine inside `update()` instead.

## Build the library from source

Most games should use the pack. To build the library, the examples and the hardware test app from [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew):

```sh
export DEVKITPRO=/opt/devkitpro
cmake -S . -B build-wii -DCMAKE_TOOLCHAIN_FILE=toolchains/WiiToolchain.cmake
cmake --build build-wii -j
cmake --build build-wii --target wiistero_pack          # the pack the release publishes
# build-wii/examples/boot.dol and build-wii/tests/hardware/boot.dol
```

The core is fetched at the tag pinned in the repository's `core.lock`; add `-DWIISTERO_CORE_DIR=../wiistero` to use a local checkout.
`-DWIISTERO_BUILD_WEBRTC=OFF` gives a signaling-only build. For a game that builds the library as part of its own project, use `FetchContent` on
wiistero-homebrew with the same toolchain file ([Installation](../getting-started/installation.md#2-build-from-source-with-fetchcontent)). On
Windows with MSYS2's GNU make add `-DCMAKE_DEPENDS_USE_COMPILER=OFF`. Without a local toolchain, use the `devkitpro/devkitppc` Docker image.

## Testing on a Wii

The test kit and the release gate are described in [Testing a platform](../platform-development/testing.md): a hardware test app runs
Wiistero's interoperability scenarios on the console against unmodified Trystero on your PC. For the Wii: put `boot.dol` and
`wiistero/hwtest.ini` (`host=<your PC's LAN address>`) on the SD card, and start the app from the Homebrew Channel. It appends its output to
`sd:/wiistero/hwtest.log`. In the **Dolphin** emulator use a FAT32 SD image (or `WiiSDCardEnableFolderSync`) with `host=127.0.0.1`.

## Known gaps

Verified on desktop and in Dolphin (and the release gate on a Wii), **not** verified beyond that:

* Long-session memory behaviour and the real IOS network stack under load (UDP receive buffer limits, `net_poll` edge cases, Wi-Fi power
  saving, DHCP/NAT variety).
* Entropy quality of the jitter source on real silicon: keep calling `addEntropy()`.
* TURN-assisted connections and STUN across two NATs (STUN server-reflexive gathering is exercised).
* mDNS candidate resolution (a short-lived thread resolves `.local` candidates from browsers; **not exercised**) and IPv6.
* The Wii U in vWii mode and the Wii mini.

---

## Implementation notes (for platform developers)

What it took to run libdatachannel on libogc. Each item was found by running the PowerPC binary; the code or comment next to it says why.
The module is `platforms/wii/` in wiistero-homebrew; pieces shared with the 3DS and Wii U are in `platforms/common/`.

**Build system**

* `toolchains/devkitPPC.cmake` adds `platforms/common/compat/include/` (headers libogc lacks: `sys/uio.h`, `ifaddrs.h`, `netinet/in_systm.h`,
  `netinet/ip.h`) with `-isystem`.
* The core's `cmake/patches/libdatachannel_portable.cmake` (with `WIISTERO_PATCH_DETACH=ON`) rewrites two `std::thread::detach()` calls, and
  `platforms/common/patches/libjuice_random.cmake` gives libjuice a random source. Both run as `FetchContent` `PATCH_COMMAND`s that
  `platforms/wii/platform.cmake` composes with `wiistero_console_patch_command()`. They are idempotent and fail loudly if upstream changes.
* usrsctp: libogc's `struct sockaddr` has `sa_len`, which makes usrsctp copy `sa_len` bytes of the `AF_CONN` address; its `sockaddr_conn` has no
  length byte, so the copy was empty and `usrsctp_bind()` failed with `EADDRNOTAVAIL`. The probe result is pre-seeded to `FALSE` in
  `wiistero_platform_prepare_dependencies()`.
* mbedTLS config (`platforms/wii/mbedtls_config.h`, on top of `platforms/common/mbedtls_config_console.h`): `MBEDTLS_PLATFORM_MS_TIME_ALT`,
  `MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG`, no default entropy sources.
* 64-bit atomics do not exist on the Gekko CPU (no `std::atomic<int64_t>`).

**POSIX gaps filled** (`platforms/wii/compat/` and `platforms/common/compat/`)

* `wii_posix.c`: `std::thread::detach()` is unsupported on this toolchain (`pthread_detach` returns `ENOSYS`, and the throw then kills the program
  from the thread destructor); libogc releases a thread's stack only in `pthread_join()`. Wiistero uses `wiistero_thread::DetachedThread`
  (`include/wiistero/spi/detached_thread.hpp`, join-on-detach enabled by `WIISTERO_DETACH_BY_JOIN`), which joins finished threads. `pthread_create` is
  wrapped (`--wrap`) so default-attribute threads get a **256 KiB** stack.
* `wii_compat.c`: IPv4-only `getaddrinfo`/`getnameinfo`/`getifaddrs` (the single interface from `net_gethostip()`) and `ioctl(FIONBIO)` applied to the
  wrapped `net_socket` id (libogc's POSIX `fcntl` does not reach IOS, which left UDP sockets blocking so libjuice's thread never ran its timers).
* `common/compat/fake_pipe.c`: an in-process `pipe()` with `poll`/`read`/`write`/`close` wrappers (libogc's `poll()` only knows sockets, and the IOS
  stack may not offer loopback UDP, so libjuice's wake-up pipe cannot be a socket pair); `common/compat/console_random.c` forwards
  `wiistero_console_random_buf` to the CSPRNG (libjuice's and usrsctp's random source).
* `socInit()` registers the `soc:` device behind libogc's POSIX `socket()`; without it `socket()` fails with `ENODEV`.

**Behaviour worth knowing**

* All randomness, including what libdatachannel's DTLS requests through PSA Crypto, comes from Wiistero's single CTR-DRBG.
* Unsigned timestamp subtraction: `now - lastTx` underflowed when a timestamp was taken a few ms after the poll's `now`. All such sites use `util::elapsedMs()`.
* `Setting IP ToS failed` and `ICE-TCP is disabled` log warnings are expected on the Wii.
