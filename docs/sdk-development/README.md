# SDK development: bringing Wiistero to a game engine or language

This section is for you if you want to use Wiistero from Unity, Unreal, Godot, GameMaker, MonoGame, Rust, Python or any other environment than C++. An **SDK** here means a binding (the
code that lets your engine call Wiistero) plus the packaging that puts the right native library into an engine build for each target platform.

> **Status.** Wiistero's public API today is the **C++17 API** ([API reference](../reference/api.md)). A stable **C ABI** (`wiistero.h`), a resolver CLI and a project file format for engine SDKs
> are planned but **not implemented** ([Roadmap](../roadmap.md)). This guide describes how to build an SDK with what exists now, and the design the planned pieces follow, so that an SDK written today
> will not have to change shape later. Planned items are marked **(planned)**.

## What you build on

| You can use | Where | Notes |
| --- | --- | --- |
| The C++ API | `<wiistero/wiistero.hpp>` | the supported interface. Native C++ engines (Unreal, Godot's GDExtension through godot-cpp, Defold) can use it directly |
| Pre-built packs | [Packs](../reference/packs.md) | one static-library bundle per target ID, with a manifest. No Wiistero compile needed in an engine's build |
| The wire protocol | [Protocol reference](../reference/protocol/overview.md) | for implementations that do not use the library at all |
| The Platform SPI | [SPI](../platform-development/spi.md) | `wsp_platform_register()` lets a host that owns the network stack provide it at run time |
| A C ABI **(planned)** | `include/wiistero/c/wiistero.h` | the one interface every non-C++ binding would use |

## The shape of an SDK

```
engine code  ──►  binding (C#, GDScript, Blueprint, GML, Rust, ...)  ──►  native layer  ──►  libwiistero (a pack)
 your game          idiomatic wrapper                                    C shim or C ABI      core + platform module
```

1. **A native layer** that exposes Wiistero to your language. For C++ engines this is just a C++ module. For everything else, write a thin `extern "C"` shim over the C++ API (until the official
   C ABI exists).
2. **A binding** in the engine's language with the engine's idioms: events as signals, delegates or async tasks, errors as the engine's error type.
3. **A packaging step** that puts the pack for the build target into the engine's native-plugin location with the right import settings.
4. **Tests** that run the same scenario in every binding.

## Designing the native layer

The C++ API is friendly to C++ and hostile to most FFIs: templates and `std::function` callbacks, `shared_ptr`, exceptions, `std::string`. A good native layer removes all of that. These are the rules the
official C ABI is designed around; follow them in your own shim.

| Rule | Reason |
| --- | --- |
| **Opaque 32-bit handles** (index plus generation) instead of pointers | safe for garbage-collected runtimes and IL2CPP; a stale handle returns an error instead of crashing |
| Functions return a **status code**; fetch the message with a `last_error(handle, buf, cap)` call. **No exceptions cross the boundary**: every export has a catch-all | every FFI handles integer codes the same way |
| **Poll-based events**: `poll(client, events[], capacity, &count)` returns plain-data events (peer join/leave, message, progress, request, error, relay and connection state) whose borrowed pointers stay valid until the next `poll` or `update` | callbacks from native code are hostile to IL2CPP (`MonoPInvokeCallback`), GameMaker (no callbacks) and Godot/Unreal (callbacks must run on the game thread). Wiistero already queues events until `update()`, so a poll loop is a natural fit |
| UTF-8 `(ptr, len)` strings and binary `(ptr, len)` payloads; **sized structs** (`struct_size` first) | forward-compatible extension without breaking the ABI |
| A **caller-supplied allocator hook** | lets engines route memory through their own allocators and profilers (Unreal's `FMemory`, console budgets) |
| **All API calls on the game thread**; worker threads stay internal | this is the library's contract already: callbacks only run inside `update()`, and it is trivial to document |
| A **version function** checked at load by every binding | detects a mismatched pack/binding pair immediately, with a readable error |

How the C++ API maps to that shape:

| C++ API | In the native layer |
| --- | --- |
| `Client::initialize()` / `update()` / `shutdown()` | create, `update` and destroy functions; the binding's engine hook (for example a MonoBehaviour's `Update()`) calls `update` once per frame |
| `Room::onPeerJoin`, `Action::onMessage`, ... | register an internal handler that **copies the event into a queue**; expose `poll()` |
| `Payload` (text, JSON, binary) | a kind tag plus `(ptr, len)`; let the host language parse JSON with its own library |
| `SendOptions::onProgress` / `onComplete`, `RequestAction::request` callbacks | surface as events carrying a request or transfer ID |
| `Unsubscribe`, `CancelToken` | handle-based `unsubscribe` and `cancel` functions |
| `config` structs | a sized, flat struct or a builder, converted to `WiisteroConfig` in the shim |
| Custom signaling (`TopicTransport`) | an optional set of host callbacks wrapped in a `TopicTransport` subclass |

Respect the threading contract: `ReceiveGate` callbacks run on the network thread. In a binding, either do not expose them or restrict them to simple, pre-configured rules (maximum size, allowed peers).

## Packaging: choosing the right pack for each build target

An engine project builds for many platforms. The SDK must give each build the pack whose **target ID** matches. This is solved once, in a resolver, and each engine adds a thin adapter over it:

```
engine build target ──map──► Wiistero target ID ──resolve──► pack ──place──► engine's native-plugin folder
(platform, architecture)     (windows-arm64, ...)        (git URL + tag)    (+ the engine's import settings)
```

1. **Map** the engine's platform and architecture to a target ID ([table below](#engine-to-target-mapping)).
2. **Resolve** the pack. Today, `wiistero_use_prebuilt` ([`cmake/WiisteroFetch.cmake`](../../cmake/WiisteroFetch.cmake)) is the reference implementation of the algorithm: derive
   `https://github.com/<owner>/<repo>/releases/download/<tag>/wiistero-<version>-<target>.pack.json` from a git URL and a tag, read the manifest, check that its `target`, `protocol` and `spi_version`
   are what you expect, download the archive and verify its SHA-256. Reimplement it in your SDK's language (a Unity editor script, a Gradle or MSBuild task, a Rust `build.rs`). A
   standalone resolver **(planned)** will do this for engine SDKs.
3. **Place** the files where the engine expects native libraries and set its import options (platform, CPU, load mode). Remove stale packs of other versions.
4. **Bundle or fetch.** Ship the first-party public packs (desktop, mobile) **inside the SDK** so that a fresh install works offline and in store-reviewed environments. Fetch packs for other targets
   (consoles, third-party and restricted platforms) on demand from their git URL and tag, at editor time or first build, **never at game run time**.
5. **Fail loudly.** If a build target has no reachable pack, fail the build naming the target ID, the git URL and tag you tried, and the next step. Never silently produce a build without networking.
6. **Pin.** Record the exact URL, tag, commit and SHA-256 per target in the game project (a lock file) so that builds are reproducible. A project file (`wiistero.toml`) and lock file format **(planned)**
   will standardize this.

The manifest (`wiistero-pack.json`, [schema](../../schemas/pack-manifest.schema.json)) gives you everything needed: `target`, `protocol`, `spi_version`, the link line (`link.libs`, `system_libs`, `ld_flags`,
`defines`) and the hashes. For engines that link statically (IL2CPP, console builds), use the manifest's link information; for dynamic loading you will build a shared library from the pack's
static libraries together with your shim.

**Versions.** Two numbers matter. The **protocol** (`0.27`) is what the SDK targets. The release counter (`a7`, `r5`) carries no API meaning on its own, so an SDK should declare the protocol it needs (and,
later, the C ABI version), never a release number ([Versioning](../reference/versioning.md)). SDK releases follow their own SemVer, independent of Wiistero's.

### Engine-to-target mapping

| Engine setting | Target ID |
| --- | --- |
| Unity `StandaloneWindows64` (x64 or ARM64) | `windows-x64` or `windows-arm64` |
| Unity `StandaloneOSX` (Intel, Apple silicon, universal) | `macos-x64`, `macos-arm64` or `macos-universal` |
| Unity `StandaloneLinux64`, Android (ARMv7, ARM64, x86, x86_64), iOS (device, simulator) | `linux-x64-gnu`, `android-*`, `ios-*` |
| Unity Switch, PlayStation, Xbox | external: a private `git` URL and tag, for example `switch-aarch64` |
| Unreal `Target.Platform` Win64, Mac, Linux, Android, IOS, TVOS | `windows-x64`, `macos-universal`, `linux-x64-gnu`, `android-*`, `ios-*`, `tvos-*` |
| Unreal console platforms | external, supplied through the engine's `Platforms/<Name>/` extension from a private repository |
| Godot feature tags `windows`, `linuxbsd`, `macos`, `android`, `ios` with `x86_64`, `arm64`, `x86_32`, `arm32` | the corresponding target ID |
| GameMaker Windows, macOS, Ubuntu, Android, iOS | `windows-x64`, `macos-universal`, `linux-x64-gnu`, `android-*`, `ios-*` |
| MonoGame runtime identifier `win-x64`, `win-arm64`, `osx-arm64`, `osx-x64`, `linux-x64`, `linux-arm64`, `android-*`, `ios-*` | the corresponding target ID |

Published targets today: [Packs: target IDs](../reference/packs.md#target-ids). A target the table names but nobody publishes yet (for example `windows-arm64`) is a **platform-development** task or
needs a pack from someone who builds it ([Publishing a platform](../platform-development/publishing.md)). Wiistero is native-only: an engine's web or HTML5 target that runs JavaScript should use
Trystero itself instead.

## Per-engine notes

These are design recommendations, not shipped SDKs ([Roadmap](../roadmap.md)).

| Engine | Binding | Delivery | Notes |
| --- | --- | --- | --- |
| **Unity** | C# over `[DllImport]` (`"__Internal"` on iOS and static-linked platforms). A MonoBehaviour calls `update()` in `Update()`; wrap events as `UnityEvent` or async/await | a UPM package, with native packs split per platform family and a `.meta` importer setting per platform and CPU | an editor build hook (`IPreprocessBuildWithReport`) runs the resolver for the active `BuildTarget`. Keep P/Invoke signatures IL2CPP-safe: blittable structs, no generics, no callbacks (hence polling) |
| **Unreal** | a plugin with a `ThirdParty` module; `Wiistero.Build.cs` selects libraries by `Target.Platform` and architecture. A `UGameInstanceSubsystem` ticks `update()`; Blueprint nodes and delegates wrap actions | a plugin zip or Fab, built per engine version | console builds use Unreal's platform-extension layout so that restricted code stays outside the public plugin |
| **Godot 4** | a GDExtension (godot-cpp) exposing client, room and action classes with signals emitted from `update()` (called from `_process`) | a `.gdextension` file with `[libraries]` per platform, target and architecture | exports that cannot load dynamic extensions link a static library through a custom module |
| **GameMaker** | an extension with a deliberately narrow facade (GameMaker's FFI takes doubles and strings): all events returned through one `poll()` call as a JSON string that wrapper scripts parse | a local package or the Marketplace, with extension files per platform | native only |
| **MonoGame / .NET** | a shared managed library with `NativeLibrary.SetDllImportResolver` | NuGet: a managed package plus per-RID native packages in `runtimes/<rid>/native`, so NuGet and MSBuild pick the right library for the project's RID automatically | the cleanest routing of all engines |
| **Others** | Rust (`-sys` crate with a `build.rs` that uses the resolver, plus a safe crate), SDL3 and raylib (plain C), Defold (a native extension), LÖVE (LuaJIT FFI), Java/Kotlin (JNI), Python (`cffi`, handy for bots and headless peers) | | |

## Repository structure and testing

A suggested layout for `wiistero-sdk-<engine>`:

```
src/        the binding
packs/      bundled packs, filled by CI from the pinned git URL + tag references; not committed
samples/    a minimal two-player room sample
tests/      the conformance scenario, run headless in CI
```

**Conformance.** A binding is correct when it behaves like every other binding. Use one language-agnostic scenario: two clients in one process join a room (through a local relay) and exchange text,
JSON and binary payloads, a chunked transfer and a request/response, then leave. The core's interoperability suite ([Testing](../platform-development/testing.md)) is the reference: reimplement the small peer program in your binding (`tests/interop/peer.cpp` and `peer_session.hpp` show its command line and the protocol lines it prints), and run `tests/interop` against
unmodified Trystero with your peer in place of `wiistero_interop_peer`. Every strategy, trickle mode and password room is then covered for free. Run it headless in the engine
(Unity batch mode, `godot --headless`, Unreal automation tests, a .NET test).

**Releases.** Publish SDK versions with SemVer. Bump the pinned pack references when a new Wiistero release appears, re-run the conformance scenario and the sample builds for every target your CI can run,
then publish to the engine's package channel (UPM, NuGet, Asset Library, Fab).

## Things to get right

* **Thread safety.** One game thread calls the API and `update()`. Do not call `update()` from several threads, and do not call into Wiistero from engine callbacks that run on other threads.
* **Lifetime.** `leave()` the room and `shutdown()` the client when the engine stops play mode or reloads scripts (the Unity editor's domain reload and Unreal's PIE end are classic leaks).
* **Memory.** Expose `limits` in the SDK's configuration; engines on constrained platforms need to set them ([Tuning](../guides/tuning.md)).
* **Identity storage.** Give `identityPath` a path in the engine's persistent data directory.
* **CA bundles.** On platforms without a trust store (consoles), the SDK needs a way to ship and pass a CA bundle ([Platforms](../platforms/README.md)).
* **Platform lifecycle.** On mobile, leave rooms when the app is suspended and rejoin when it resumes: the library does not do this for you yet.
* **Errors.** Surface `ErrorInfo::code` to the game; it is the main diagnostic ([error codes](../reference/api.md#errors)).

## Next

[API reference](../reference/api.md) · [Packs](../reference/packs.md) · [Protocol reference](../reference/protocol/overview.md) · [Roadmap](../roadmap.md)
