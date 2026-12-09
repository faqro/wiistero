# The Platform SPI

[`include/wiistero/spi/platform.h`](../../include/wiistero/spi/platform.h) is the whole contract between Wiistero's core and a platform: sockets, a sleep, an
optional entropy source and an optional trust store. The core knows nothing else about the platform, and a platform module knows nothing about rooms, peers or
Trystero. It is plain C, so a module can be written in any language that exports C functions.

**SPI version:** `WSP_SPI_VERSION` is `1`. It increases only for incompatible changes and is independent of the library's release version. Every pack records it as
`spi_version` in its manifest, and release notes state it.

## The table

```c
typedef struct wsp_platform {
    uint32_t struct_size, spi_version, caps;          /* sizeof(wsp_platform), WSP_SPI_VERSION, reserved (0) */
    const char* name;                                 /* short lower-case name for diagnostics */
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

## The functions

| Function | Contract |
| --- | --- |
| `net_init` / `net_shutdown` | Bring the OS network stack up and down. The core reference-counts them (one call per client), but make `net_init` **idempotent** anyway. It must not block on the network. Return non-zero on success |
| `tcp_connect` | Resolve `host` and connect with the given timeout. **Blocking**: the core calls it from a helper thread. On success store the socket in `*sock`, **leave it in non-blocking mode** and return non-zero. On failure write a message to `error` and return 0 |
| `sock_send` / `sock_recv` | Non-blocking I/O. Return the number of bytes transferred (`>= 0`), `WSP_WOULD_BLOCK` if nothing can move now, or `WSP_SOCK_ERROR`. `sock_recv` returning `0` means the peer closed the connection |
| `sock_close` | Close the socket |
| `entropy` | Optional (may be `NULL`). Fill `buf` with platform entropy where mbedTLS has no OS source; return the number of bytes written (possibly 0). It seeds the CSPRNG behind every key, nonce and ICE credential |
| `sleep_ms` | Sleep the calling thread |
| `ca_bundle_pem` | Optional (may be `NULL`). The platform's root certificates as a NUL-terminated PEM string that stays valid for the life of the process, or `NULL`/`""` when there is no trust store (the game then supplies `TlsConfig::caBundlePem`) |
| `wsp_core_random` | *Provided by the core* to modules and shims: Wiistero's CSPRNG, the same one TLS and DTLS use. Thread-safe. Use it for the random source libjuice and usrsctp need on platforms without one |

## Versioning and compatibility

* The core validates `struct_size` and `spi_version` (in `src/platform/platform.cpp`). Fields beyond a module's `struct_size` are treated as absent, so an old module keeps working
  with a newer core within the same SPI version.
* `caps` is reserved: set it to 0. No capability bits are defined in version 1.

## Providing the table

Two ways, and both work:

* **Link time (the normal way).** The module is compiled into `libwiistero` and defines `wsp_platform_default()`, returning a table with static lifetime. Exactly one
  module may be linked.
* **Run time.** The host calls `wsp_platform_register(&table)` before the first `Client::initialize()`. It overrides the linked platform: use it when an engine owns
  the network stack, or for a test double. The table and what it points to must outlive every client. `NULL` restores the linked platform; the call returns non-zero if
  `struct_size` or `spi_version` is unacceptable.

## C++ helper

[`include/wiistero/spi/platform_cxx.hpp`](../../include/wiistero/spi/platform_cxx.hpp) makes a C++ module short. Implement these functions in `namespace wiistero_spi` and put
`WIISTERO_SPI_DEFINE_PLATFORM("name")` in the same translation unit:

```cpp
#include "wiistero/spi/platform_cxx.hpp"

namespace wiistero_spi {
bool networkInit();
void networkShutdown();
bool connectTcp(const std::string& host, uint16_t port, uint32_t timeoutMs, intptr_t& sock, std::string& error);
int  sockSend(intptr_t sock, const uint8_t* data, size_t len);      // >= 0, kWouldBlock or kSockError
int  sockRecv(intptr_t sock, uint8_t* buf, size_t cap);             // 0 = peer closed
void sockClose(intptr_t sock);
size_t gatherEntropy(uint8_t* out, size_t len);                     // 0 = none: mbedTLS uses its OS source
void sleepMs(uint32_t ms);
std::string systemCaBundlePem();                                    // empty if the platform has no trust store
}
WIISTERO_SPI_DEFINE_PLATFORM("myplatform")
```

[`platforms/null/platform_null.cpp`](../../platforms/null/platform_null.cpp) is the smallest complete module, and
[`platforms/hosted/platform_hosted.cpp`](../../platforms/hosted/platform_hosted.cpp) a real one.

## Helpers for hard platforms

[`include/wiistero/spi/detached_thread.hpp`](../../include/wiistero/spi/detached_thread.hpp) is a join-on-detach thread helper for C libraries whose toolchains
cannot reclaim a detached thread (the Wii's libogc releases a thread's stack only in `pthread_join`). Enable it with the `WIISTERO_DETACH_BY_JOIN` definition.

## What is not in the SPI

The WebRTC stack (libdatachannel, libjuice, usrsctp) does **not** go through the SPI: it uses POSIX sockets, threads and `poll()` directly. A platform that lacks parts of
POSIX provides them with shims in the module ([the console ports](../platforms/wii.md#implementation-notes-for-platform-developers) show how). Likewise the SPI has no
callbacks for lifecycle or network changes, no certificate-verification hook and no secure storage yet; these are planned for a later SPI version ([Roadmap](../roadmap.md)).
Until then, platforms handle them in the application (for example leaving rooms when an app is suspended).
