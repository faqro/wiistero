# Nintendo Wii U

| | |
| --- | --- |
| Target ID | `wiiu-ppc` |
| Platform module | `platforms/wiiu` in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Toolchain | devkitPPC 16.x and WUT, the Wii U Toolchain (devkitPro package group `wiiu-dev`) |
| Output | an `.rpx` and a `.wuhb` (Aroma), and the `wiiu-ppc` pack |
| Status | 🧪 verified in the Cemu 2.6 emulator; **not yet tested on a real Wii U** |
| Requires | core `v0.27.0a7` or later (earlier releases contain a `thread_local` that cannot be linked on the Wii U) |

The Wii U build includes the complete WebRTC stack (libdatachannel, libjuice, usrsctp, mbedTLS on WUT) and `wss://` with certificate verification.
It passes the interoperability scenarios, including the public `wss://` relays, in Cemu. Real hardware, with its Wi-Fi, CPU speed, memory and clock, is
untested.

## Use Wiistero in a Wii U game

You need devkitPro with `wiiu-dev`, CMake 3.21+ and `DEVKITPRO` set.

```cmake
# configure with: -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/WiiUToolchain.cmake
include(cmake/WiisteroFetch.cmake)                      # from the core repository at the tag you use
wiistero_use_prebuilt(TARGET wiiu-ppc GIT https://github.com/faqro/wiistero-homebrew TAG v0.27.0a7)

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)   # wut and m are part of the pack's link line
```

(`wiistero_use_prebuilt` knows `wii-ppc` and `3ds-armv6k` as belonging to wiistero-homebrew; for `wiiu-ppc` pass `GIT` as above.)

Turn the ELF into something runnable: `elf2rpl` produces the `.rpx` and `wuhbtool` the `.wuhb`. The module defines `wiistero_wiiu_package()` that does
both, and it is what the examples use when you build from a checkout of wiistero-homebrew:

```cmake
wiistero_wiiu_package(mygame NAME "My game" SHORTNAME "My game" AUTHOR "Me")
```

The toolchain file has to be known before the first `project()` call, so pass it on the command line.
Game code is the same as on any platform; call `client.update()` once per frame and leave the loop when `WHBProcIsRunning()` turns false.

## What your game must do

* **Call `client.update()` once per frame.**
* **Provide a CA bundle** for `wss://`: no trust store is exposed as PEM. Ship `cacert.pem` on the SD card (the examples read
  `fs:/vol/external01/wiistero/cacert.pem`) and pass its contents in `config.tls.caBundlePem`.
* **Feed entropy.** There is no documented hardware RNG: CPU-timing jitter, the time bases and addresses seed mbedTLS' DRBG. Call
  `wiistero::addEntropy()` with controller and timing noise, as the example does with the GamePad state.
* **Clock.** The console stores local time; the library corrects it from the relay's `Date` header (`ClockConfig::syncFromRelays`).
* **Network start-up.** WUT starts the socket library and an asynchronous Wi-Fi connection before `main()`; `networkInit()` does not block, and the
  first TCP connection waits (up to 30 s, on its helper thread) until `ACIsApplicationConnected()` says the connection is up. A game that replaced
  `__init_wut_socket` gets the library started and stopped by Wiistero.
* IPv4 only (nsysnet has no IPv6).

## Limitations that affect your code

* **No `thread_local`.** WUT keeps per-thread data in coreinit; `elf2rpl` rejects the `TPREL` relocations of `thread_local`, and devkitPPC's GCC has no
  emulated-TLS mode. **Your own code must not use `thread_local`** (use `OSSetThreadSpecific` or pthread keys). 64-bit `std::atomic` does not link
  either (there is no `libatomic` for the 750).
* **`-fno-if-conversion`.** libstdc++'s overflow checks (for example copying a `shared_ptr`) become conditional trap instructions (`tweq`). They are no-ops
  on hardware, but **Cemu 2.6 hangs on every one of them**. The toolchain file and the module add `-fno-if-conversion`; add the flag to your own code when
  you test in Cemu.
* **32 sockets.** WUT's socket layer exposes 32 descriptors, so `poll()` handles at most 32; many peer connections can exhaust them.
* **Threads.** `std::thread` runs on WUT's newlib hooks (`OSCreateThread`); worker threads get a 512 KiB stack (`WIISTERO_WIIU_THREAD_STACK_SIZE`).

## Tuning

| Cache variable | Meaning |
| --- | --- |
| `WIISTERO_WIIU_THREAD_STACK_SIZE` | default stack of worker threads in bytes (default 524288) |

## Build the library from source

```sh
export DEVKITPRO=/opt/devkitpro
cmake -S . -B build-wiiu -DCMAKE_TOOLCHAIN_FILE=toolchains/WiiUToolchain.cmake     # in a checkout of wiistero-homebrew
cmake --build build-wiiu -j
cmake --build build-wiiu --target wiistero_pack
```

