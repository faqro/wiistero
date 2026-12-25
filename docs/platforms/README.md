# Platforms

Wiistero's core is platform independent. Everything that touches the operating system (sockets, entropy, the trust store, sleeping) is
supplied by a **platform module**, so the same game code and the same wire protocol run everywhere, and a console, a PC, a phone and a
browser running Trystero can share a room.

## Support matrix

| Platform | Target IDs | Module | Source repository | Status |
| --- | --- | --- | --- | --- |
| [Windows](desktop.md) | `windows-x64` | `hosted` | [wiistero](https://github.com/faqro/wiistero) | ✅ |
| [Linux](desktop.md) | `linux-x64-gnu` | `hosted` | wiistero | ✅ |
| [macOS](desktop.md#macos) | `macos-arm64`, `macos-x64`, `macos-universal` | `hosted` | wiistero | 🧪 |
| [Windows UWP](uwp.md) | `windows-uwp-x64`, `windows-uwp-arm64` | `uwp` | wiistero | 🧪 |
| [Nintendo Wii](wii.md) | `wii-ppc` | `wii` | [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) | ✅ |
| [Nintendo 3DS](3ds.md) | `3ds-armv6k` | `3ds` | wiistero-homebrew | ✅ |
| [Nintendo Wii U](wiiu.md) | `wiiu-ppc` | `wiiu` | wiistero-homebrew | 🧪 |
| [PlayStation Vita](vita.md) | `vita-armv7` | `vita` | wiistero-homebrew | 🧪 |
| [Nintendo DS / DS Lite](nds.md) | none | `nds` | wiistero-homebrew | ⚗️ |
| [Android](android.md) | `android-arm64-v8a`, `android-armeabi-v7a`, `android-x86_64`, `android-x86` | `android` | [wiistero-mobile](https://github.com/faqro/wiistero-mobile) | 🧪 |
| [iOS](ios.md) | `ios-arm64`, `ios-arm64-sim`, `ios-x64-sim` | `apple-mobile` | wiistero-mobile | 🧪 |
| [tvOS, visionOS](ios.md#tvos-and-visionos) | `tvos-*`, `visionos-*` | `apple-mobile` | wiistero-mobile | ❌ |
| PS3, PSP | | planned | wiistero-homebrew | 🚧 |
| WebAssembly | | planned | a separate repository | 🚧 |
| Switch, PlayStation 4/5, Xbox | | none; can be private | | 🔭 |

✅ verified on real hardware or in the platform's CI · 🧪 builds; verified in an emulator or desktop CI but **not yet on real hardware** ·
❌ written but not built or run yet · 🚧 coming soon · 🔭 potential future support · ⚗️ experimental: builds locally, but is not built or tested by CI.

What "verified" means: the platform's build runs the same interoperability scenarios as the desktop against unmodified Trystero 0.27.0
(discovery, handshake, text/JSON/binary echo, 300 KB and 200 KB chunked transfers, request/response, ping, disconnect detection, password
rooms, public `wss://` relays) and, for hardware, the [release gate](../platform-development/testing.md#rung-4-the-release-gate).

| Platform | Verified how |
| --- | --- |
| Windows, Linux | the full unit, interop and robustness suites on both |
| macOS | built and unit-tested in CI; binaries not run on real hardware during development |
| Windows UWP | built and linked with MSVC; cannot run unpackaged, so not run |
| Wii | interop scenarios in the Dolphin emulator **and the real-hardware gate** (release `v0.27.0a5`) |
| 3DS | interop scenarios in the Azahar emulator **and the real-hardware gate** (release `v0.27.0a5`) |
| Wii U | interop scenarios in the Cemu emulator; the hardware gate is open |
| PS Vita | interop scenarios in the Vita3K emulator, including password rooms and public `wss://` relays; the hardware gate is open |
| Nintendo DS | builds with the full WebRTC stack; DS ↔ Windows Arena demo verified in melonDS 1.1 (Direct Mode) over public Nostr relays; not yet verified on real DS hardware, and not built by CI |
| Android | interop scenarios in an API 34 emulator, including public `wss://` relays against the system trust store; no physical device yet |
| iOS | builds in CI; not yet run on a simulator or a device |

## How a platform is delivered

Each target is published as a **pack**: the core, the platform module and their dependencies, built together with the target's toolchain.
You pick the pack for your target ID and link `wiistero::wiistero`; you do not compile Wiistero. See [Installation](../getting-started/installation.md)
and [Packs](../reference/packs.md).

The console and mobile platforms are built and released by their own repositories, at the same version tag as the core release they were built
against: [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) (Wii, 3DS, Wii U, PS Vita) and
[wiistero-mobile](https://github.com/faqro/wiistero-mobile) (Android, iOS). Those repositories hold only code, build files and a short README; this
documentation is the manual for all of them.

```cmake
wiistero_use_prebuilt(TARGET windows-x64 TAG v0.27.0a7)                                               # core repository
wiistero_use_prebuilt(TARGET wii-ppc TAG v0.27.0a7)                                                   # wiistero-homebrew
wiistero_use_prebuilt(TARGET wiiu-ppc GIT https://github.com/faqro/wiistero-homebrew TAG v0.27.0a7)
wiistero_use_prebuilt(TARGET vita-armv7 TAG v0.27.0a7)                                                # wiistero-homebrew
wiistero_use_prebuilt(TARGET android-arm64-v8a GIT https://github.com/faqro/wiistero-mobile TAG v0.27.0a7)
```

## What differs between platforms (and what does not)

The API, the protocol and the `update()` model are identical everywhere. What changes is the environment around them:

| Concern | Desktop | Consoles | Phones |
| --- | --- | --- | --- |
| Trust store for `wss://` | the system's | **none**: supply a CA bundle (`tls.caBundlePem`) | Android: the system's. iOS: an embedded bundle |
| Wall clock | UTC | often **local time** without a time zone: corrected automatically from relays | UTC |
| Entropy | OS | Wii and Wii U: weak; call `addEntropy()`. 3DS and Vita: hardware RNG | OS |
| Where to save the identity | any path | the SD card (`sd:/`, `sdmc:/`, `fs:/vol/external01/`, `ux0:/`) | the app's private files folder |
| Memory | plentiful | tight: set `limits` ([Tuning](../guides/tuning.md)) | moderate |
| IP versions | IPv4 and IPv6 | **IPv4 only** | system |
| App lifecycle | simple | simple | the OS suspends the app and closes sockets: leave the room in the background and rejoin |
| Toolchain | any CMake compiler | devkitPro | NDK, Xcode |

## Choosing a target ID

The ID is `<os>-<arch>[-<abi>]` and is fixed once published; see [the full list](../reference/packs.md#target-ids). Build your game once per
target (once per Android ABI, once per Apple slice).

## Other platforms

Any platform can be added without changing the core, in any repository, public or private: [Platform development](../platform-development/README.md).
