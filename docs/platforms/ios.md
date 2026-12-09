# iOS, tvOS and visionOS

| | |
| --- | --- |
| Target IDs | `ios-arm64`, `ios-arm64-sim`, `ios-x64-sim` (experimental: `tvos-*`, `visionos-*`) |
| Platform module | `platforms/apple-mobile` in [wiistero-mobile](https://github.com/faqro/wiistero-mobile) |
| Toolchain | Xcode; iOS 13+ (tvOS 13+, visionOS 1+) |
| Output | a pack per slice and `Wiistero.xcframework` |
| Status | 🧪 builds with the complete WebRTC stack in CI; **not yet run on a simulator or a device** |

The API is C++, not Swift or Objective-C: include `<wiistero/wiistero.hpp>` from Objective-C++ (`.mm`) or C++ sources.

## Use Wiistero in an iOS app

1. **Xcode:** unzip `wiistero-<version>-ios.xcframework.zip` and drag `Wiistero.xcframework` into your target's *Frameworks, Libraries, and Embedded Content*
   (**Do Not Embed**: it is a static library; iOS does not allow an app to load code it did not ship). It contains the device slice (arm64) and one fat simulator slice
   (arm64 + x86_64) with the headers, so `#include <wiistero/wiistero.hpp>` works from `.mm` and `.cpp` files.
2. **A pack with plain CMake**, with the Apple toolchain:

   ```cmake
   include(cmake/WiisteroFetch.cmake)
   wiistero_use_prebuilt(TARGET ios-arm64 GIT https://github.com/faqro/wiistero-mobile TAG v0.27.0a7)
   target_link_libraries(myapp PRIVATE wiistero::wiistero)
   ```

   The packs link `libc++` like any Xcode project and list no frameworks.

## What an app has to do

* **Local network permission (iOS 14+).** WebRTC connects directly to peers, including peers on the same Wi-Fi. iOS asks the user before an app talks to local
  addresses and refuses silently when the Info.plist has no `NSLocalNetworkUsageDescription`. **A peer on the LAN that never connects is the typical symptom of a refused
  or missing permission.** Write your own text for a shipping app (`wiistero_apple_package()` adds a placeholder).
* **Threads.** Create the `Client` once and call `client.update()` from one thread, for example the main thread on a `CADisplayLink` or `NSTimer`; every callback then
  runs on that thread and can touch UIKit.
* **Identity.** Pass a path in the app's Documents or Application Support folder as `WiisteroConfig::identityPath` for a stable `userId`.
* **Background.** iOS suspends an app soon after it leaves the foreground and closes its sockets: leave the room in `applicationDidEnterBackground:` and join again
  in `applicationWillEnterForeground:`. The library does not do it for you yet.
* **Trust.** `wss://` relays are verified against a CA bundle embedded in the library ([below](#trust-store)).

## Build the library from source

You need macOS with Xcode, CMake 3.21+ and Ninja (or Make), in a checkout of [wiistero-mobile](https://github.com/faqro/wiistero-mobile):

```sh
cmake -S . -B build-ios-arm64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=toolchains/AppleMobileToolchain.cmake \
      -DWIISTERO_APPLE_TARGET=ios-arm64 -DCMAKE_BUILD_TYPE=Release
cmake --build build-ios-arm64 -j
cmake --build build-ios-arm64 --target wiistero_pack          # the pack the release publishes
```

`WIISTERO_APPLE_TARGET` is the pack target ID and selects one slice:

| Target | Runs on | SDK / architecture |
| --- | --- | --- |
| `ios-arm64` | iPhone, iPad | `iphoneos`, arm64 |
| `ios-arm64-sim` | simulator on Apple silicon | `iphonesimulator`, arm64 |
| `ios-x64-sim` | simulator on Intel | `iphonesimulator`, x86_64 |
| `tvos-arm64`, `tvos-arm64-sim`, `tvos-x64-sim` | Apple TV (experimental) | `appletvos` / `appletvsimulator` |
| `visionos-arm64`, `visionos-arm64-sim` | Apple Vision Pro (experimental, CMake 3.28+) | `xros` / `xrsimulator` |

The deployment target is 13.0 (visionOS 1.0); `-DWIISTERO_APPLE_DEPLOYMENT_TARGET=<version>` changes it. The core is fetched at the tag pinned in `core.lock`
(or `-DWIISTERO_CORE_DIR=../wiistero`).

`examples/basic-room/ios_main.mm` builds into `basic_room_ios.app`, and the test app into `wiistero_hwtest_ios.app`. Both come from the
`wiistero_apple_package()` function the module defines (an `Info.plist` with the local-network usage description, the Foundation and UIKit frameworks, ARC): use it
for your own app target too. The apps are **unsigned**. Simulator builds run after an ad-hoc signature (`codesign --force --sign - basic_room_ios.app`). A device
build needs your identity: generate an Xcode project (`-G Xcode -DWIISTERO_APPLE_CODE_SIGNING=ON -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=<team id>`) or sign the
bundle yourself.

The xcframework is assembled from the three iOS builds by `scripts/make_xcframework.sh`: one merged static library per variant (device, and one fat simulator
library for Apple silicon and Intel) with the headers.

## Testing on a simulator or device

The simulator shares the Mac's network, so on one Mac the whole run is (see [Testing a platform](../platform-development/testing.md) for the orchestrator):

```sh
# terminal 1, in the Wiistero core repository
cd tests/interop && npm install && cd ../hardware
node run-hardware.mjs --lan-ip 127.0.0.1 --quick --both-directions

# terminal 2, in wiistero-mobile
xcrun simctl boot "iPhone 16"            # any iOS 13+ simulator; skip if one is booted
xcrun simctl install booted wiistero_hwtest_ios.app
SIMCTL_CHILD_WIISTERO_HOST=127.0.0.1 xcrun simctl launch --console booted org.wiistero.hwtest
```

On a device, sign the app, install it, and tell it where the orchestrator is. The first match wins:

1. a launch argument: `--host <PC LAN address> --port 7777 [--ca-file <path>] [--update-ms <n>]`,
2. the `WIISTERO_HOST` / `WIISTERO_PORT` environment variables,
3. `hwtest.ini` in the app's Documents folder (file sharing is on, so Finder or the Files app shows it): `host=`, `port=`, optional `ca=` and `update-ms=`.

Run the orchestrator with `--lan-ip <that address>`, accept the **Local Network** prompt the first time, and keep the app in the foreground. Results appear on
screen, in the unified log (`NSLog`, tag `wiistero-hwtest`) and in `Documents/hwtest.log`.

## tvOS and visionOS

The toolchain file and the module accept them, but they are **experimental**: nothing builds them in CI and `wiistero_apple_package()` produces a UIKit app that is
untested there.

## Known gaps

* **Not run yet.** The simulator run, then a device, are the open steps.
* **No Swift API.** The library is C++; a Swift/Objective-C facade is planned ([Roadmap](../roadmap.md)).
* **Embedded CA bundle instead of the system trust policy** ([below](#trust-store)).
* **No lifecycle or network-change hooks.** The Platform SPI (v1) has no "going to the background" or "the network changed" callback; the app leaves and rejoins rooms itself.
* **Bitcode** is not produced (Xcode removed it).

---

## Implementation notes (for platform developers)

* **Sockets are the desktop module's.** iOS, tvOS and visionOS are Darwin with BSD sockets, so `platforms/apple-mobile/platform.cmake` compiles the core's
  `platforms/hosted/net_posix.cpp` (`poll()` for the connect timeout, `SO_NOSIGPIPE`); the module adds the trust store, entropy (`arc4random_buf`) and the SPI table.

### Trust store

`trust_apple_mobile.cpp`: iOS gives apps no way to list the system's root certificates (`SecTrustCopyAnchorCertificates` is macOS only), so the module **embeds a CA
bundle** at build time. `WIISTERO_APPLE_CA_BUNDLE` is:

* `AUTO` (the default): curl.se's copy of Mozilla's root list, downloaded when the build is configured, with its SHA-256 recorded in the pack's `NOTICE.txt`. Pin it with
  `WIISTERO_APPLE_CA_BUNDLE_SHA256`.
* a path to a PEM file, or
* `NONE`: the app then sets `WiisteroConfig::tls.caBundlePem` itself, for example a bundle it downloads and keeps current.

The one limitation versus a system trust store is that a root that Apple adds or revokes between your release and a user's launch is not seen. The better design is
verifying through Security.framework (`SecTrustEvaluateWithError`), which also applies the system's trust policies and revocation; that needs a certificate-verification
hook in the Platform SPI and is planned once the hook exists ([Roadmap](../roadmap.md)).