The core is fetched at the tag pinned in `core.lock` (or `-DWIISTERO_CORE_DIR=../wiistero`). The example is built into
`build-wiiu/examples/basic_room_wiiu.rpx` / `.wuhb`. devkitPro's own `WiiU.cmake` toolchain (`powerpc-eabi-cmake`) should work too, but has not been tried.
On Windows with MSYS2 add `-DCMAKE_DEPENDS_USE_COMPILER=OFF`. Without a local toolchain use the `devkitpro/devkitppc` image.

## Running and testing

* **Console (Aroma or Homebrew Launcher):** copy the `.wuhb` (Aroma) or the `.rpx` plus a `meta.xml` (Homebrew Launcher) to `sd:/wiiu/apps/<name>/`.
* **Cemu:** `Cemu.exe -g <file>.rpx` (or `.wuhb`). The SD card is the `sdcard` folder of Cemu's user data directory (`%APPDATA%\Cemu\sdcard`, or
  `portable\sdcard` next to a portable Cemu). `host=127.0.0.1` reaches an orchestrator on the same PC. Turn on OSReport logging (Debug > Logging) to see
  the console output in Cemu's `log.txt`.

The hardware test app (`wiistero_hwtest_wiiu.rpx` / `.wuhb`) runs Wiistero's interoperability scenarios; see [Testing a platform](../platform-development/testing.md).
It reads `sd:/wiistero/hwtest.ini` (`host=`, `port=`) and, for `--public`, `sd:/wiistero/cacert.pem` (WUT mounts the SD card as `fs:/vol/external01`).
HOME exits.

## Known gaps

* **Real hardware has not been tested**: nsysnet's behaviour, Wi-Fi association timing (`ACConnectAsync`), the 32-socket limit under many peer connections, memory
  and CPU headroom, the console clock.
* `getifaddrs()` falls back to a `/24` mask if the subnet cannot be read.
* There is no hardware entropy source.
* The CI and release jobs for the Wii U have been written but have not run yet.

---

## Implementation notes (for platform developers)

| Piece | How |
| --- | --- |
| TCP | `getaddrinfo()` plus a non-blocking `connect()` with a `poll()` timeout; the signaling client then polls the socket |
| UDP / ICE | libjuice and usrsctp use WUT's POSIX socket layer (`socket`, `bind`, `sendto`, `recvfrom`, `poll` through nsysnet's `select`) |
| Interfaces | `getifaddrs()` reports the one interface from `ACGetAssignedAddress()` and the subnet |

Workarounds in `platforms/wiiu/`:

* **Thread-local storage.** libdatachannel's one use (the random engine in `src/impl/utils.hpp`) is rewritten to a pthread key
  (`platforms/wiiu/patches/libdatachannel_tls.cmake`); the one in the core (`reportDecryptErr`) was replaced by a mutex-guarded map in `v0.27.0a7`.
* **Resolver shims** (`compat/wiiu_compat.c`, linked with `--wrap=getaddrinfo,freeaddrinfo,getnameinfo`). libjuice asks for `AF_UNSPEC`, `AI_ADDRCONFIG`
  and a `NULL` node; nsysnet implements only `AI_PASSIVE`, `AI_CANONNAME` and `AI_NUMERICHOST`. Lookups that need no DNS are answered locally, other names go to
  nsysnet, and `getnameinfo()` is numeric.
* **IPv6 types.** nsysnet has no IPv6. The module declares the IPv6 types libjuice, usrsctp and libdatachannel mention (`compat/include/netinet/in.h`, and
  a standard-sized `sockaddr_storage` in `compat/include/sys/socket.h`, because WUT's is 16 bytes), refuses other families in `socket()` and resolves IPv4 only.
* **`pipe()` and `poll()`.** The shared emulated pipes (`platforms/common/compat/fake_pipe.c`) wake libjuice's poll thread; `poll()` reports a descriptor
  that was just closed by another thread as `POLLNVAL`.
* **`pthread_create()` and `--wrap`.** newlib's reference to `__syscall_thread_create` is weak: `--wrap` alone turns it into a null reference in a program
  that never pulls in the wrapper, and `std::thread` then throws `ENOSYS`. The module links with `-u __wrap___syscall_thread_create`.

**Cemu 2.6 quirks.** Cemu's nsysnet is a thin layer over the host sockets with many assertions (it throws on a `setsockopt()` level or option it does not
know, or on a failed non-blocking `connect()` read back through `SO_ERROR`), and some calls are missing: `getnameinfo()` and `freeaddrinfo()` (a name
lookup leaks its result there), `OSSetThreadRunQuantum` and `VPADInit` (warnings). `select()` with a `NULL` timeout returns at once instead of
blocking; Wiistero never asks for that. If something that works on a console crashes Cemu, `log.txt` after the crash lists the guest call stack.
