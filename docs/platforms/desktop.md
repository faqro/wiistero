# Desktop: Windows, Linux and macOS

One platform module, `hosted`, serves every desktop-class operating system and any CPU architecture. It lives in this repository under
[`platforms/hosted/`](../../platforms/hosted) and is the default when you build the core.

| Target ID | Notes |
| --- | --- |
| `windows-x64` | Winsock, the user's `ROOT` certificate store (CryptoAPI) |
| `linux-x64-gnu` | BSD sockets, the distribution's CA bundle |
| `macos-arm64`, `macos-x64`, `macos-universal` | deployment target 11.0; the universal pack is one fat build, not two merged packs |

More desktop targets (Windows ARM64 and x86, Linux arm64, armv7 and musl) need no new code, only a build in the release matrix.

## Use a pack

```cmake
include(cmake/WiisteroFetch.cmake)
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a7)     # or linux-x64-gnu, macos-arm64, macos-x64, macos-universal
target_link_libraries(mygame PRIVATE wiistero::wiistero)
```

Nothing else is needed: the pack's link line carries the system libraries (`ws2_32 crypt32 bcrypt` on Windows; the `CoreFoundation` and
`Security` frameworks on macOS).

## Build from source

```sh
cmake --preset hosted-release
cmake --build --preset hosted-release -j
```

See [Building from source](../getting-started/building-from-source.md).

## macOS

The deployment target is 11.0 (the first release with Apple silicon). The deployment target and the architectures must be given when the
build directory is first configured, because CMake reads them before it detects the compiler:

```sh
cmake --preset macos-arm64        # or macos-x64, macos-universal (arm64 + x86_64 in one fat library)
cmake --build --preset macos-arm64 -j
# without presets:
cmake -S . -B build -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
```

Certificates a user or administrator added to the keychain are not part of the system anchors Wiistero uses. If a network needs one,
pass your own bundle with `WiisteroConfig::tls.caBundlePem`.

macOS is implemented and built in CI, but its binaries have not been run on real hardware during development (hence 🧪).

## Platform notes

* **Trust store.** Windows reads the current user's `ROOT` store through CryptoAPI. macOS reads the system anchor certificates through the
  Security framework (`/etc/ssl/cert.pem` as the fallback). Linux looks for the distribution's bundle
  (`/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`, ...).
* **Entropy.** mbedTLS uses the operating system's source; no setup is needed.
* **Firewalls.** WebRTC needs outbound UDP. A strict corporate firewall may block it; configure a TURN server
  ([Troubleshooting](../guides/troubleshooting.md)).
* **Identity.** Use a path in the user's data directory for `identityPath`.

## Implementation (for platform developers)

`platforms/hosted/` is split by what differs, which makes it a good reference for a new POSIX-like platform:

| File | Used on | Does |
| --- | --- | --- |
| `net_win32.cpp` | Windows and UWP | Winsock: `WSAStartup` reference counting, non-blocking connect with a timeout |
| `net_posix.cpp` | Linux, macOS, other POSIX; also reused by Android and the Apple mobile module | BSD sockets, `poll()` for the connect timeout, no `SIGPIPE` (`MSG_NOSIGNAL` on Linux, `SO_NOSIGPIPE` on macOS) |
| `trust_win32.cpp`, `trust_macos.cpp`, `trust_posix.cpp` | per OS | the trust stores above |
| `platform_hosted.cpp` | all | sleep, entropy, the SPI table |

See [Writing a platform module](../platform-development/README.md).
