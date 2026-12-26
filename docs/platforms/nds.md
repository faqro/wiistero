# Nintendo DS / DS Lite (experimental)

| | |
| --- | --- |
| Target ID | none: no pre-built pack is published |
| Platform module | `platforms/nds` in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Toolchain | BlocksDS (Wonderful Toolchain GCC `arm-none-eabi`, picolibc, libnds and lwIP-based dswifi9) |
| Output | a `.nds` ROM |
| Status | ⚗️ **experimental**: builds locally with BlocksDS, including the full WebRTC stack (**~1.6 MiB ROM**, Thumb + ARM-mode crypto); **not built, tested or released by CI**; earlier devkitARM build was verified in **melonDS 1.1 (Direct Mode)** against Windows `arena.exe`; **not yet verified on a real DS** |

The DS port exists to find out how far Wiistero can be pushed onto a 4 MiB, 67 MHz console. It is **not** a supported platform and the
repository's GitHub Actions deliberately do not build it (a build that is unlikely to work well would only fail repeatedly).

## What works and what does not

| Piece | State |
| --- | --- |
| Platform module (`platforms/nds`): sockets over BlocksDS dswifi9 (lwIP), system-counter clock, weak entropy source | compiles and links with BlocksDS |
| Core, signaling clients, mbedTLS (trimmed config, `-marm -O2`) | compile and link with BlocksDS |
| WebRTC (libdatachannel with libjuice and usrsctp, `sctp_debug=OFF`) | compiles and links with BlocksDS (`wiistero_arena.nds` ~1.6 MiB, `basic_room_nds.nds` ~1.6 MiB) |
| Earlier devkitARM build in melonDS 1.1 ↔ Windows | previously verified over public Nostr relays (`tx=7433 rx=873 bad=0` over 15 min) |
| BlocksDS build in melonDS 1.1 / real DS hardware | **not yet verified at runtime** |

Expect tight headroom on real hardware: the ARM946E-S needs seconds for each ECDHE/ECDSA operation (the bottom screen shows the heap that is left).

## Footprint optimizations applied for BlocksDS

| Optimization | Impact |
| --- | --- |
| Hybrid **Thumb** default (`NDS_ARCH_THUMB=ON` in `NDSToolchain.cmake`) with **`-marm -O2`** kept on `mbedcrypto`/`everest`/`p256m`, and `-O2` on the core's `json.cpp` (every message) | cuts `wiistero_arena.elf` `.text` from **2.00 MiB → 1.54 MiB** while keeping crypto in 32-bit ARM mode; `-O2` halves JSON parse time |
| Trimmed `platforms/nds/mbedtls_config.h` (drops TLS 1.3, RIPEMD-160, ARIA, Camellia, DES, DHM, ECJPAKE, LMS/LMOTS, CCM, CMAC, NIST KW, PKCS5/12, SHA-3, unused curves, PSK/DHE/RSA key exchanges, tickets/reneg/cache, debug/error/self-test) + `sctp_debug=OFF` | cuts `.text` by **~293 KiB** (embedded mbedTLS is used instead of `blocksds-mbedtls` because `dswifi9` does not embed mbedTLS and Wiistero needs `MBEDTLS_USER_CONFIG_FILE` options like `MBEDTLS_SSL_DTLS_SRTP`, `SECP256K1`, `MBEDTLS_PSA_CRYPTO_EXTERNAL_RNG`, and `MBEDTLS_SSL_OUT_CONTENT_LEN=4096`) |
| VRAM bank A/B double-buffering in `examples/arena/main_nds.cpp` | removes the 96 KiB `gFrame` RAM buffer (**`.bss` 132 KiB → 36 KiB**) and eliminates the 96 KiB `DC_FlushRange` + `dmaCopyWords` copy every frame |
| Cooperative yields (`cothread_yield_irq(IRQ_VBLANK)`, `poll()` in `httpPing()`, removed spinning `idleMain` cothread) | lets lwIP and Wiistero cothreads run during VBlank/network waits and lets the ARM9 sleep when idle; `ds_wifi_setup.hpp` uses a fixed scan buffer instead of per-refresh `std::vector` allocations |

Combined, `wiistero_arena.elf` dropped from **2,428,268 B → 1,581,276 B (-847 KiB / -34.9%)**. BlocksDS v1.25.0's `cothread` scheduler is cooperative only (no preemptive mode).

## How WebRTC is made to run on BlocksDS

BlocksDS's `dswifi9` is based on **lwIP**, so it already provides `poll()`, `select()`, `getaddrinfo()`, `freeaddrinfo()`, `inet_pton()`,
`inet_ntop()`, `in6addr_any`, `socket()`, `bind()`, `recvfrom()`, `getsockname()`, `fcntl()`, `ioctl()`, `read()`, `write()` and `close()`.
`platforms/nds/compat` fills the remaining gaps:

| Missing | Replacement |
| --- | --- |
| `pipe()` (libjuice's and libdatachannel's wake-ups) | the in-process emulation shared with the Wii and 3DS ports (`platforms/common/compat/fake_pipe.c`), chained in front of dswifi9's `poll()`/`read()`/`write()`/`close()` and `nds_posix.c`'s `__wrap_fcntl()` |
| `getnameinfo()`, `gai_strerror()`, `getifaddrs()` | IPv4/IPv6 helpers in `nds_posix.c` on top of `Wifi_GetIPInfo()` |
| `in6addr_loopback`, IPv6 macros, `<net/if.h>`, `<sys/uio.h>`, `MSG_EOR`, `struct linger`, cmsg macros | headers in `compat/include` and `nds_extras.h`, force-included into usrsctp and libdatachannel |
| `udp_sendto` symbol collision | `platform.cmake` compiles `libjuice` with `-Dudp_sendto=juice_udp_sendto` so it does not collide with lwIP's `udp_sendto` in `libdswifi9.a` |
| POSIX threads & C++ concurrency (`Wonderful Toolchain` GCC is built with `--disable-threads` / picolibc) | `compat/include/pthread.h` + `compat/nds_threads.c` implement pthreads on top of libnds `cothread`: 96 KiB stacks by default (the game's threads, and libdatachannel's pool workers, which run the DTLS handshake) and 48 KiB for the network stack's other threads, which `platform.cmake` compiles with `-Dpthread_create=wiistero_nds_pthread_create_small` (`WIISTERO_NDS_THREAD_STACK_SIZE` / `WIISTERO_NDS_SMALL_STACK_SIZE`); cothreads are always detached and joined by the shim, because a finished joinable cothread keeps BlocksDS 1.25.0's scheduler from halting; `compat/include/{mutex,condition_variable,future,shared_mutex,bits/std_thread.h,bits/this_thread_sleep.h}` provide the C++ standard library types |
| `clock_gettime()`, `nanosleep()`, `std::chrono::steady_clock::now()` | `nds_compat.c` wraps `clock_gettime()` (overriding libnds9's `ENOSYS` stub) and implements `nanosleep()` via `usleep()`; `platform_nds.cpp` wraps `std::chrono::_V2::steady_clock::now()` to use BlocksDS's 64-bit system counter (Timer 2, ~2 µs resolution) instead of the RTC |
| A blocking `usleep()` (BlocksDS's spins until the deadline, which kept the ARM9 busy for usrsctp's 10 ms timer thread) | `nds_compat.c` wraps `usleep()` for the whole program: sleepers block on a hardware timer and the FIFO interrupt, so the scheduler can halt the CPU. It takes **timer 1**; a game that needs it calls `wiistero_nds_set_sleep_timer()` (`compat/include/wiistero_nds.h`, or `-DWIISTERO_NDS_SLEEP_TIMER=` at pack build time) to use another timer, or -1 to spin as libnds does |
| Atomic read-modify-write (ARMv5TE has no `ldrex`/`strex`) | `nds_atomic.c`: libgcc's `__atomic_*`/`__sync_*` functions, implemented with `enterCriticalSection()`/`leaveCriticalSection()` (`__sync_synchronize` comes from `ds_arm9.specs`) |
| `thread_local` per-thread `mt19937` (2.5 KiB) | the Wii U patch keeps the engine in a pthread key on the heap rather than in every cothread's TLS block |
| Handshake / consent timeouts | `platform.cmake` raises `WIISTERO_WS_HANDSHAKE_TIMEOUT_MS` and `WIISTERO_PEER_HANDSHAKE_TIMEOUT_MS` to 120 s; `patches/libjuice_consent.cmake` raises libjuice's `CONSENT_TIMEOUT` from 30 s to 120 s; core's `WIISTERO_CONNECT_TTL_MS` defaults to 60 s |
| usrsctp's 1 MiB windows | the core's `libdatachannel_backend.cpp` sets 32 KiB buffers when built with `WIISTERO_RTC_SCTP_BUFFER_BYTES` (the DS module defines it) |

usrsctp is built IPv4-only (`sctp_inet6=OFF`) to save RAM on the DS.

## Building

BlocksDS's CMake toolchain requires a POSIX-like environment (on Windows, use WSL Ubuntu, Linux, macOS, or MSYS2):

```sh
export WONDERFUL_TOOLCHAIN=/opt/wonderful
export BLOCKSDS=/opt/wonderful/thirdparty/blocksds/core
cd /path/to/wiistero-homebrew
cmake -S . -B "$HOME/build-nds" -DCMAKE_TOOLCHAIN_FILE=$PWD/toolchains/NDSToolchain.cmake \
      -DWIISTERO_CORE_DIR=/path/to/wiistero -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build "$HOME/build-nds" -j8
```

`toolchains/NDSToolchain.cmake` wraps BlocksDS's own `BlocksDS.cmake`, so `nds_create_rom()` is available. The toolchain file has to be an absolute path.
The ROMs land in `$HOME/build-nds/examples/` (`basic_room_nds.nds`, a minimal client) and `$HOME/build-nds/examples/arena/` (`wiistero_arena.nds`,
plus `wiistero_arena_emu.nds` built with `-DWIISTERO_EMULATOR_AP=1` to connect straight to melonDS's emulated `melonAP` on channel 6).
`-DWIISTERO_BUILD_WEBRTC=OFF` gives a signaling-only build.

### Implementation notes for platform developers

* **Threads.** BlocksDS `libnds` provides cooperative stackful coroutines (`cothread`) with per-thread TLS, which `dswifi9`'s lwIP thread also uses.
  `compat/nds_threads.c` implements pthreads on top of `cothread`; because scheduling is cooperative, threads switch when they yield or block in
  `usleep()`, `poll()`, `select()`, `recv()`, mutex/condvar waits or `swiWaitForVBlank()`. Keep `client.update()` and drawing short.
* **Timers.** Call `systemCounterSetup()` at startup (Timer 2 is the 64-bit system counter; Timer 3 is used by `dswifi9` on ARM9). `platform_nds.cpp`
  also calls it lazily via `wiistero_nds_ensure_counter()`.
* **dswifi9.** Uses lwIP with native `poll()`, `select()`, `getaddrinfo()`, `inet_pton()`, `inet_ntop()` and WPA2 support via `Wifi_ConnectSecureAP()`.
  `net_init` calls `Wifi_InitDefault(WFC_CONNECT)` only if the game has not already adopted a connection with `wiistero_nds_wifi_adopt()`.
  Note that `libfat` is built into `libnds9` in BlocksDS (do not link a separate `-lfat`).
* **Wi-Fi setup in the game.** `examples/arena/ds_wifi_setup.hpp` (`dswifi_setup::run()`) is a reusable screen on BlocksDS `dswifi9`'s scan/connect API
  (`Wifi_ScanModeFilter()`, `Wifi_GetAPData()`, `Wifi_ConnectOpenAP()`, `Wifi_ConnectSecureAP()`): it scans, lists the networks (signal, Open/WEP/WPA/WPA2),
  takes the key on the touch keyboard (hidden SSIDs too), connects, and saves the network to `fat:/wiistero/wifi.cfg` (SSID and key in plain text) to
  reconnect on the next start. It then calls `wiistero_nds_wifi_adopt()` so the platform module reuses the connection. Needs `fatInitDefault()` for saving;
  hold SELECT at start-up in the demo to forget the saved network.
* **The data cache is not coherent with DMA.** Flush (`DC_FlushRange`) before DMA-ing RAM into VRAM, and do not DMA-fill cached RAM.
* **Entropy.** The DS has no hardware random generator; the module mixes the system counter, the real-time clock, the scanline counter and CPU-timing
  jitter. Feed button and touch timing to `wiistero::addEntropy()`.
* **No trust store**: pass a CA bundle in `tls.caBundlePem` (for example from `fat:/wiistero/cacert.pem`). The demo game runs without one, with `tls.verifyPeer = false`.

## Wiistero Arena (demo game)

A small multiplayer game that runs on the DS and on Windows and plays across the two over WebRTC. Everyone is a dot on a 256×192 field; movement and
pulses are shared with everyone in the room.

| | DS | Windows |
| --- | --- | --- |
| Move | D-pad | WASD or arrow keys |
| Pulse | A | Space |
| Quit | START | Esc or Q |

The DS shows the arena on the top screen (double-buffered across VRAM banks A and B) and, on the bottom screen: the Wi-Fi IP, the **frame rate**, the **main-loop CPU load** (active frame work share, letting the ARM9 sleep in `cothread_yield_irq(IRQ_VBLANK)` when idle), **memory** (4 MiB total, program image, heap used, heap free), the
relay/connection state, packet counters, the number of connected peers and the last error. The Windows build prints frames per second, process CPU and
working-set memory.

Both join the Nostr room `arena` of app `wiistero-arena-demo` and send a 14-byte state packet (`WAR1`, id, x, y, colour, pulse counter; little endian) on one
action about 10 times a second while moving and once a second when idle. Packets are validated and positions clamped; nothing a peer sends is trusted.
The game logic (`arena_game.hpp`) and the networking (`arena_net.hpp`) are shared by both builds; only the front ends (`main_nds.cpp`,
`main_desktop.cpp`) differ.

Build the Windows version with any CMake compiler (MinGW-w64 or MSVC); it builds Wiistero from the core checkout, downloading mbedTLS and libdatachannel:

```sh
cmake -S examples/arena -B build-arena -G Ninja -DWIISTERO_CORE_DIR=/path/to/wiistero
cmake --build build-arena
build-arena/arena.exe --selftest       # packet-format checks
build-arena/arena.exe                  # joins the room: run it on a PC while the DS runs the ROM
build-arena/arena.exe --bot --seconds 30   # moves by itself, prints a summary and quits
```

To try it on a DS, copy `wiistero_arena.nds` to the flash cartridge, start it and set up Wi-Fi on the bottom screen (D-pad and A to pick a network, type the key on the touch keyboard; WPA2 works), then start `arena.exe` on a PC with internet access.
