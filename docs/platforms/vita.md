# PlayStation Vita

| | |
| --- | --- |
| Target ID | `vita-armv7` |
| Platform module | `platforms/vita` in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Toolchain | [VitaSDK](https://vitasdk.org) (GCC 15 `arm-vita-eabi`, newlib, CMake 3.21+) |
| Output | a SELF (`eboot.bin`) packed in a `.vpk`, and the `vita-armv7` pack |
| Status | 🧪 verified in the Vita3K emulator (v0.2.1); **not yet tested on a real PS Vita** |

The Vita build includes the complete WebRTC stack (libdatachannel, libjuice, usrsctp, mbedTLS on VitaSDK's newlib) and `wss://` with certificate
verification. In Vita3K it passes every interoperability scenario against unmodified Trystero, including password rooms and the public `wss://`
relays. Real hardware, with its Wi-Fi, CPU speed, memory and clock, is untested.

## Use Wiistero in a Vita game

You need VitaSDK (`VITASDK` set) and CMake 3.21+.

```cmake
# configure with: -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/VitaToolchain.cmake   (or VitaSDK's own vita.toolchain.cmake)
include(cmake/WiisteroFetch.cmake)                      # from the core repository at the tag you use
wiistero_use_prebuilt(TARGET vita-armv7 TAG v0.27.0a7)

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)   # libpthread, the SceNet stubs and m are part of the pack's link line
```

Turn the ELF into something installable with VitaSDK's own `vita_create_self()` and `vita_create_vpk()` (`include($ENV{VITASDK}/share/vita.cmake)`). The module
wraps both as `wiistero_vita_package()`, which is what the examples use when you build from a checkout of wiistero-homebrew:

```cmake
wiistero_vita_package(mygame TITLE_ID ABCD12345 NAME "My game" [VERSION 01.00] [CONTENT <dir with sce_sys/ assets>])
```

The title ID is four capital letters and five digits. The package is a normal (safe-mode) application: it needs no extended permissions.

Game code is the same as on any platform; call `client.update()` once per frame. A game that links the pack with VitaSDK's own toolchain file must keep
`CMAKE_FIND_ROOT_PATH_MODE_PACKAGE` at `BOTH` (or use `wiistero_use_prebuilt()`, which does not depend on it) so that `find_package()` can see the unpacked pack.

## What your game must do

* **Call `client.update()` once per frame.**
* **Raise the heap.** newlib's default heap is small. Define `unsigned int _newlib_heap_size_user = 128 * 1024 * 1024;` (or what your game needs) in your
  program. TLS, the CA bundle copies and WebRTC need several MiB on top of your own.
* **Provide a CA bundle** for `wss://`: no trust store is exposed as PEM. Ship `cacert.pem` (the examples read `ux0:data/wiistero/cacert.pem`) and pass its
  contents in `config.tls.caBundlePem`.
* **Entropy.** The platform seeds the CSPRNG from the kernel's hardware generator (`sceKernelGetRandomNumber`). Calling `wiistero::addEntropy()` with
  controller and timing noise costs nothing.
* **Clock.** The console keeps local time; the library corrects it from the relay's `Date` header (`ClockConfig::syncFromRelays`).
* **Network start-up.** `networkInit()` loads the `SceNet` module, calls `sceNetInit()` with a 1 MiB buffer and `sceNetCtlInit()`; `networkShutdown()` undoes
  what it did. A game that already brought the network up keeps ownership: Wiistero notices that sockets work and leaves the module alone.
* Save the identity (`config.identityPath`) under `ux0:data/<your app>/`.
* IPv4 only (SceNet has no IPv6).

## Limitations that affect your code

* **Link libpthread whole.** libstdc++ reaches `pthread_once()`, `pthread_cancel()` and friends through weak references. In a static build nothing else pulls
  them in, so without `-Wl,--whole-archive -lpthread -Wl,--no-whole-archive` `std::thread` throws "Enable multithreading to use std::thread" and the first
  function-local static crashes. The pack's link line already has it; a plain Makefile must add it.
* **`--wrap` flags.** The pack links with `--wrap=poll,read,write,close,fcntl,getaddrinfo,pthread_create`: the first five serve the emulated `pipe()` that libjuice
  needs, `getaddrinfo` resolves IPv4 only, and `pthread_create` gives `std::thread` workers a 256 KiB stack. They are part of the pack's link options.
* **SceNet descriptors.** Sockets are newlib descriptors on top of SceNet; the module switches them to non-blocking with `SO_NONBLOCK` (VitaSDK has no
  `FIONBIO`).
* **Threads.** `std::thread` runs on VitaSDK's pthread (PTE) over `sceKernelCreateThread`; worker threads get a 256 KiB stack
  (`WIISTERO_VITA_THREAD_STACK_SIZE`).

## Tuning

| Cache variable | Meaning |
| --- | --- |
| `WIISTERO_VITA_THREAD_STACK_SIZE` | default stack of worker threads in bytes (default 262144) |
| `WIISTERO_VITA_NET_BUFFER_SIZE` | memory handed to `sceNetInit()` in bytes (default 1048576); raise it with many peer connections |

## Build the library from source

```sh
export VITASDK=/usr/local/vitasdk
cmake -S . -B build-vita -DCMAKE_TOOLCHAIN_FILE=toolchains/VitaToolchain.cmake     # in a checkout of wiistero-homebrew
cmake --build build-vita -j
cmake --build build-vita --target wiistero_pack
```

The core is fetched at the tag pinned in `core.lock` (or `-DWIISTERO_CORE_DIR=../wiistero`). The examples are built into
`build-vita/examples/basic_room_vita.vpk` and `build-vita/tests/hardware/wiistero_hwtest_vita.vpk`. The example and the test app print through VitaSDK's debug
screen, which is built from `samples/common/debugScreen.c` of the SDK. Without a local toolchain use the `vitasdk/vitasdk` Docker image.

On Windows, download the `vitasdk-x86_64-w64-mingw32-*.tar.bz2` archive from [vitasdk/autobuilds](https://github.com/vitasdk/autobuilds/releases), unpack it with
Windows' own `tar.exe` (an MSYS `tar` reads `C:` as a host name) and set `VITASDK` to the folder that contains `bin/`, `share/` and `arm-vita-eabi/`. Use a native
CMake and Ninja, not the MSYS ones (`PATH=%VITASDK%\bin;...`):

```bat
cmake -S . -B C:/build/vita -G Ninja -DCMAKE_TOOLCHAIN_FILE=toolchains/VitaToolchain.cmake -DCMAKE_BUILD_TYPE=Release
```

## Running and testing

* **Console:** install the `.vpk` with VitaShell (it needs HENkaku or another custom firmware). Put `hwtest.ini` in `ux0:data/wiistero/`.
* **Vita3K** (v0.2.1 and later, with the firmware installed): `Vita3K.exe --frontend sdl wiistero_hwtest_vita.vpk` installs the VPK and runs it in a plain window
  (`Vita3K.exe --frontend sdl -r WSTR00002` runs the installed copy). Vita3K's `ux0:` is the `ux0` folder of its preferences path
  (`%APPDATA%\Vita3K\Vita3K\ux0` on Windows); the app's `sceClibPrintf` output lands in `vita3k.log` next to `Vita3K.exe`. In the emulator use the PC's LAN address as
  `host=`.

The hardware test app (`wiistero_hwtest_vita.vpk`) runs Wiistero's interoperability scenarios; see [Testing a platform](../platform-development/testing.md).
It reads `ux0:data/wiistero/hwtest.ini` (`host=`, `port=`) and, for `--public`, `ux0:data/wiistero/cacert.pem`. START exits.

## Known gaps

* **Real hardware has not been tested**: SceNet's behaviour (buffer exhaustion with many peers, resolver timeouts), Wi-Fi association timing, memory and CPU headroom, the
  console clock, suspending the app (the PS button closes sockets: leave the room and rejoin).
* `getifaddrs()` reports one interface from `sceNetCtlInetGetInfo()`; it reports none while offline.
* The CI and release jobs for the Vita have been written but have not run yet.

---

## Implementation notes (for platform developers)

| Piece | How |
| --- | --- |
| TCP | `getaddrinfo()` plus a non-blocking `connect()` with a `poll()` timeout; the signaling client then polls the socket |
| UDP / ICE | libjuice and usrsctp use VitaSDK's newlib sockets (`socket`, `bind`, `sendto`, `recvfrom`, `poll`) over SceNet |
| Interfaces | `getifaddrs()` (`compat/vita_compat.c`) reports the one interface from `SceNetCtl` |
| Entropy, clock | `sceKernelGetRandomNumber()`, `sceKernelGetProcessTimeWide()` |

Workarounds in `platforms/vita/`:

* **`struct sockaddr_conn`** (`patches/usrsctp_sconn_len.cmake`). VitaSDK's socket addresses are BSD style (`sa_len`, then a one-byte family). usrsctp's public
  `sockaddr_conn`, which libdatachannel uses as the address of its SCTP-over-DTLS transport, has the length byte only on the BSD family; without it every
  `usrsctp_bind()` failed with `EAFNOSUPPORT`. The patch adds `__vita__` to that list and the module defines `HAVE_SCONN_LEN` for usrsctp and libdatachannel.
* **IPv6 constants** (`compat/include/netinet/in.h`). VitaSDK declares the IPv6 types but not the constants and macros libjuice, usrsctp and libdatachannel mention.
  The module adds them (and `in6addr_any`); no IPv6 socket is ever created.
* **Missing headers and constants.** `sys/uio.h`, `sys/ioctl.h` and `net/if.h` (`compat/include`), and the cmsg API, `MSG_NOSIGNAL`, `SOMAXCONN`
  (`compat/vita_extras.h`, force-included when compiling libjuice, usrsctp and libdatachannel). libjuice's `ioctl(FIONBIO)` becomes `SO_NONBLOCK`.
* **Resolver and descriptors.** `getaddrinfo()` is wrapped to resolve IPv4 only; the shared emulated pipes (`platforms/common/compat/fake_pipe.c`) wake libjuice's
  poll thread, and `fcntl()` leaves their fake descriptors alone.
* **Threads.** `pthread_create()` is wrapped to apply a 256 KiB stack, and libpthread is linked whole (see above).
* **Strict C.** The toolchain file defines `_DEFAULT_SOURCE`: newlib hides `u_int`, `u_long` and the other BSD types from the `-std=c99` builds of usrsctp otherwise.

**Vita3K quirks** (v0.2.1). `sceNetCtlInit()` returns `SCE_NET_CTL_ERROR_NOT_TERMINATED` (the emulator initialises it before the app; Wiistero then does not terminate it),
and `sceKernelDeleteThread()` logs `ILLEGAL_THREAD_ID` for detached threads that already ended. Both are harmless. A crash of the guest is reported with a PC; `arm-vita-eabi-addr2line -e <elf> <pc>`
resolves it, because Vita3K loads the ELF at its link address (`0x81000000`).
