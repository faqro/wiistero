# Android

| | |
| --- | --- |
| Target IDs | `android-arm64-v8a`, `android-armeabi-v7a`, `android-x86_64`, `android-x86` |
| Platform module | `platforms/android` in [wiistero-mobile](https://github.com/faqro/wiistero-mobile) |
| Toolchain | Android NDK r27 (LTS), API level 24 (Android 7.0) or newer, `c++_static` |
| Output | a pack per ABI and a Prefab `.aar` with all four |
| Status | 🧪 passes the interoperability scenarios in an API 34 x86_64 emulator; **no physical device yet** |

The Android build includes the complete WebRTC stack. `wss://` is verified against Android's own CA directory, so no bundle is shipped. Wiistero is a
C++ library: an app reaches it through the NDK (your own JNI code, a native-activity game, or an engine such as Unity IL2CPP, Unreal or Godot).
There is **no Kotlin/Java API** yet.

## Use Wiistero in an Android app

### Gradle + Prefab (recommended for Android Studio)

Add the `.aar` from the release (`wiistero-<version>-android.aar`), enable Prefab and link the imported target. The AAR carries the four ABIs as one
Prefab package (the static libraries of each ABI merged into one `libwiistero.a`).

```kotlin
// app/build.gradle.kts
android {
    ndkVersion = "27.2.12479018"                       // the NDK the library was built with
    defaultConfig { minSdk = 24; externalNativeBuild { cmake { arguments += "-DANDROID_STL=c++_static" } } }
    buildFeatures { prefab = true }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt") } }
}
dependencies { implementation(files("libs/wiistero-0.27.0a7-android.aar")) }   // or a flatDir repository
```

```cmake
# app/src/main/cpp/CMakeLists.txt
find_package(wiistero REQUIRED CONFIG)
target_link_libraries(mylib PRIVATE wiistero::wiistero)
```

(Verified with Gradle 8.9 and Android Gradle Plugin 8.5.2 for `arm64-v8a`.)

### A pack with plain CMake

```cmake
include(cmake/WiisteroFetch.cmake)
wiistero_use_prebuilt(TARGET android-arm64-v8a GIT https://github.com/faqro/wiistero-mobile TAG v0.27.0a7)
target_link_libraries(mylib PRIVATE wiistero::wiistero)
```

Configure once per ABI (`-DANDROID_ABI=...`), as Gradle's `externalNativeBuild` does. **The NDK's toolchain only looks for packages under its
sysroot**, so a `CMAKE_PREFIX_PATH` alone is not enough: add `-DCMAKE_FIND_ROOT_PATH=<unpacked pack>` as well (the fetch helper does this itself in
releases after `v0.27.0a7`, by passing `NO_CMAKE_FIND_ROOT_PATH` to `find_package`).

The library is static and uses the NDK's `c++_static` runtime, so your native code must use `c++_static` as well (with `c++_shared` the two runtimes
would have separate state). Keep the whole app on one runtime.

## What an app has to do

* **Permissions.** `android.permission.INTERNET` (signaling over `wss://` or `ws://`, STUN and WebRTC UDP). `ACCESS_NETWORK_STATE` is not needed by Wiistero but is what
  you would use to react to network changes.
* **Cleartext.** Wiistero opens its own sockets, so Android's *network security configuration* (which only governs Java HTTP stacks) does not apply;
  `ws://` works wherever the network lets it through.
* **Threads.** Create the `Client` once and call `client.update()` from one thread, for example the game loop or a `Handler`; every callback then runs on
  that thread. Do not call `update()` from the UI thread if your callbacks do heavy work.
* **Identity.** Pass a path under `Context.getFilesDir()` as `WiisteroConfig::identityPath` for a stable `userId` across launches.
* **Background.** Android freezes and kills background apps and Doze cuts the network: leave the room in `onStop()` and join again in `onStart()`. The library
  does not do it for you yet.
* **Trust.** The system CA directory is used automatically. Certificates a user installed are not trusted (the default for apps that target API 24+); pass such a
  bundle in `WiisteroConfig::tls.caBundlePem`.

## Build the library from source

