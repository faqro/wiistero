# Roadmap

What Wiistero does not do yet, grouped by what it means for you. Nothing here is a promise or a schedule; it is the direction.

## For game developers

* **More Trystero protocol.** Subscription ergonomics, `makeState` / `makeUserState`, roles with self-certifying room IDs, `scale()` overlay routing and media streams. Today only the features in
  [compatibility](reference/protocol/compatibility.md) are supported. Rooms that use the others still connect; Wiistero ignores those frames.
* **Reconnection and lifecycle.** `suspend()` / `resume()`, network-change handling and ICE restart for existing peers, so that mobile apps and handhelds recover without rejoining.
* **Netcode helpers.** An optional unreliable and unordered channel (invisible to stock Trystero), connection statistics and quality events, an ephemeral TURN credential callback, and lobby and
  matchmaking helpers.
* **Performance.** An event-driven wait instead of the fixed 5 ms poll, cheaper event hand-off to the game thread, zero-copy payload paths, hardware crypto acceleration through the platform's mbedTLS
  configuration, and cheaper WebSocket framing. Each is measured first; the wire format never changes.
* **A reference relay.** A ready-to-run ws-relay server (a static binary, a Docker image) so that a shipped game can host its own signaling.

## For platform developers

* **Platform SPI v2.** A monotonic clock, wall time and a logging hook; a certificate-verification callback (so iOS can use the system trust policy); secure storage for identities; capability bits
  (single-thread, no IPv6, native WebSocket or RTC); lifecycle and network-change notifications; a readiness callback so the worker can sleep until a socket is ready.
* **A platform template** repository and a reusable conformance suite that produces a report, so third-party platforms can prove themselves without copying CI.
* **New platforms:** PS Vita, PS3 and PSP in wiistero-homebrew; WebAssembly in its own repository; hosted targets for Windows ARM64 and x86, and more Linux architectures (arm64, armv7, musl, riscv64).
* **Real hardware for existing platforms:** the Wii U, Android and iOS release gates ([Platforms](platforms/README.md)).
* **Documentation for restricted (NDA) platforms** with a mock restricted platform that proves the workflow.

## For SDK developers

* **A stable C ABI** (`wiistero.h`): opaque handles, status codes, poll-based events, sized structs, an allocator hook and a version function, plus a conformance scenario and ABI snapshot tests.
  See [SDK development](sdk-development/README.md) for the design.
* **A resolver and CLI** (`wiistero add`, `resolve`, `fetch`, `verify`, `lock`, `update`, `doctor`) with a project file and a lock file, and a .NET resolver for Unity and MonoGame.
* **Engine SDKs:** a shared .NET binding, Unity, MonoGame, Godot 4, Unreal and GameMaker; later Defold, Rust, SDL3, raylib, LÖVE, Java/Kotlin and Python.
* **Richer packs:** the C header, a shared library exposing only the C ABI, an SBOM and a conformance report in every pack, and build variants.

## Project infrastructure

* Sanitizer, fuzzing and static-analysis jobs, a nightly full test tier, and real-browser interoperability in nightly runs.
* A documentation site built from `docs/` with a generated API reference, and a generated compatibility matrix.
* Packaging through vcpkg, Conan and Nix.

If something here matters to you, open an issue on [faqro/wiistero](https://github.com/faqro/wiistero/issues).
