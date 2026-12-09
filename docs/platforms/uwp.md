# Windows UWP

The Universal Windows Platform runs apps in an AppContainer with a smaller Win32 surface (`WINAPI_FAMILY_APP`) and no way to start an
unpackaged executable. The `uwp` module ([`platforms/uwp/`](../../platforms/uwp)) is the same Winsock networking as the desktop module
(`net_win32.cpp` is shared, not copied) with a UWP-safe trust store (`trust_uwp.cpp`). It produces **static libraries for the AppContainer** that a
UWP app (C++/WinRT, C++/CX, Unity IL2CPP, an engine's UWP export) links.

| Target ID | Notes |
| --- | --- |
| `windows-uwp-x64` | |
| `windows-uwp-arm64` | cross-built from an x64 host; best effort |

Status: 🧪. The packs build in CI and link into an AppContainer DLL, which proves that nothing outside the UWP API subset is referenced, but
packaged UWP apps have not been run as part of Wiistero's own tests.

## Use a pack

```cmake
wiistero_use_prebuilt(TARGET windows-uwp-x64 TAG v0.27.0a7)
target_link_libraries(myapp PRIVATE wiistero::wiistero)
```

## Build from source

Build in a UWP-enabled MSVC environment: a Developer Command Prompt for `x64` (or `amd64_arm64`) with UWP libraries (`vcvarsall.bat x64 uwp`):

```bat
cmake -S . -B build-uwp -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 -DWIISTERO_PLATFORM=uwp
cmake --build build-uwp
cmake --build build-uwp --target wiistero_pack
```

With the Visual Studio generator (`-G "Visual Studio 17 2022" -A x64`, with the "Universal Windows Platform development" workload) the same
options work, and Visual Studio defines the UWP macros itself. For Ninja the module defines `WINAPI_FAMILY=WINAPI_FAMILY_APP` and
`_WIN32_UNIVERSAL_APP` for the core and every dependency.

## What an app has to do

* **Capabilities.** The app manifest needs `internetClient` (outbound TCP to signaling relays and STUN servers). WebRTC peers behind NATs and
  LAN peers also want `internetClientServer` and `privateNetworkClientServer`.
* **Trust store.** `trust_uwp.cpp` reads the `ROOT` store through `CertOpenStore` (the call UWP allows). If an AppContainer cannot read it, the build's embedded
  CA bundle is used: `-DWIISTERO_UWP_CA_BUNDLE=AUTO` (default: curl.se's copy of Mozilla's list, downloaded at configure time), a path to a PEM file, or `NONE`.
  A game can always set `WiisteroConfig::tls.caBundlePem` itself; the pack's `NOTICE.txt` records the bundle's SHA-256.
* **Loopback.** UWP apps cannot connect to `localhost` unless the app is exempted (`CheckNetIsolation LoopbackExempt`). That affects local relays and local test
  setups, not the Internet.
* **DLL runtime.** UWP requires the DLL runtime (`/MD`), which the module's builds use by default.
* **Nothing runs on the build machine.** The module is not host-runnable: no unit tests, interop peer or examples are built. Test in your own packaged app.
