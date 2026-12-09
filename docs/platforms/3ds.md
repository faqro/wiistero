# Nintendo 3DS

| | |
| --- | --- |
| Target ID | `3ds-armv6k` |
| Platform module | `platforms/3ds` in [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) |
| Toolchain | devkitARM 16.x, libctru (devkitPro package group `3ds-dev`) |
| Output | a `.3dsx` for the Homebrew Launcher, and the `3ds-armv6k` pack (which includes `wiistero.mk`) |
| Status | ✅ verified on a real 3DS (release `v0.27.0a5`) and in the Azahar emulator |

The 3DS build includes the complete WebRTC stack (libdatachannel, libjuice, usrsctp, mbedTLS on libctru) and `wss://` with certificate verification.

## Use Wiistero in a 3DS game

You need devkitPro with `3ds-dev`, CMake 3.21+ (for CMake projects) and `DEVKITPRO` set.

### With CMake

```cmake
# configure with: -DCMAKE_TOOLCHAIN_FILE=<wiistero-homebrew>/toolchains/3DSToolchain.cmake   (or devkitPro's own 3DS toolchain)
include(cmake/WiisteroFetch.cmake)                      # from the core repository at the tag you use
wiistero_use_prebuilt(TARGET 3ds-armv6k TAG v0.27.0a7)  # downloaded from wiistero-homebrew

add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE wiistero::wiistero)   # ctru and m are part of the pack's link line

find_program(3DSXTOOL 3dsxtool HINTS $ENV{DEVKITPRO}/tools/bin)
add_custom_command(TARGET mygame POST_BUILD COMMAND ${3DSXTOOL} $<TARGET_FILE:mygame> ${CMAKE_CURRENT_BINARY_DIR}/mygame.3dsx)
```

Copy the `.3dsx` to `sdmc:/3ds/` and start it from the Homebrew Launcher. The game code is the same as on any other platform; call
`client.update()` once per frame.

The toolchain file has to be known before the first `project()` call, so pass it on the command line. A pack only contains static libraries,
so it brings no toolchain.

### Plain devkitARM Makefile

A game that uses devkitPro's usual `Makefile` template does not need CMake, even for Wiistero. Unpack `wiistero-<version>-3ds-armv6k.tar.xz`;
`wiistero.mk` sits next to its `include/` and `lib/`:

```make
include path/to/wiistero-pack/wiistero.mk
CXXFLAGS += $(WIISTERO_CXXFLAGS)
LDFLAGS  += $(WIISTERO_LDFLAGS)     # -L for the libraries and the --wrap options
LIBS     := $(WIISTERO_LIBS) $(LIBS)
```

`WIISTERO_LIBS` lists the libraries in a link order that works (inside `--start-group`/`--end-group`), followed by `-lctru -lm`.
`WIISTERO_LDFLAGS` carries the `--wrap` options (`__syscall_thread_create`, `poll`, `read`, `write`, `close`, `fcntl`, `getaddrinfo`).
**Forgetting them is not a link error**: the unwrapped functions still resolve, and the libraries then run on libctru's own versions, which breaks
libjuice's poll thread and the 256 KiB thread stacks at run time.

## What your game must do

* **Call `client.update()` once per frame**, and keep the main loop sleeping in `gspWaitForVBlank()`: Wiistero's threads share the creating thread's
  priority on core 0.
* **Provide a CA bundle** for `wss://`: there is no PEM trust store for homebrew. Ship Mozilla's `cacert.pem` on the SD card (for example
  `sdmc:/mygame/cacert.pem`) and pass its contents in `config.tls.caBundlePem`.
* **Persist the identity:** `config.identityPath = "sdmc:/mygame/identity.key";`.
* **Check Wi-Fi yourself if you want a nicer message.** `socInit()` succeeds without a connection and `connectTcp` then fails with a normal error;
  use `acInit()` / `acWaitInternetConnection()`.
* **Initialize from a loading screen.** `Client::initialize()` runs on the calling thread: 51 ms with an existing `identity.key` and 137 ms when the
  key has to be generated, measured on the PC running Azahar. Expect more on an ARM11.
