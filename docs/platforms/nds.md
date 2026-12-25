# Nintendo DS / DS Lite (experimental)

| | |
| --- | --- |
| Target ID | none: no pre-built pack is published |
| Platform module | `platforms/nds` in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Toolchain | devkitARM 16.x, calico, libnds and dswifi (devkitPro package group `nds-dev`) |
| Output | a `.nds` ROM |
| Status | ⚗️ **experimental**: builds locally, including the full WebRTC stack; **not built, tested or released by CI**, verified in **melonDS 1.1 (Direct Mode)** against Windows `arena.exe`; **not yet verified on a real DS** |

The DS port exists to find out how far Wiistero can be pushed onto a 4 MiB, 67 MHz console. It is **not** a supported platform and the
repository's GitHub Actions deliberately do not build it (a build that is unlikely to work well would only fail repeatedly).

## What works and what does not

| Piece | State |
| --- | --- |
| Platform module (`platforms/nds`): sockets over dswifi, a tick-based clock, a weak entropy source | compiles, links, and runs in melonDS 1.1 |
| Core, signaling clients, mbedTLS | compile, link, and connect to public Nostr relays (`wss://nos.lol`, `wss://relay.primal.net`) in melonDS 1.1 |
| WebRTC (libdatachannel with libjuice and usrsctp) | **works in melonDS 1.1** over dswifi through the shims below; the full stack is in the ROM (about 2.5 MB of the 4 MiB, ~418 KB heap free while connected) |
| The same code between two Windows programs | **verified**: two `arena.exe` copies find each other through public Nostr relays, open a data channel and exchange state |
| DS (melonDS 1.1, Direct Mode) ↔ Windows | **verified**: connects over public Nostr relays, completes ICE/DTLS/SCTP in ~23 s, renders both players and pulses, and stays connected for a 15-minute run (`tx=7433 rx=873 bad=0` on PC) |
| Real DS / DS Lite hardware | **not yet verified** with the fixed ROM (earlier hardware test confirmed `gstatic.com HTTP 301` before the relay/timeout/shim fixes) |

Expect tight headroom on real hardware: the heap left while connected is roughly 418 KiB (program image ~2.5 MiB), and the ARM946E-S needs
seconds for each ECDHE/ECDSA operation (the bottom screen shows the heap that is left). In melonDS, the idle-counter CPU meter reports
100% while online (14% offline), though rendering stays at 60 FPS; the DS port also logs that libjuice falls back to `rand()` for random bytes.

## How WebRTC is made to run on dswifi

libdatachannel, libjuice and usrsctp expect a POSIX stack that dswifi is not. `platforms/nds/compat` fills the gaps:

| Missing | Replacement |
| --- | --- |
| `poll()` | `nds_posix.c`: probes readability with a non-blocking `recv(MSG_PEEK)` every 5 ms; writability is assumed |
| `pipe()` (libjuice's and libdatachannel's wake-ups) | the in-process emulation shared with the Wii and 3DS ports (`platforms/common/compat/fake_pipe.c`), chained in front of the `poll()` above |
| `getaddrinfo()`, `getnameinfo()`, `getifaddrs()` | IPv4-only versions on top of `gethostbyname()` and `Wifi_GetIPInfo()` |
| `close()`, `fcntl(O_NONBLOCK)` on sockets | dswifi sockets are not file descriptors: mapped to `closesocket()` and `ioctl(FIONBIO)` |
| `socket()`, `bind()`, `recvfrom()`, `getsockname()` | `nds_posix.c` wraps all four: dswifi rejects non-zero protocol in `socket()`, does not pick an ephemeral port for port `0` in `bind()`, and leaves `sa_family == 0` in `recvfrom()`/`getsockname()` (which libjuice rejects) |
| `inet_pton()`, `inet_ntop()`, IPv6 types, `<net/if.h>`, `<poll.h>`, `MSG_NOSIGNAL`, `struct linger`, cmsg macros | headers in `compat/include` and `nds_extras.h`, force-included into usrsctp and libdatachannel |
| Atomic read-modify-write (ARMv5TE has no `ldrex`/`strex`) | `nds_atomic.c`: libgcc's `__atomic_*`/`__sync_*` functions, implemented by masking interrupts (one core) |
| `thread_local` (calico's linker script gives TLS 1 KiB; libdatachannel's per-thread `mt19937` needs 2.5 KiB) | the Wii U patch that keeps the engine in a pthread key |
| Thread stacks & priorities | `nds_threads.c` wraps `pthread_create()` to give `std::thread` 96 KiB (`-DWIISTERO_NDS_THREAD_STACK_SIZE=...`); `poll()` raises polling threads to priority `0x38` (above `0x3f` crypto workers) because calico does not time-slice |
| Handshake / consent timeouts | `platform.cmake` raises `WIISTERO_WS_HANDSHAKE_TIMEOUT_MS` and `WIISTERO_PEER_HANDSHAKE_TIMEOUT_MS` to 120 s; `patches/libjuice_consent.cmake` raises libjuice's `CONSENT_TIMEOUT` from 30 s to 120 s; core's `WIISTERO_CONNECT_TTL_MS` defaults to 60 s |
| usrsctp's 1 MiB windows | the core's `libdatachannel_backend.cpp` sets 32 KiB buffers when built with `WIISTERO_RTC_SCTP_BUFFER_BYTES` (the DS module defines it) |