You need CMake 3.21+, Ninja and the NDK (`sdkmanager "ndk;27.2.12479018"`), in a checkout of [wiistero-mobile](https://github.com/faqro/wiistero-mobile):

```sh
export ANDROID_NDK_HOME=$ANDROID_HOME/ndk/27.2.12479018       # or -DANDROID_NDK=<dir>
cmake -S . -B build-android-arm64-v8a -G Ninja -DCMAKE_TOOLCHAIN_FILE=toolchains/AndroidToolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DCMAKE_BUILD_TYPE=Release
cmake --build build-android-arm64-v8a -j
cmake --build build-android-arm64-v8a --target wiistero_pack          # the pack the release publishes
```

`toolchains/AndroidToolchain.cmake` finds the NDK (`ANDROID_NDK`, `ANDROID_NDK_HOME`, `ANDROID_NDK_ROOT`, or the newest under `$ANDROID_HOME/ndk`), then includes
the NDK's own `android.toolchain.cmake` with these defaults:

* `ANDROID_PLATFORM=android-24`, `ANDROID_STL=c++_static`;
* 16 KiB page alignment (`ANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES`, which Google Play requires of apps that target Android 15+);
* **no debug information** (`-g0`: the NDK's default `-g` makes the libraries ten times larger; `-DWIISTERO_ANDROID_DEBUG_INFO=ON` keeps it).

Using the NDK toolchain directly (`-DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake -DANDROID_ABI=... -DANDROID_PLATFORM=android-24`) works as well.
The core is fetched at the tag pinned in `core.lock` (or `-DWIISTERO_CORE_DIR=../wiistero`). The example builds into `build-android-*/examples/basic_room_android` and the test
agent into `build-android-*/tests/hardware/wiistero_hwtest_android`. On a Windows host use a native CMake (the `pip install cmake` one works), not the MSYS2 build that ships with devkitPro, and quote `-D...=...cmake`
arguments in PowerShell.

## Testing on a device or emulator

The test agent is a plain native executable, no APK. See [Testing a platform](../platform-development/testing.md) for the orchestrator:

```sh
adb push wiistero_hwtest_android /data/local/tmp/
adb shell chmod +x /data/local/tmp/wiistero_hwtest_android
adb shell /data/local/tmp/wiistero_hwtest_android --host <PC LAN address> --port 7777
```

* Start the orchestrator with `--lan-ip <PC LAN address>` (the same address). An emulator's `127.0.0.1` is the emulator itself, but it reaches the PC's LAN address through its NAT.
* No CA file is needed (`--public` uses Android's trust store); `--ca-file <pem>` overrides it.
* Output goes to the terminal and to logcat (`adb logcat -s wiistero-hwtest`).
* An x86_64 emulator needs the `android-x86_64` build; a phone needs `android-arm64-v8a` (or `armeabi-v7a` on a 32-bit device).
* `scripts/android_interop.sh <core checkout> <dir with the binary> --quick --both-directions --public` in wiistero-mobile does all of this against whatever `adb` sees.

## Known gaps

* **No physical device run.** The hardware release gate is open for Android.
* **No Kotlin/Java facade.** Planned: a thin JNI wrapper and Kotlin API in the AAR. Until then, use the C++ API from native code.
* **No network-change or lifecycle hooks.** The Platform SPI (v1) has no "the network changed" or "going to the background" callback; the app rejoins rooms itself after a
  connectivity change ([Roadmap](../roadmap.md)).
* **IPv6.** Wiistero connects to relays over whatever `getaddrinfo` returns; WebRTC candidates on IPv6-only networks (NAT64/DNS64 on some carriers) are untested.
* **Power.** The worker thread and the WebRTC stack are idle-friendly but not tuned for battery life; measure before shipping a battery-sensitive app.

---

## Implementation notes (for platform developers)

* **Sockets are the desktop module's.** Android is Linux with bionic, so `platforms/android/platform.cmake` compiles the core's `platforms/hosted/net_posix.cpp`
  (BSD sockets, `poll()` for the connect timeout, `MSG_NOSIGNAL`) instead of copying it; the module adds only the trust store and the SPI table.
* **API level 24.** libjuice enumerates interfaces with `getifaddrs()`, which bionic provides from API 24; the module refuses to configure for an earlier level.
* **Trust store (`trust_android.cpp`).** The system roots are a directory of PEM files: `/apex/com.android.conscrypt/cacerts` (Android 14+, updated through Google Play
  system updates), else `/system/etc/security/cacerts`. The module reads the files, keeps the `BEGIN`/`END CERTIFICATE` blocks (some files carry a text dump) and hands
  one PEM string to the core.
* **Entropy.** mbedTLS reads `/dev/urandom`, the kernel CSPRNG; the module adds no entropy source of its own.
* **16 KiB pages.** The toolchain wrapper enables NDK r27's flexible page size support, so executables and libraries built from the repository load on 16 KiB-page devices.
* **Packaging.** `scripts/make_aar.py` merges each ABI's static libraries into one `libwiistero.a` and writes the Prefab layout.