* **Keep `limits` low** ([Memory](#memory)).
* IPv4 only, like the console's network stack.

## Memory

An Old 3DS application has little RAM (about 64 MB, shared between the heap and linear memory) and a game normally uses most of it. Wiistero adds:

* the SOC buffer (1 MiB, tunable),
* 256 KiB per thread (libdatachannel starts several, plus libjuice's poll thread),
* mbedTLS buffers and the CA bundle copies held by relay connections.

Keep `config.limits` (`maxPeers`, `maxMessageBytes`, `maxReceiveBytes`) low and check your heap/linear-heap split (`__ctru_heap_size`).
Measured in Azahar (not on a console), whole app including the game: about 2 MiB in use right after `initialize()` with a 200 KB / 118-certificate
Mozilla CA bundle, about 2 MB more for one joined room with one connected peer, about 0.7 MB for a second `Client`.

## CPU and clock

* **CPU.** The ARM11 cores are slow: a password room's PBKDF2 (600 000 iterations, Trystero's protocol constant) takes a long time (about 57 s per
  scenario in Azahar, which runs at host speed, so expect far worse on an Old 3DS). Key derivation runs off the game thread; avoid password rooms for
  casual play.
* **Clock.** Like the Wii, the 3DS keeps the user's local time, not UTC. Wiistero corrects its clock from the HTTP `Date` header of the relay
  connection (`ClockConfig::syncFromRelays`, on by default); `wiistero::unixTime()` returns the corrected time.
* **Entropy.** The platform seeds the CSPRNG from the PS service hardware RNG (`PS_GenerateRandomBytes`), falling back to CPU jitter if the
  service is unavailable. Calling `addEntropy()` with input timing costs nothing.

## Tuning

Set these CMake cache variables when configuring a 3DS build (the platform repository or a source build of the library):

| Variable | Default | |
| --- | --- | --- |
| `WIISTERO_3DS_THREAD_STACK_SIZE` | `262144` | stack of every `std::thread`, including libdatachannel's |
| `WIISTERO_3DS_THREAD_PRIORITY_OFFSET` | `0` | added to the creating thread's priority (lower value = higher priority), clamped to `0x18..0x3F` |
| `WIISTERO_3DS_THREAD_CORE` | `0` | libctru core id; `1` is the system core (Old 3DS needs `APT_SetAppCpuTimeLimit()`), `2` and `3` exist on the New 3DS only |
| `WIISTERO_3DS_SOC_BUFFER_SIZE` | `0x100000` | the `soc:U` buffer, a multiple of `0x1000`. Raise it when many peers are connected |

If your game already called `socInit()`, Wiistero uses that session and leaves it running at shutdown.

## Build the library from source

```sh
export DEVKITPRO=/opt/devkitpro
cmake -S . -B build-3ds -DCMAKE_TOOLCHAIN_FILE=toolchains/3DSToolchain.cmake     # in a checkout of wiistero-homebrew
cmake --build build-3ds -j
cmake --build build-3ds --target wiistero_pack
```

The core is fetched at the tag pinned in `core.lock` (or `-DWIISTERO_CORE_DIR=../wiistero`). `examples/basic-room/3ds_main.cpp` builds into
`build-3ds/examples/basic_room_3ds.3dsx`. A source build also writes a `wiistero.mk` (target `wiistero_makefile`, part of `all`) with the ten static
libraries under `build-3ds/wiistero-core/wiistero-3ds/`, usable with the Makefile instructions above. On Windows with MSYS2 add
`-DCMAKE_DEPENDS_USE_COMPILER=OFF`. devkitPro's own `3DS.cmake` toolchain should also work (the module is selected from `NINTENDO_3DS`), but that has
not been tried.

## Testing on a 3DS

[Testing a platform](../platform-development/testing.md) describes the test kit. The test app is `wiistero_hwtest_3ds.3dsx`: copy it to `sdmc:/3ds/`,
create `sdmc:/3ds/wiistero/hwtest.ini` with `host=` and `port=` (and `cacert.pem` next to it for `--public`), start the PC orchestrator, and
launch the app. In the **Azahar** emulator run `azahar.exe wiistero_hwtest_3ds.3dsx` with `host=127.0.0.1`; its `sdmc:` is the `sdmc/` folder of Azahar's
user directory. START exits.

## Known gaps

Verified in Azahar and on a real 3DS (release gate), **not** verified beyond that:

* Real `soc:U` behaviour under load: UDP receive buffer limits, `poll` edge cases, non-blocking `connect` against a real access point, Wi-Fi power saving, DHCP/NAT variety.
* Thread scheduling on core 0 with a real game loop, and memory pressure on an Old 3DS.
* The real entropy service's availability in every homebrew environment (Homebrew Launcher, CIA).
* TURN, STUN across two NATs, mDNS candidate resolution and IPv6 (ignored).

---

## Implementation notes (for platform developers)

What the module does (`platforms/3ds/`):

| Platform function | 3DS implementation |
| --- | --- |
| `networkInit` / `networkShutdown` | `socInit()` with a 1 MiB page-aligned buffer (reference counted); reuses the game's own session if there is one |
| `connectTcp` | `getaddrinfo` (IPv4), non-blocking `connect` + `poll` so that the connect timeout is honoured, `SO_ERROR` check |
| `sockSend` / `sockRecv` / `sockClose` | `send` / `recv` / `close` on the non-blocking socket; `EAGAIN`, `EWOULDBLOCK` and `EINPROGRESS` map to `kWouldBlock` |
| `gatherEntropy` | the PS service hardware RNG; CPU-timing jitter and the tick counter only if unavailable |
| `sleepMs` | `svcSleepThread` |
| `systemCaBundlePem` | empty: there is no PEM trust store for homebrew |
| `mbedtls_ms_time` | `svcGetSystemTick()` |

POSIX gaps filled (`platforms/3ds/compat/` and `platforms/common/compat/`):

* `ctru_threads.c`: newlib's `pthread_create` (and so `std::thread`) goes through `__syscall_thread_create`, which libctru implements with a **32 KiB**
  stack at the lowest priority. That is too small for libdatachannel's threads, so the call is wrapped (`--wrap=__syscall_thread_create`): worker threads
  get **256 KiB**, the priority of the creating thread, and run on core 0.
* `ctru_compat.c`: `getifaddrs()` (the single Wi-Fi interface, from `SOCU_GetIPInfo`), the `in6addr_*` constants, an IPv4-only `getaddrinfo()` wrapper
  (libjuice asks for `AF_UNSPEC`, so it tried IPv6 sockets and failed with `ENODEV` / `EAFNOSUPPORT`), and an `fcntl()` wrapper so that `O_NONBLOCK` on the
  emulated pipe is harmless.
* `common/compat/fake_pipe.c` (shared with the Wii and Wii U): an in-process `pipe()` plus `poll`/`read`/`write`/`close` wrappers, because libctru has
  no `pipe()` and its `poll()` only knows sockets. libctru's `poll()` fails the **whole call** with `EBADF` or `ENODEV` when one descriptor was just
  closed by another thread, which killed libjuice's poll thread (libjuice polls every connection from one thread and closes agents from others); the
  wrapper reports such descriptors as `POLLNVAL`, as POSIX does.
* `compat/include/netinet/in.h` and `net/if.h`: libctru has no IPv6, but libjuice, usrsctp and libdatachannel name `struct sockaddr_in6`, `in6_addr`,
  `IPPROTO_IPV6`, and so on. The wrapper adds the types; IPv6 sockets are never created (usrsctp is built with `sctp_inet6=OFF`).
* `compat/ctru_extras.h` (force-included into usrsctp and libdatachannel): `SOCK_SEQPACKET`, `MSG_EOR`, `MSG_TRUNC`, the `cmsg` macros, `htons()` and friends.
* `cmake/patches/libdatachannel_portable.cmake` (core) and `platforms/common/patches/libjuice_random.cmake`: a `uint32_t`/`unsigned int` mismatch in
  libdatachannel's `rtp.cpp` (`uint32_t` is `unsigned long` on devkitARM) and a CSPRNG for libjuice's ICE credentials.
* The dependencies are built **without** `-fPIC`: libdatachannel forces it on, which gives its `thread_local` variables the dynamic TLS model
  (`__tls_get_addr`), and libctru only implements the static one.
* mbedTLS (`platforms/3ds/mbedtls_config.h`, on top of the console config shared with the Wii): no OS entropy, no POSIX clock, PSA random from
  Wiistero's CSPRNG, 8 KiB TLS records.