dswifi is IPv4 only, so ICE gathers a single host candidate plus the server-reflexive one from STUN. Two players behind different NATs rely on
STUN hole punching (and TURN if you configure it), as everywhere else.

## Building

devkitARM's CMake support and its tools are used from devkitPro's MSYS2 shell on Windows, exactly like the Wii U and 3DS builds (build
directory inside MSYS, `-DCMAKE_DEPENDS_USE_COMPILER=OFF`):

```sh
export DEVKITPRO=/opt/devkitpro
cd /path/to/wiistero-homebrew
cmake -S . -B /tmp/build-nds -DCMAKE_TOOLCHAIN_FILE=$PWD/toolchains/NDSToolchain.cmake -DCMAKE_DEPENDS_USE_COMPILER=OFF \
      -DWIISTERO_CORE_DIR=/path/to/wiistero -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build /tmp/build-nds -j8
```

`toolchains/NDSToolchain.cmake` wraps devkitPro's own `NDS.cmake`, so `nds_create_rom()` is available. The toolchain file has to be an absolute path.
The ROMs land in `/tmp/build-nds/examples/` (`basic_room_nds.nds`, a minimal client) and `/tmp/build-nds/examples/arena/` (`wiistero_arena.nds`,
plus `wiistero_arena_emu.nds` built with `-DWIISTERO_EMULATOR_AP=1` to connect straight to melonDS's emulated `melonAP` on channel 6).
`-DWIISTERO_BUILD_WEBRTC=OFF` gives a signaling-only build.

### Implementation notes for platform developers

* **Threads** need no work beyond the stack size: calico implements newlib's `__syscall_thread_*`, lock and condition-variable hooks, so `std::thread`, `std::mutex` and
  `std::condition_variable` work. calico threads are priority based and do not time-slice: a thread runs until it blocks, so keep `client.update()` and drawing short.
* **dswifi** connects with `Wifi_InitDefault(WFC_CONNECT)`, which uses the access point saved in the DS firmware's Wi-Fi settings and **blocks**
  until it is joined. `net_init` does this; Wi-Fi then stays up for the life of the program. TCP connects block the helper thread the core calls from
  (there is no `poll()` to wait with), so the connect timeout is not honoured. The firmware's settings support only open and WEP networks, and the Nintendo WFC service is shut down: games should use the in-game setup below instead.
* **Wi-Fi setup in the game.** `examples/arena/ds_wifi_setup.hpp` (`dswifi_setup::run()`) is a reusable screen on dswifi's own `wfc` API: it scans, lists the networks (signal, Open/WEP/WPA/WPA2), takes the key on the touch keyboard (hidden SSIDs too), connects, and saves the network to `fat:/wiistero/wifi.cfg` (SSID and key in plain text) to reconnect on the next start. It then calls `wiistero_nds_wifi_adopt()` so the platform module reuses the connection instead of starting the firmware's WFC one. Needs `fatInitDefault()` for saving; hold SELECT at start-up in the demo to forget the saved network.
* **The data cache is not coherent with DMA.** Flush (`DC_FlushRange`) before DMA-ing RAM into VRAM, and do not DMA-fill cached RAM.
* **Entropy.** The DS has no hardware random generator; the module mixes the tick counter, the real-time clock, the scanline counter and CPU-timing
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

The DS shows the arena on the top screen and, on the bottom screen: the Wi-Fi IP, the **frame rate**, the **system CPU load** (a lowest-priority
thread counts when nothing else runs; the load is the missing share of that count), **memory** (4 MiB total, program image, heap used, heap free), the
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
