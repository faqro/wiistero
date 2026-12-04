# Wiistero Design Plan

Status: **remaining work** · Scope: architecture, repository structure, build/release automation, platform and engine support,
protocol roadmap · Baseline: Wiistero `0.27.0a4` (Trystero 0.27.0 wire protocol)

This document describes what is **still to be done** and how. Everything that `0.27.0a4` already implements has been removed from it
(the section numbers are unchanged, so gaps in the numbering are intentional); where a finished piece is still needed to understand
a pending one it is kept and marked. Where a decision could reasonably go either way, the document picks a default, says why, and
lists the alternatives that were rejected (see [Decision log](#14-decision-log-and-open-questions)).

**Already in place (not repeated below).** Platform modules behind a C Platform SPI v1 (`include/wiistero/spi/platform.h`), with the core
free of platform names (`scripts/check_layering.py`); `platforms/hosted` and `platforms/null` in core; Wii and 3DS together in
[wiistero-homebrew](https://github.com/faqro/wiistero-homebrew); the `<trystero-version><stage><N>` version scheme
([docs/versioning.md](docs/versioning.md)); pre-built packs, the `wiistero_pack` target, `make_pack.py`, the manifest schema and the
`wiistero_use_prebuilt()` CMake helper that resolves a pack from a git URL + tag with no registry ([docs/packs.md](docs/packs.md),
[docs/using.md](docs/using.md)); path-filtered CI, release workflows, core-to-homebrew canary and `core.lock` auto-bump
([docs/ci.md](docs/ci.md)); `CMakePresets.json`; the ws-relay strategy; core optimizations for PBKDF2 and the idle worker pass
([docs/performance.md](docs/performance.md)); and the interop contract with unit, interop and robustness suites. The GitHub workflows are
written but had not all run successfully on GitHub when this was written.

Placeholders: `<org>` is the GitHub organization/user that owns the repositories (today: `faqro`). `<ver>` is a Wiistero release version
in the `<trystero-version><stage><N>` form (for example `0.27.0r5`). Items marked **(verify)** rely on external facts (runner
availability, third-party wire formats) that must be re-checked when the work starts.

Terminology used throughout:

| Term | Meaning |
| --- | --- |
| **Core** | The platform-independent library: protocol, crypto, signaling, WebRTC adapter, room logic, public APIs and the platform SPI *headers*. Core never contains, includes or names platform-specific code. |
| **Platform module** | *All* code and build glue specific to one platform or platform family: the SPI implementation, SDK shims, toolchain files, dependency patches, link flags, platform tests/test apps and packaging. A module depends on core; core never depends on a module. |
| **Platform repository** | A repository that holds one or more platform modules (`wiistero-homebrew` today). Where a module lives is a packaging decision; the *code* separation is the same either way ([4.3](#43-code-separation-is-independent-of-repository-placement)). |
| **Pack** | The pre-built, per-target distribution unit (see [section 6](#6-packaging-and-distribution-of-pre-built-libraries)). |

---

## Table of contents

1. [Goals, non-goals and principles](#1-goals-non-goals-and-principles)
2. [Where Wiistero is today (assessment)](#2-where-wiistero-is-today-assessment)
3. [Target architecture](#3-target-architecture)
4. [Repository topology](#4-repository-topology-what-stays-in-core-what-moves-out)
5. [Platform support](#5-platform-support)
6. [Packaging and distribution](#6-packaging-and-distribution-of-pre-built-libraries)
7. [GitHub Actions: remaining automation](#7-github-actions-ci-releases-cross-repo-automation)
8. [Game engine SDKs](#8-game-engine-sdks)
9. [Completing the Trystero protocol](#9-completing-the-trystero-protocol)
10. [Performance guardrails](#10-performance-guardrails-for-constrained-platforms)
11. [Testing strategy](#11-testing-strategy)
12. [Documentation, governance, security, licensing](#12-documentation-governance-security-licensing)
13. [Milestones](#13-migration-plan-and-milestones)
14. [Decision log and open questions](#14-decision-log-and-open-questions)
15. [Suggested changes](#15-suggested-changes-additional-ideas-worth-adding)
- [Appendix A: target IDs](#appendix-a-target-ids)
- [Appendix B: file formats](#appendix-b-file-formats)
- [Appendix C: C ABI and platform SPI sketches](#appendix-c-c-abi-and-platform-spi-sketches)
- [Appendix D: workflow sketches](#appendix-d-workflow-sketches)
- [Appendix E: repositories of the Wiistero project](#appendix-e-repositories-of-the-wiistero-project)

---

## 1. Goals, non-goals and principles

### Goals

(Goals that are met today, such as the small core repository, automatic pre-built packs for the first-party platforms and path-filtered CI,
are no longer listed; the numbering is kept.)

| # | Goal | Success looks like |
| --- | --- | --- |
| G1 | **Separation of concerns** | Protocol, crypto, signaling, WebRTC, room logic and OS access are separate components with one-way dependencies, each buildable and testable alone. |
| G3 | **External platforms** | A platform module can live in a third-party repo, be public or private (NDA), and still plug into the same build, release and engine-SDK flow. *Remaining:* the template repository, the conformance suite, the resolver CLI and the restricted-platform guide. |
| G5 | **Wide platform coverage** | Windows (x64, ARM64, x86), macOS (arm64, x86_64, universal), Linux (x64, arm64, arm32, x86, riscv64; glibc and musl), Android, iOS/tvOS/visionOS, WebAssembly, PS Vita, PS3, PSP, plus a documented path for consoles under NDA. Windows x64 and Linux x64 packs exist today. |
| G6 | **Engine SDKs** | Unity, Unreal, Godot, GameMaker and MonoGame can use Wiistero, and the right pack (right platform module, right ABI) is selected **automatically** from the engine's build target. |
| G7 | **More of Trystero's protocol** | State sync, roles, scaling and media are added as opt-in features, and **every signaling strategy Trystero ships (Torrent, Supabase, Firebase and custom ones, in addition to Nostr, MQTT and ws-relay) becomes available** so a game built on Wiistero can join rooms of a game that uses any of them (G10). |
| G8 | **No regression on constrained devices** | The Wii and 3DS builds keep their size, memory use and CPU cost within a measured budget (see [section 10](#10-performance-guardrails-for-constrained-platforms)). |
| G10 | **Strategy parity for existing Trystero games** | A game that uses Trystero with Supabase, Firebase, Torrent or another strategy can have a Wiistero (native/console/engine) client in the same rooms by choosing the same strategy and configuration ([9.2](#92-roadmap-by-wave-each-wave-is-independently-releasable), Wave B). |
| G11 | **Interoperability with Trystero is a standing requirement** | Everything in this plan, including every refactor, optimization, new platform and new feature, must keep Wiistero interoperable with Trystero **as it is today** (the pinned 0.27.0 packages and their published behavior). See [3.6](#36-the-interoperability-contract). |
| G12 | **A faster core** | Where possible the shared core is optimized (CPU, allocations, wake-ups, memory), measured and gated; every platform benefits, constrained ones most ([10.3](#103-core-optimization-backlog)). |

### Non-goals

* Rewriting the core in another language. The C++17 core stays; new language reach comes from a stable C ABI.
* Replacing WebRTC. Wiistero stays wire-compatible with Trystero and therefore with browsers.
* Building a game-networking framework (prediction, rollback, interest management). Those belong in game code or in
  optional add-on libraries (see [section 15](#15-suggested-changes-additional-ideas-worth-adding)).
* Shipping console SDK code, headers or documentation in any public repository.
* **A JavaScript/TypeScript library.** Plain JavaScript games (including HTML5 engine exports that are JavaScript, such as
  GameMaker's HTML5 target) should use **Trystero itself**; Wiistero does not duplicate it, wrap it or ship an npm package.
  A WebAssembly build exists only to serve games that are *not* JavaScript but run in a browser through WASM (for example
  a Unity WebGL export), see [5.4](#54-webassembly-wiistero-platform-wasm).
* Forking the wire protocol. Wiistero-only behavior may exist only as opt-in, negotiated extensions that Trystero peers never
  see ([3.6](#36-the-interoperability-contract)).

### Design principles

1. **Sans-I/O core.** Protocol and room logic consume bytes and events and produce bytes and events. Sockets, threads,
   clocks, files, TLS and WebRTC are injected through interfaces.
2. **Interfaces at the I/O boundary only.** Indirection (function tables, virtual calls) is used where a syscall or a
   network round trip already dominates the cost, never per byte or per frame in a hot loop.
3. **Pay for what you use.** Features are compile-time gated and lazily activated at run time. A build that does not
   use state sync contains no state-sync code, allocates nothing for it and sends no extra frames.
4. **Stable seams.** Three contracts are versioned and kept stable: the **C ABI** (what games and engines call), the
   **platform SPI** (what platform modules implement) and the **pack format** (what the build and engine tooling consume).
5. **One artifact format for everyone.** First-party, third-party and private platforms all publish the same kind of
   pack, and every component is referenced the same way: by **git URL (or local path) plus version tag**. There is **no central
   registry or catalog to maintain** ([6.2](#62-referring-to-components-git-url--tag-no-registry)).
6. **Reproducible, verifiable builds.** Pinned dependencies and toolchains, lock files, checksums and signed build
   provenance.
7. **Existing users keep working.** `wiistero::wiistero`, the generated `wiistero.mk` and the public C++ API remain
   source-compatible across the restructuring (see [section 13](#13-migration-plan-and-milestones)).
8. **Interoperability with Trystero is never traded away.** Features, refactors, optimizations and new platforms are accepted
   only if the golden fixtures stay byte-identical and the interop suite against unmodified Trystero stays green
   ([3.6](#36-the-interoperability-contract)).
9. **Measure, then optimize the core.** Performance work targets the shared core so every platform gains; it is driven by
   benchmarks and the budget gates in [section 10](#10-performance-guardrails-for-constrained-platforms), never by guesswork,
   and never changes bytes on the wire.

---

## 2. Where Wiistero is today (assessment)

What is still limiting, from the repository as it is now (findings already resolved were removed):

| # | Finding | Why it hurts |
| --- | --- | --- |
| C2 | **The platform SPI is not the whole platform contract.** SPI v1 covers sockets, entropy, sleep and the trust store, but libdatachannel/libjuice/usrsctp still reach the OS directly (POSIX sockets, `poll`, pthreads), and threads are `std::thread` throughout (`Engine`, `WsClient` helper threads, `DetachedThread`). | A platform that is not POSIX-like (a custom console OS, WebAssembly) cannot be supported by implementing the SPI alone. |
| C3 | **WebSocket + TLS are hard-wired** (`signaling/ws_client.cpp`): TCP via the platform, TLS via mbedTLS, RFC 6455 framing in-house. | No way to use a platform's native WebSocket (browser, OkHttp, NSURLSession, Network.framework) or native certificate verification. Blocks WebAssembly and makes mobile trust-store handling awkward. |
| C4 | **Crypto is a concrete mbedTLS wrapper** (`crypto/crypto.cpp`) with no provider seam. PBKDF2 (600 000 iterations) blocks a worker thread (now about 1.8x faster, still about 57 s per password room on a 3DS emulator by the older measurement). | No path to platform-native or asynchronous crypto (WebCrypto, CommonCrypto, CNG), no way to avoid blocking. |
| C5 | **Room logic is large and monolithic**: `room_core_signal.cpp`, `room_core_peers.cpp`, `api.cpp`, one `room_core.hpp`. `Engine` (task queue, timers, tickers, worker thread) lives in the same header as the room shared state. | Adding state sync, roles and scaling to this structure would grow it further and put hot-path code next to cold-path code. |
| C6 | **The library is still one CMake target.** `wiistero` globs every source directory; there are no per-layer targets, so layering is enforced only by the lint, not by the compiler. | Components cannot be built or tested in isolation. |
| C10 | **Protocol coverage is a subset** (see `docs/protocol/compatibility.md`): no `makeState`/`makeUserState`, roles, `scale()`, media, the Torrent/Supabase/Firebase strategies, self-certifying room IDs. | Peers using those features are only partly supported. |

What is already good and must be preserved: the one-way dependency intent in `docs/protocol/overview.md`, the
`webrtc::RtcConnection` / `RtcFactory` abstraction in `src/webrtc/webrtc_backend.hpp`, the `core::Executor` interface,
the `WireTransport` abstraction in `protocol/action_wire.hpp`, the golden-fixture and interop test suites, the
`useWorkerThread=false` single-thread mode, bounded queues and `ResourceLimits`, and the emulator-based verification of
the Wii and 3DS ports.

---

## 3. Target architecture

### 3.1 Layered core

Components are separate CMake targets with explicit source lists (no globs) and **strictly downward** dependencies.

```
┌────────────────────────────────────────────────────────────────────────────┐
│ L6  Public APIs      wiistero (C++17 facade)        wiistero_c (C ABI, §8) │
├────────────────────────────────────────────────────────────────────────────┤
│ L5  room             PeerManager · SignalingCoordinator · ActionRouter     │
│                      [StateSync] [Roles] [Scale] [Media]   (optional)      │
├──────────────────────────────┬─────────────────────────────────────────────┤
│ L4  signaling                │ L4  rtc                                     │
│   SignalingStrategy plugins: │   RtcBackend SPI (today: RtcConnection)     │
│   nostr · mqtt · ws-relay    │   adapters: libdatachannel · browser ·      │
│   [torrent] [supabase] [fb]  │   in-memory (tests/simulation)              │
│   WebSocketTransport SPI     │                                             │
├──────────────────────────────┴─────────────────────────────────────────────┤
│ L3  protocol (sans-I/O, pure functions + state machines)                   │
│     profile: trystero-0.27 · topics · signal crypto · identity · handshake │
│     · action wire v3 · [state wire] [roles wire]                           │
├────────────────────────────────────────────────────────────────────────────┤
│ L2  crypto           CryptoProvider SPI (sync + async ops)                 │
│                      adapters: mbedTLS (default) · platform-native         │
├────────────────────────────────────────────────────────────────────────────┤
│ L1  runtime          Executor · Clock · Storage · Random · Log             │
│                      (interfaces; implemented by platform SPI or defaults) │
├────────────────────────────────────────────────────────────────────────────┤
│ L0  base             bytes · json · status/result · small containers       │
└────────────────────────────────────────────────────────────────────────────┘
          ▲ everything above talks to the OS only through the Platform SPI (3.2)
```

| Layer / target | Contents (today → target) | Rules |
| --- | --- | --- |
| `wiistero_base` (L0) | `utils/json.cpp`, `util.cpp`, `logger.cpp`, `types` | No OS headers. Single file set shared by all other targets. |
| `wiistero_runtime` (L1) | `core/executor.hpp` and the task/timer part of `Engine` extracted from `room_core.hpp`; `Clock`, `Random`, `Storage`, `Log` interfaces | Interfaces plus portable default implementations over the Platform SPI. |
| `wiistero_crypto` (L2) | `crypto/` split into primitives (SHA-1/256, AES-256-GCM, PBKDF2-HMAC-SHA256, ECDSA P-256, BIP-340 Schnorr, CSPRNG) behind `CryptoProvider` | Primitives with long run time (PBKDF2, ECDSA) are expressible as **async** operations (submit + completion), so a provider may offload to a thread, WebCrypto or hardware. The mbedTLS provider is the default and stays synchronous underneath. |
| `wiistero_protocol` (L3) | `protocol/` (topics, identity, handshake, action wire) | **Sans-I/O**: no threads, sockets, time or allocation policy beyond the injected `Clock`/`Random`. Everything unit-testable with the golden fixtures. A *protocol profile* object names the supported Trystero wire version (see 3.5). |
| `wiistero_signaling` (L4) | `signaling/relay.*`, `nostr/`, `mqtt/`, `wsrelay/`, `ws_client` | Strategies implement a small `SignalingStrategy` interface (subscribe/publish topic + payload, ready/closed events). `WsClient` becomes the *default* `WebSocketTransport`; strategies depend only on the transport interface. |
| `wiistero_rtc` (L4) | `webrtc/` | `RtcBackend` is today's `RtcConnection`. The libdatachannel adapter becomes optional (`WIISTERO_RTC_LIBDATACHANNEL`). New adapters: browser `RTCPeerConnection` (web), in-memory loopback (tests, simulation). |
| `wiistero_room` (L5) | `core/room_core_*.cpp`, `api.cpp` | Split `RoomCore` by responsibility: `PeerManager` (connections, handshake, activation), `SignalingCoordinator` (announce, offer/answer routing, relay redundancy), `ActionRouter` (action registry, request/response), and optional feature modules (state, roles, scale, media) registered through a `RoomFeature` interface. `RoomShared` (handler lists and event queue shared with the game thread) becomes its own small unit. |
| `wiistero` (L6) | `include/wiistero/*.hpp` | The only headers games include. No internal types leak (`detail::` is forward-declared only). |
| `wiistero_c` (L6) | new | C ABI, see [section 8](#8-game-engine-sdks). A separate target so C++-only builds pay nothing. |

**Enforcement** (what exists: `scripts/check_layering.py`, which rejects platform names and non-standard `#include`s in core files, runs in CI).
Still to add:

* each layer as its own CMake target with `PRIVATE`/`PUBLIC` link visibility mirroring the diagram, so an upward include
  fails to compile (include directories are per target); the lint additionally rejects an `#include` of an upper layer;
* `include/wiistero/` checked by a header-self-sufficiency test and an ABI-snapshot test (symbol list and
  `sizeof`/`offsetof` of public C structs), so accidental API/ABI breaks are caught in the PR.

**Threading model** stays as today (worker thread does networking; callbacks only inside `update()`), but expressed
through `Executor` so a platform without threads (WebAssembly, some consoles) uses the existing single-thread mode
(`useWorkerThread=false`) with no special cases in the core.

### 3.2 Platform SPI and platform modules

The module mechanism and SPI v1 exist ([docs/platforms.md](docs/platforms.md)). What remains is to widen the SPI and make the
descriptor useful.

**The platform descriptor.** `platform.toml` exists in `platforms/hosted` and `platforms/null`, but **nothing reads it yet** (the build reads
`platform.cmake`). To do: make workflows and the resolver read it (target IDs, toolchain file and container, SPI version, default profile and
variants), so a platform repository's CI needs no per-platform conditionals and `wiistero new-platform` can scaffold it.

**Capability groups to add to the SPI** (SPI v1 has only sockets, entropy, sleep and the trust store; sketch in
[Appendix C](#appendix-c-c-abi-and-platform-spi-sketches)). Each table starts with `struct_size` and `spi_version`; the core fills defaults for
optional groups, so an old module keeps working with a newer core within the same SPI major.

| Group | Functions | Required? |
| --- | --- | --- |
| `core` additions | `monotonic_ms`, `wall_time_ms`, `log` | Yes, in SPI v2 (today the clock comes from the C++ standard library and mbedTLS hooks) |
| `trust` | `verify_certificate(chain)` callback (needed where the OS does not expose its root store, e.g. iOS), next to `ca_bundle_pem` | Optional |
| `storage` | `load/save` of small named blobs (identity key, caches) in secure storage if available | Optional (default: `identityPath` file I/O) |
| `threads` | create/join/detach thread, mutex, condvar, thread-local | Optional. If absent the platform declares `WSP_CAP_SINGLE_THREAD` and the core runs single-threaded |
| `native_ws` | a platform WebSocket (open/send/close + callbacks) | Optional; replaces TCP+TLS+framing for signaling |
| `native_rtc` | a platform WebRTC peer connection | Optional; replaces libdatachannel (web) |
| `native_crypto` | accelerated or native primitives | Optional; falls back to mbedTLS |
| `caps` | bit set: `SINGLE_THREAD`, `NO_IPV6`, `NO_UDP_SOCKETS`, `NATIVE_WS`, `NATIVE_RTC`, `SECURE_STORAGE`, `BACKGROUND_SUSPEND`, ... | Yes (the field exists, no bits are defined yet) |
| readiness | optional `poll`/readiness callback so the worker can sleep until a socket is ready (needed for O1 in [10.3](#103-core-optimization-backlog)) | Optional |

**Capability-driven composition.** At `Client::initialize()` the core builds its runtime from the SPI caps:

```
WebSocketTransport := native_ws ? NativeWs(spi) : DefaultWs(tcp(spi) + mbedTLS)
RtcBackend         := native_rtc ? NativeRtc(spi) : LibDataChannel(os-sockets, threads)
Executor           := threads ? WorkerThreadExecutor : PumpedExecutor      // update()-driven
CryptoProvider     := native_crypto ? NativeCrypto(spi) : MbedTls
```

**What a platform module's SPI part does NOT do.** It does not know about rooms, Trystero, peers or signaling. The conformance suite
([section 11](#11-testing-strategy)) tests it in isolation: non-blocking semantics, monotonic clock, entropy sanity, thread/condvar
behavior, connect timeout behavior.

### 3.3 Third-party dependency handling

Today the portable libdatachannel fixes are CMake scripts (`cmake/patches/libdatachannel_portable.cmake`) and the platform-specific ones live
in the platform module. Still to do:

* **Single lock file** `deps.lock.json` (repository root): name, upstream URL, exact commit/tag, SHA-256 of the source
  archive, license. CMake and CI read it; Dependabot/Renovate (custom manager) proposes bumps as PRs, which exercise the
  full CI matrix. (Versions are currently constants in `cmake/dependencies.cmake`.)
* **Patches as files instead of rewriting scripts.**
  1. **Upstream first.** Submit the portable fixes (the `rtp.cpp` integer-type mismatch, an optional random-source hook
     for libjuice, a thread-detach hook) to libdatachannel/libjuice; track them in `deps/UPSTREAM.md`.
  2. **Patch series as files.** What cannot be upstreamed becomes `git format-patch` files applied with `git apply` by
     `FetchContent`'s `PATCH_COMMAND`, each carrying a rationale, ordered, and tested to apply cleanly in CI on every
     dependency bump. Core's `deps/patches/<dep>/` holds only platform-neutral patches; platform-specific patches stay in the platform
     module.
  3. libdatachannel is MPL-2.0: modified files must be made available. Publishing the patch series satisfies this and
     should be part of every pack's `NOTICE` (see [section 12](#12-documentation-governance-security-licensing)).
* **Optional dependency prebuilds.** For slow-to-build targets (consoles), a platform repo may publish a
  `wiistero-deps-<target>` pack (mbedTLS + libdatachannel + libjuice + usrsctp built once per `deps.lock.json` hash and
  platform patch set). Pack builds then link instead of compile. The dependency cache key in CI is the lock-file hash plus
  toolchain image digest plus the hash of the platform's patch directory.
* **Bring-your-own deps** also expressed as `find_package(MbedTLS)` / `find_package(LibDataChannel)` so vcpkg/Conan consumers
  can supply their own (today only `WIISTERO_FETCH_DEPS=OFF` with pre-defined targets).

### 3.4 Feature profiles and compile-time gating

Only the `lite` profile exists (today's feature set, recorded in each pack manifest; the hosted pack is `lite` too). Every new optional
capability is a CMake option that adds or omits whole source files and defines a macro. Profiles are named presets of these options.

| Option | `lite` (constrained devices; the default profile of the Wii and 3DS) | `standard` (default hosted) | `full` |
| --- | --- | --- | --- |
| `WIISTERO_STRATEGY_NOSTR`, `_MQTT` | ON | ON | ON |
| `WIISTERO_STRATEGY_WSRELAY`, `_SUPABASE` | OFF (enable per game as a `lite+<strategy>` variant; ws-relay is currently always compiled in, see open question 7) | ON | ON |
| `WIISTERO_STRATEGY_FIREBASE`, `_TORRENT` | OFF (variant on request) | OFF (opt in) | ON |
| `WIISTERO_FEATURE_STATE` (makeState / makeUserState) | OFF (opt-in, see section 10) | ON | ON |
| `WIISTERO_FEATURE_ROLES` | OFF | ON | ON |
| `WIISTERO_FEATURE_SCALE` | OFF | OFF | ON (hosted only) |
| `WIISTERO_FEATURE_MEDIA` | OFF | OFF | ON (hosted/web/mobile only) |
| `WIISTERO_CAPI` | optional | ON | ON |
| `WIISTERO_RTC_LIBDATACHANNEL` | ON | ON | ON |

Rules: a `lite` build compiles exactly what the Wii and 3DS builds compile today (**bit-for-bit equivalent behavior is
a release criterion**); the profile of a pack is recorded in its manifest (`features[]`). Run-time activation is lazy: a
feature module registers its frame handlers and timers only when the game first calls it (`makeUserState`, `use(roles)`),
so a game that never calls it pays no CPU or heap even in a `standard` build.

### 3.5 Versioning

The release version scheme (`<trystero-version><stage><N>[-pK]`, grammar, ordering, tags, `VERSION`, generated header, `scripts/wiistero_version.py`)
is implemented and documented in [docs/versioning.md](docs/versioning.md). What remains:

* **Release notes must state "ABI unchanged / ABI N → N+1" and "SPI unchanged / changed"**; the release workflow should fail a release
  whose notes omit them (the counter carries no API/ABI meaning on its own).
* **Ecosystem mapping** for registries that require SemVer (UPM, NuGet, npm, Cargo, Conan, vcpkg): the lossless mapping exists in
  `wiistero_version.py semver` (`0.27.0r5` → `0.27.5`, `0.27.0a3` → `0.27.0-alpha.3`); the CLI's `version --semver`, Renovate/Dependabot
  custom versioning regexes for `core.lock`/`wiistero.lock`, and the release tooling (release-please with a custom strategy, or a small
  `scripts/bump_version.py`) still need to be built. Engine SDK packages have their **own** SemVer and declare the Wiistero ABI they
  require, not a Wiistero version ([8.2](#82-the-auto-routing-mechanism)).
* **Three independent compatibility numbers.** Only the SPI version exists today.

| Number | Where | Rule |
| --- | --- | --- |
| **Protocol profile** | `wiistero_protocol_profile()` → `"trystero-0.27"`; pack manifest `protocol` (present) | Equals the Trystero `MAJOR.MINOR` of the release version. Defines wire compatibility. |
| **ABI version** | `WIISTERO_ABI_VERSION` in the C header; pack manifest `abi_version` (to add) | Integer. Incremented only on incompatible C ABI changes; additions use sized structs and `wiistero_has_feature()`. All packs with the same ABI version are interchangeable for engine bindings, whatever their release version. Engines and resolvers select by ABI, then take the newest release. |
| **SPI version** | `WSP_SPI_VERSION`; pack manifest `spi_version` (present) | Governs core ↔ platform module compatibility; a platform pack lists the SPI major it implements. |

The C++ API should be covered by the API snapshot test ([3.1](#31-layered-core)): within one protocol version a source-breaking C++
API change is allowed only with an explicit `API-BREAK` entry in the release notes and a migration note, because the
release counter cannot express it. (The pre-stable alpha series is free to change.)

**Protocol profiles.** Trystero introduces breaking wire changes between minor versions (0.27.0 is incompatible with
0.26.x). The protocol layer therefore supports **profiles**: `protocol/profiles/trystero_0_27/…`. When Trystero 0.28.0 ships,
Wiistero `0.28.0r1` may include both profiles and select with `WiisteroConfig::protocolProfile` (default: the release's own
protocol), so games can bridge a migration; the older profile is dropped when it becomes a maintenance burden and the
release notes say so. A scheduled workflow watches npm for new Trystero releases
(see [section 7.6](#76-scheduled-and-maintenance-workflows)); a new Trystero minor starts a new `a1` series.

### 3.6 The interoperability contract

Interoperability with Trystero **as it exists today** (the pinned 0.27.0 npm packages: `trystero`, `@trystero-p2p/core`,
`/nostr`, `/mqtt`, `/ws-relay`, and the strategy packages added in [9.2](#92-roadmap-by-wave-each-wave-is-independently-releasable)) is a
standing requirement for every change in this document, not just for the protocol work. Rules:

1. **Default behavior is byte-for-byte Trystero.** With default configuration, everything Wiistero puts on the wire (topic
   hashes, signaling JSON, encrypted SDPs, handshake frames, action frames, chunking) equals what the pinned Trystero emits.
   The golden fixtures (`tests/fixtures`, generated from the real packages) are a **required, byte-exact check on every PR
   that touches core**, including refactors, optimizations and dependency bumps.
2. **Extensions are opt-in, negotiated and invisible to Trystero.** Anything Wiistero-only (for example the unreliable game
   channel in [section 15](#15-suggested-changes-additional-ideas-worth-adding)) is off by default, advertised only through a
   mechanism that unmodified Trystero ignores, and verified against Trystero before being enabled by any profile. If it cannot
   be proven invisible, it is not built.
3. **The interop suite is the release gate.** Unmodified Trystero (libwebrtc via `@roamhq/wrtc`, and a real browser in the
   nightly job) talks to Wiistero in both offer directions, trickle/non-trickle, with and without a password, on **each**
   signaling strategy Wiistero supports, using local relays/brokers on every PR and the public ones nightly. A release
   cannot be published with a red interop job; a platform pack's conformance report includes the interop result for that
   target where the platform can run it (emulator or hardware).
4. **New strategies and features ship with their interop test first** (Wave audit → fixtures → implementation → interop), so
   a strategy is "supported" only when unmodified Trystero rooms using it work with Wiistero.
5. **Unsupported Trystero features degrade, never break.** Frames or features Wiistero does not implement from a newer or
   richer peer are ignored safely and counted, as today for `@_state` ([9.3](#93-protocol-maintenance)); a Wiistero peer must
   never be dropped from a room or crash because a Trystero peer uses a feature Wiistero lacks.
6. **Staying current.** `trystero-watch` ([7.6](#76-scheduled-and-maintenance-workflows)) runs the interop suite against newly
   published Trystero releases within a day and opens an issue with the result, so drift is noticed before users hit it. A
   new Trystero minor gets its own protocol profile instead of altering the 0.27 one.
7. **Platform parity.** Every platform pack that claims a protocol profile must pass the same scenario list (or document the
   subset) so a Wii, a Unity WebGL build and a browser running Trystero can share one room.

---

## 4. Repository topology: what stays in core, what moves out

### 4.1 Rule of thumb

> **Core holds what is needed to build, test and reason about the library with a stock compiler on a developer's own
> machine. Anything that needs a special SDK, special hardware, a specific store, or confidential material is a separate
> repository that depends on core.** Independently of repository placement, core never contains or names platform-specific
> code ([4.3](#43-code-separation-is-independent-of-repository-placement)).

### 4.2 Repositories

Existing: `wiistero` (core, with `platforms/hosted` and `platforms/null`) and `wiistero-homebrew` (Wii and 3DS). Planned:

```mermaid
graph TD
  core["wiistero (core)<br/>base · crypto · protocol · signaling · rtc · room · C++ API · C ABI · SPI<br/>platforms/hosted · platforms/null<br/>conformance suite · tools/wiistero CLI · JSON schemas · reusable workflows"]
  deps["wiistero-deps (optional)<br/>patch series · prebuilt dependency packs"]
  cc["wiistero-homebrew (one repo, first-party 'main platforms')<br/>wii · 3ds · [vita · ps3 · psp] · common shims<br/>one release workflow builds every target of the repo"]
  mob["wiistero-mobile (one repo, first-party)<br/>android · apple-mobile (iOS · tvOS · visionOS)<br/>shared lifecycle/reconnect glue"]
  web["wiistero-platform-wasm (WASM, non-JS games only)"]
  priv["private repos (NDA)<br/>any private git URL"]
  comm["third-party repos<br/>any platform module implementing the SPI"]
  unity["wiistero-sdk-unity"]
  unreal["wiistero-sdk-unreal"]
  godot["wiistero-sdk-godot"]
  gm["wiistero-sdk-gamemaker"]
  mono["wiistero-sdk-monogame"]
  managed["wiistero-bindings-dotnet<br/>(shared by Unity, MonoGame)"]
  game["your game / engine project<br/>wiistero.toml: git URL + tag per component"]

  core -->|SPI + source| cc
  core --> mob
  core --> web
  core --> priv
  core --> comm
  game -.->|"git URL + tag"| core
  game -.->|"git URL + tag"| cc
  game -.->|"git URL + tag"| mob
  game -.->|"git URL + tag (private)"| priv
  game -.->|"git URL + tag"| comm
  unity --> game
  unreal --> game
  godot --> game
  gm --> game
  mono --> game
  managed --> unity
  managed --> mono
```

There is deliberately **no registry node**: a repository is found by the URL written in `wiistero.toml`, and nothing has to be
registered, listed or approved anywhere for a platform or SDK to work ([6.2](#62-referring-to-components-git-url--tag-no-registry)).

| Repository | Visibility | Contents still to be created or added | Why separate |
| --- | --- | --- | --- |
| `wiistero` (core) | public | C ABI, **conformance suite**, `tools/wiistero` CLI, JSON schemas for `wiistero.toml`, `wiistero.lock`, `platform.toml`, reusable workflows (`platform-build`, `platform-bump`, `canary`), docs site | The reference implementation and what every other repo depends on. |
| `wiistero-homebrew` | public | PS Vita (vitasdk), PS3 (PSL1GHT) and PSP (PSPSDK) modules next to Wii and 3DS, each keeping its shared shims in its own `platforms/common`-style directory; emulator tests (Dolphin/Azahar and the Vita/PSP/PS3 emulators) in CI. Possible later siblings: GameCube, Wii U/`wut`, Switch homebrew/`libnx`, NDS | One repository, one release workflow, one set of homebrew docs. Treated as **first-party "main platforms"**: released in lockstep with core ([7.3](#73-cross-repository-automation)) and Tier 2. Note: vitasdk, PSPSDK and PSL1GHT are different toolchains from devkitPro, so these modules share the repository and its workflows but not the devkitPro shims. |
| `wiistero-mobile` | public | **Android and Apple mobile together** (`platforms/android`, `platforms/apple-mobile`, plus a `platforms/common` for the shared suspend/resume and reconnect logic): NDK build, JNI shim, AAR, CA directory trust, network-change hooks; iOS/tvOS/visionOS xcframework, Security.framework verification callback, lifecycle hooks | One repository and one release workflow for both mobile families, like `wiistero-homebrew`: they share lifecycle semantics, packaging conventions and the release cadence, and release in lockstep with core. Different toolchains (NDK/Gradle on Linux runners, Xcode on macOS runners), so path filters run each OS only when its platform directory changes. Reuses core's `hosted-posix` building block. If the hosted module turns out to work unchanged on mobile, these targets may instead become plain pack targets built from core, and this repository would shrink to packaging. |
| `wiistero-platform-wasm` | public | Emscripten build and the small browser glue file (`RTCPeerConnection`, `WebSocket`, WebCrypto, `crypto.getRandomValues`) shipped inside the pack; **only for non-JavaScript games that run as WASM** (e.g. Unity WebGL); no npm package | Different toolchain and runtime; JavaScript games use Trystero instead. |
| `wiistero-platform-template` | public | A GitHub template repository: SPI stubs, CMake wiring, CI scaffolding, `LICENSE-NOTICE` | Starting point for third-party and private platforms. |
| any private repo | **private** | Console platform module, private toolchain files, private CI on self-hosted runners | NDA. See [5.5](#55-platforms-whose-code-cannot-be-public-nda-consoles). |
| any third-party repo | anyone's | Anything implementing the SPI. Names are free; `wiistero-platform-<name>` is only a suggested convention | See [5.6](#56-community-and-third-party-platforms). |
| `wiistero-deps` (optional) | public | `deps.lock.json` mirror, patch series, prebuilt dependency packs | Only needed if dependency builds become a CI bottleneck. May be a directory in core initially. |
| `wiistero-bindings-dotnet` | public | Shared managed binding (`Wiistero.Managed`, .NET Standard 2.1) | Reused by Unity, MonoGame, Godot-C#, plain .NET. |
| `wiistero-sdk-<engine>` | public | Engine integration + sample + resolver hook ([section 8](#8-game-engine-sdks)) | Different release cadence, store distribution. |

### 4.3 Code separation is independent of repository placement

Two decisions are kept apart: **code separation** (non-negotiable: core contains no platform-specific code and no reference to any named
platform, enforced by the layering lint) and **repository placement** (a packaging choice). The plan of record: *core repo = hosted
platforms only*; *platforms that share a toolchain family and code stay together in one repository* (Wii and 3DS, and now also the PS Vita,
PS3 and PSP, in `wiistero-homebrew`); *Android and Apple mobile stay together in one `wiistero-mobile` repository*; *WebAssembly gets its own repository*
because it needs a different runtime and toolchain. Mobile does not go into `wiistero-homebrew`. Wii and 3DS remain together either way.

Still to extract from the hosted module for reuse: **`hosted-posix` as a reusable CMake target** (`wiistero::platform_hosted_posix`).
Android and Apple-mobile platforms are POSIX; `wiistero-mobile` links this block and override only what differs (trust store, lifecycle),
avoiding copy-paste.

### 4.4 Developer experience per scenario

Existing: `cmake --preset hosted-release` for core work; a game uses a pack through `wiistero_use_prebuilt`; a platform repository builds
against a local core with `-DWIISTERO_CORE_DIR=../wiistero`. Still to build:

| You are... | You do | Never need |
| --- | --- | --- |
| Writing a new platform module | Start from `wiistero-platform-template` (a plain GitHub template repository, not a registry), implement the SPI, run the conformance suite, push, tag a release; anyone can then reference it by URL and tag | knowledge of Trystero |
| Game developer using several platforms | `wiistero.toml` + `wiistero fetch` / the engine package ([section 6](#6-packaging-and-distribution-of-pre-built-libraries)) | building Wiistero |

Core should also ship the remaining presets (`hosted-asan`, `hosted-tsan`, `hosted-coverage`, `lint`) and a devcontainer. Platform repos
should publish a **build container** image (`ghcr.io/<org>/wiistero-build-<platform>:<tag>`, devkitPro image pinned by digest plus
pre-fetched dependencies) used both by CI and by developers locally.

---

## 5. Platform support

### 5.1 Target tiers

Support is stated per *target* (see [Appendix A](#appendix-a-target-ids)). Tiers describe what the **project itself commits
to for first-party targets** (core and `wiistero-homebrew`, plus any repository the maintainers choose to adopt); they are
not a central listing, nothing has to be registered for a target to work, and an external platform's repository states its own
support level in its README.

| Tier | Meaning | CI obligation |
| --- | --- | --- |
| **1** | Primary; releases are blocked by failures | Built, unit-tested and interop-tested against unmodified Trystero on every PR (when affected) |
| **2** | Supported | Built on every affected PR; tested (unit + a reduced interop, or emulator/simulator) nightly and before release |
| **3** | Best effort | Built on release; tests where feasible; failures do not block release |
| **External** | Any repository referenced by git URL + tag (community, private or NDA) | Defined by its owner. The pack carries its own self-reported, attested `conformance-report.json`; the resolver shows it but nobody certifies it |

| Target | Tier | Where | Notes |
| --- | --- | --- | --- |
| `windows-x64` | 1 | core/hosted | MSVC and MinGW-w64 (UCRT) packs. (A pack is published today.) |
| `linux-x64-gnu` | 1 | core/hosted | Built in an old-glibc container (baseline glibc 2.28) for broad compatibility. (A pack is published today, built on the runner's glibc.) |
| `macos-arm64` | 1 | core/hosted | Deployment target 11.0 (verify against engine minimums). Not built yet. |
| `windows-arm64`, `windows-x86` | 2 | core/hosted | Native Windows-on-ARM runner **(verify)**; x86 cross-built. |
| `linux-arm64-gnu`, `linux-x64-musl`, `linux-arm64-musl` | 2 | core/hosted | Native arm64 runner **(verify)**; musl via Alpine container. |
| `macos-x64`, `macos-universal` | 2 | core/hosted | Universal pack = `lipo` of arm64 + x64. |
| `linux-armv7-gnueabihf`, `linux-x86-gnu`, `linux-riscv64-gnu` | 3 | core/hosted | Cross builds in containers; tests under `qemu-user`. |
| `android-arm64-v8a`, `-armeabi-v7a`, `-x86_64`, `-x86` | 2 | `wiistero-mobile` | NDK LTS; instrumentation tests on an emulator. |
| `ios-arm64`, `ios-arm64-sim`, `ios-x64-sim`, `tvos-*`, `visionos-*`, `maccatalyst-*` | 2 | `wiistero-mobile` | Delivered as one xcframework plus per-slice packs. |
| `wasm32-emscripten` (+ `-st` single-thread) | 2 | wasm repo | Headless-browser tests; for non-JS games only. |
| `wii-ppc`, `3ds-armv6k` | 2 | `wiistero-homebrew` | Built and released; the Dolphin/Azahar interop run is not yet in CI; hardware by checklist. |
| `vita-armv7`, `psp-mipsel`, `ps3-ppc64` | 3 initially | `wiistero-homebrew` | Planned; vitasdk, PSPSDK and PSL1GHT toolchains. The PSP has no Wi-Fi stack comparable to the others and the PS3's memory model is unusual: expect SPI work (single-thread mode, readiness hooks). |
| `freebsd-x64`, other POSIX | 3 | core/hosted | Community-maintained. |
| `switch-*`, `ps5-*`, `xbox-*`, other restricted | External | private repos | [5.5](#55-platforms-whose-code-cannot-be-public-nda-consoles). |

### 5.2 Hosted desktop (core): remaining work

The hosted module builds and is tested on Windows (MinGW) and Linux. Still to do:

* **Technology:** CMake ≥ 3.25 with presets; MSVC 2022 (`/MT` and `/MD` static-library flavors) and MinGW-w64 UCRT on
  Windows; Apple clang on macOS; GCC/clang on Linux. A single shared library `wiistero.dll/.so/.dylib` exposing **only the C ABI**
  (compiler-independent, the form engines want) plus static libs for C++ consumers.
* **Architecture handling:** the target is a compiler setting. Native runners where GitHub provides them
  (`ubuntu-24.04`, `ubuntu-24.04-arm`, `windows-latest`, `windows-11-arm`, `macos-15`, `macos-15-intel` **(verify
  availability and labels)**); the rest cross-compile (`zig cc` or distro cross toolchains inside containers) and test
  with `qemu-user` binfmt. macOS universal packs are assembled with `lipo`.
* **OS differences in `platforms/hosted/`:** today one file holds the Winsock and POSIX paths. Split it into `net_win32.cpp`,
  `net_posix.cpp`, `trust_win32.cpp` (CryptoAPI export of the ROOT store) and `trust_posix.cpp` (file locations, macOS via
  `SecTrustCopyAnchorCertificates` where available).
* **Distribution detail:** Linux packs are `manylinux`-style (built in an old-glibc image) and, optionally, fully static
  musl builds. Windows DLLs are unsigned in the pack; engines/games sign their own bundle. macOS dylibs use
  `@rpath` install names and ad-hoc signature, hardened-runtime compatible.

### 5.3 Mobile: Android and Apple

Both platforms live in one repository, `wiistero-mobile` (`platforms/android`, `platforms/apple-mobile`, shared `platforms/common`).
The suspend/resume and reconnect behaviour is written once there. A game that targets only one OS builds only that platform directory.

**Android (`platforms/android`)**

* Current NDK LTS **(verify at implementation time)** (pin; bump deliberately), API level 24 minimum; ABIs: arm64-v8a, armeabi-v7a, x86_64, x86.
* Platform module = `hosted-posix` + overrides: CA trust from `/apex/com.android.conscrypt/cacerts` (and `/system/etc/security/cacerts`
  fallback) read as a directory of PEM files; `Storage` via the app's files dir path passed in at init; JNI shim registers a
  `ConnectivityManager.NetworkCallback` so the core can treat a network change as a trigger to re-announce and re-establish
  peers (the SPI's `BACKGROUND_SUSPEND` / `network_changed` hooks, see [section 15](#15-suggested-changes-additional-ideas-worth-adding)).
* Output: AAR (`jniLibs/<abi>/libwiistero.so` + a tiny Kotlin facade) for Gradle consumers, and raw per-ABI packs for engines.

**Apple mobile (`platforms/apple-mobile`)**

* iOS 13+, tvOS 13+, visionOS 1+; built with Xcode toolchain files; output an **xcframework** (device + simulator slices) and
  static libraries (iOS and console-like targets forbid dynamic loading of arbitrary code; engines link statically).
* iOS does not expose the root store as a file: use the SPI `verify_certificate(chain)` callback implemented with
  `SecTrustEvaluateWithError`, instead of a CA bundle. This also gives system trust policies for free.
* Lifecycle: `UIApplication` background/foreground notifications call `wiistero_suspend()/wiistero_resume()`.

### 5.4 WebAssembly (`wiistero-platform-wasm`)

**Purpose and scope.** The WebAssembly target exists **only for games that are not JavaScript but run in a browser through
WASM**: for example the WebGL export of a Unity game (C# compiled through IL2CPP to WASM), a Godot web export, or a C/C++/Rust
game built with Emscripten. Those games cannot call Trystero, because Trystero is a JavaScript library. **Games written in
JavaScript or TypeScript, including HTML5 exports that are JavaScript (such as GameMaker's HTML5 target), should simply use
Trystero.** Wiistero therefore ships no npm package, no TypeScript API and no JavaScript fallback; the browser glue described
below is an internal part of the WASM pack, not a product for web developers.

WebAssembly has no raw sockets and no threads by default, so the WASM port is mostly *adapters*, which is why the SPI's
`native_ws`, `native_rtc`, `native_crypto` and `SINGLE_THREAD` groups exist.

| Concern | WASM implementation |
| --- | --- |
| Toolchain | Emscripten (emsdk pinned), `wasm32-emscripten`; two build flavors: **`-st`** single-threaded (works everywhere, no COOP/COEP headers) and **`-mt`** with pthreads (needs cross-origin isolation) — only `-st` is Tier 2 initially |
| Signaling WebSocket | `native_ws` → browser `WebSocket` via a small glue script (no TCP, no mbedTLS TLS) |
| WebRTC | `native_rtc` → browser `RTCPeerConnection` (`createDataChannel`, SDP, ICE) through the glue; libdatachannel is **not** compiled for WASM |
| Crypto | `native_crypto` for PBKDF2 and ECDSA via WebCrypto (async, matches the async-capable `CryptoProvider`); AES-GCM, SHA via WebCrypto; BIP-340 and anything WebCrypto lacks via the mbedTLS build compiled to wasm |
| Randomness / time | `crypto.getRandomValues`, `performance.now()` |
| Event loop | `PumpedExecutor`: `update()` called from the engine's frame loop |
| Distribution | A normal pack ([section 6](#6-packaging-and-distribution-of-pre-built-libraries)) for the target `wasm32-emscripten`: the `.wasm`/static library plus one small glue file (`wiistero_wasm_glue.js`) that the engine's web template or SDK plug-in includes (Unity `.jslib`, Godot web export template, Emscripten `--js-library`). Referenced by git URL + tag like any other platform |

**Emscripten version skew** is the main risk: a static library built with one emsdk may not link into an engine built with
another (Unity pins emsdk per editor version; Godot per release). Default for engines is therefore the **separate wasm module +
glue file** (immune to skew); the static-library flavor is an opt-in keyed by emsdk version
(`wasm32-emscripten-<emsdk>` target IDs).

**Interoperability.** A WASM game uses the browser's own WebRTC and WebSocket, so it must still pass the Trystero interop
scenarios ([3.6](#36-the-interoperability-contract)): a WASM game in one tab and a Trystero page in another must share a room.

### 5.5 Platforms whose code cannot be public (NDA consoles)

Nintendo Switch, PlayStation 5 and Xbox cannot have their SDK-dependent code in a public repository. The design makes the
public side **generic** and the private side **complete**. This is the same platform-module mechanism as every other
platform ([3.2](#32-platform-spi-and-platform-modules)); the only differences are repository visibility and distribution:

1. **Public contract only.** Core's public repositories contain: the Platform SPI (generic C), the conformance suite, the pack
   format and JSON schemas, and `wiistero-platform-template` (a skeleton with SPI stubs, CMake wiring and CI
   scaffolding; to be created). None of them mention console SDK names or APIs beyond reserved target ID prefixes. Core already
   contains no platform names, so no special scrubbing is needed.
2. **Private implementation.** The licensed developer (or a porting partner) creates a private repository from the template,
   implements the SPI with the console SDK (the private repo holds the whole platform module: SPI implementation,
   toolchain, dependency shims and patches), and builds with the same reusable workflow as public platforms (the
   `platform-build` workflow, to be created, [Appendix D](#appendix-d-workflow-sketches)) running on **self-hosted runners** that hold
   the SDK. Logs and artifacts stay private.
3. **Same pack format, private distribution.** The pack has the same layout and `wiistero-pack.json` (with
   `distribution: "restricted"`). It is published to a private channel: private GitHub Releases/Packages, an internal
   artifact store (Artifactory/S3 with signed URLs), or simply a team file share.
4. **Private git reference, no listing anywhere.** Existence of a console platform module can itself be confidential, and there
   is no registry that could leak it: the game references the private repository by its git URL and tag in its own
   `wiistero.toml` (which lives in the game's private repository), exactly like a public platform
   ([6.2](#62-referring-to-components-git-url--tag-no-registry)). Credentials come from the machine's normal git credential
   helper, an SSH key, or `GITHUB_TOKEN`/a token in `~/.wiistero/config.toml`, never from a committed file. Engine SDKs call the
   same resolver, so a game with access builds for the console with no extra steps; a game without access gets a clear message
   (`component 'switch' (git@…, tag v0.27.0r5) is not reachable with the current credentials; see docs/restricted-platforms.md`)
   instead of a silent build without networking.
5. **Engine plug-in points match the vendors' own NDA mechanisms.** Unreal: console code under `Platforms/<Name>/`
   platform-extension directories; Unity: console-specific UPM packages from a private scoped registry; Godot: console
   export templates link a *static* `libwiistero` and register classes through a custom module rather than loading a
   GDExtension dynamically; MonoGame: private NuGet feed per console platform module; GameMaker: extension files supplied by the console
   runtime packages.
6. **Core CI never touches restricted repos.** Core PRs do not trigger private builds (it would leak logs and require
   secrets); instead private repos run a **nightly canary against core `main`** and on every core release and report on their
   own side. Core maintainers get SPI-level assurance from the conformance suite and `platforms/null`.
7. **Licensing posture.** Core is MIT, which permits private proprietary combinations; the template includes a
   `LICENSE-NOTICE` listing third-party licenses (mbedTLS Apache-2.0; libdatachannel/libjuice MPL-2.0 with the patch series
   to publish if modified, usrsctp BSD) so private builds can comply without guesswork.

### 5.6 Community and third-party platforms

* **Anyone can publish a platform module.** Implement the SPI, use the reusable build workflow, publish a pack with a valid
  `wiistero-pack.json`, run the conformance suite and attach `conformance-report.json`. Push a version tag and the
  repository is immediately usable.
* **Discovery is by URL, not by listing.** There is nothing to register and no approval step: a game uses your platform by
  writing your repository URL and a tag into its `wiistero.toml` ([6.2](#62-referring-to-components-git-url--tag-no-registry)).
  If you want visibility, say so in your README and, optionally, send a PR adding a link to a plain, non-authoritative
  "Known platforms" page in core's docs; nothing in the tooling reads that page, so it can go stale without breaking anything.
* **Trust model.** There is no central trust list. The user's own `wiistero.toml` *is* the allow-list: only referenced
  repositories are ever contacted. On first use the resolver prints the repository, tag, resolved commit and the pack's
  attestation signer, and records them with the pack SHA-256 in `wiistero.lock`; later runs refuse any change.
  Provenance (Sigstore/GitHub artifact attestation) is verified against the *referenced repository itself* (the identity
  is derived from the URL, so no signer database is needed); non-GitHub hosts and private repositories can pin a signer key
  in `wiistero.toml` or rely on SHA-256 pinning alone.
* **Self-declared conformance.** A platform may state "conformant (SPI v1)" only by shipping a passing
  `conformance-report.json` produced by the suite at a given core version (attested together with the pack). The resolver
  displays it and checks it matches the pack's `spi_version`; no one certifies it centrally.
* Further candidate community targets, grouped by toolchain family (each family is one repository or one module set):
  **KallistiOS** (Dreamcast), and later GameCube, Wii U/`wut`, Switch homebrew/`libnx`, NDS (devkitPro, which could join
  `wiistero-homebrew`). Each family keeps its shared shims in its own `platforms/common/`; none of this appears in core.

### 5.7 Homebrew consoles: remaining work

Wii and 3DS are built and released together from `wiistero-homebrew`. Still to do:

* **Add PS Vita, PS3 and PSP** as modules in the same repository (new toolchain files and containers, per-module path filters in its `ci.yml`,
  their targets added to its `release.yml` matrix). Each needs: an SPI implementation, mbedTLS user config, POSIX shims for
  libjuice/usrsctp/libdatachannel where the SDK lacks them, a decision on threads (the PSP and PS3 may need the single-thread executor and the
  SPI `threads` group), and an emulator or hardware test path (Vita3K, PPSSPP, RPCS3 **(verify)**). Expect new SPI requirements; build the
  first of them as a stress test of the SPI before it is frozen ([13](#13-migration-plan-and-milestones), risks).
* **Emulator interop in CI.** Dolphin (Wii) and Azahar (3DS) runs of the interop scenarios are currently manual; put them in the homebrew
  workflows with the conformance suite ([11](#11-testing-strategy)).
* **Real-hardware verification** of the Wii and 3DS ports (release gate; checklist in the homebrew `docs/hardware-testing.md`).
* **Build tuning as pack variants.** `WIISTERO_3DS_THREAD_STACK_SIZE`, SOC buffer size and similar options become pack variants
  (`wiistero-<ver>-3ds-armv6k+<variant>`), with documented recipes; run-time knobs are exposed through an SPI `configure()` hook where
  possible so most users do not need a custom build.
* **Upstream the libdatachannel/libjuice patches** ([3.3](#33-third-party-dependency-handling)); move the rest to patch files.
* **Optional:** devkitPro `pacman` portlib packages (`wii-wiistero`, `3ds-wiistero`) as a convenience.

---

## 6. Packaging and distribution of pre-built libraries

### 6.1 The pack: remaining additions

Packs exist today (headers, static libraries in link order, `wiistero-config.cmake`, `wiistero.mk` for the 3DS, `LICENSE`, `NOTICE.txt`,
`wiistero-pack.json`, SHA-256 per file, [docs/packs.md](docs/packs.md)). Still to add:

```
├── include/wiistero/c/wiistero.h         the C header (with the C ABI)
├── lib/                                  shared lib + import lib for hosted C-ABI packs
├── wiistero.pc                           pkg-config
├── toolchain/                            (cross targets) toolchain file used to build it
├── licenses/                             third-party licenses; patch series for MPL files
├── meta/sbom.cdx.json                    CycloneDX SBOM
└── meta/conformance-report.json          result of the conformance suite for this build
```

and manifest fields `abi_version`, `features`, `conformance` (and `distribution: restricted` handling), plus a published
`wiistero-<ver>-<target>.sigstore.json` attestation bundle and variant builds (`+msvc-mt`, `+lite`, ...) as needed.

### 6.2 Referring to components: git URL + tag (no registry)

**Design decision: there is no registry, catalog or index to maintain.** Every component is identified by where its source lives and
which version tag is wanted. Today this is implemented in the CMake helper (`wiistero_use_prebuilt` with `GIT`, `TAG`, `SHA256`, `BASE_URL`,
`MODE source`; first-party defaults for core and `wiistero-homebrew`). Still to build is the file-based form, so one description drives
the CLI, the .NET resolver and the engine SDKs:

```toml
# wiistero.toml (committed in the game; engine SDKs read and write the same file)
[wiistero]
protocol = "trystero-0.27"             # wire protocol the game targets

[platform.windows-x64]                 # hosted targets default to the core repository
tag = "v0.27.0r5"

[platform.wii-ppc]
git = "https://github.com/<org>/wiistero-homebrew"
tag = "v0.27.0r5"

[platform.vita-armv7]                  # first-party homebrew family, or any third-party platform module referenced by its URL
git = "https://github.com/<org>/wiistero-homebrew"
tag = "v0.27.0r5-p2"

[platform.switch-aarch64]              # private/NDA: a private URL in the game's private repository
git = "git@github.com:studio/wiistero-switch.git"
tag = "v0.27.0r5"

[platform.linux-x64-gnu]               # a local checkout while developing a platform module
path = "../wiistero"
```

A **component reference** is: `git` (any URL `git` can reach, or `path` to a local checkout), `tag` (a release tag; if omitted
the resolver picks the newest *stable* tag for the declared protocol, `--pre` also allows `a|b|rc`), and optional `module`
(sub-path of the platform module inside a multi-platform repository), `mode` (`pack` = use the pre-built pack, the default;
`source` = build it from the tag), `base_url` (where release assets live for hosts that are not GitHub) and `signer` (an
expected signing identity or public key for hosts without GitHub attestations).

**Resolution algorithm** (the same code in the CLI, the CMake helper and the .NET resolver, specified by the JSON schemas
in core; the CMake helper already follows steps 1, 2, 4 and part of 3):

1. **Tag.** If `tag` is not given, run `git ls-remote --tags <git>`, keep tags matching the version grammar, and select by the ordering rule.
2. **Pack manifest.** Derive `<base>/<tag>/wiistero-<ver>-<target>.pack.json` from the convention (for GitHub URLs
   `https://github.com/<owner>/<repo>/releases/download/<tag>/…`; otherwise from `base_url`). One HTTPS GET.
3. **Self-description check.** The manifest declares `target`, `protocol`, `abi_version`, `spi_version`, `core_version`,
   `features`, `profile` and `distribution`. The resolver rejects a pack whose `target` or `protocol` differs from what the
   project asked for, or whose `abi_version` is not the one the engine binding/game requires (the helper checks only the target today).
   **Compatibility is carried by the pack itself, not by a central table.**
4. **Download and verify** the archive: SHA-256 from the manifest (and the lock file), then the provenance attestation
   ([6.5](#65-signing-and-provenance)) (attestation verification is not implemented yet).
5. **Place and lock.** Unpack into the cache or `vendor/wiistero/<target>/` and write the resolved commit, tag and hashes to
   `wiistero.lock` ([B.3](#b3-wiisterolock-committed-by-games)).

**`mode = "source"`** (CLI): clone the repository at the tag, read the `platform.toml` descriptor (at `module`), and configure the build.

### 6.3 Consumption methods still to build

Pack consumption through the CMake helper, `find_package`, `wiistero.mk` and the direct URL scheme works today
([docs/using.md](docs/using.md)). Still to build:

| # | Method | Who | Example |
| --- | --- | --- | --- |
| 1b | **CMake helper from the toml** | CMake projects | `wiistero_use_prebuilt(FROM_TOML wiistero.toml)` |
| 5 | **`wiistero` CLI** | Humans, CI, engine tooling | `wiistero add platform wii-ppc --git https://github.com/<org>/wiistero-homebrew --tag v0.27.0r5` (edits `wiistero.toml`), then `wiistero fetch` (every `[platform.*]` entry; `--pre` allows `a|b|rc`; with no `tag` the newest stable for the protocol is chosen) |
| 6 | **Package managers** | Desktop/mobile developers | vcpkg port and Conan recipe (hosted/mobile targets); devkitPro `pacman` portlib packages as a later convenience |
| 7 | **Engine packages** | Engine users | [section 8](#8-game-engine-sdks) |

Reproducibility: projects commit a `wiistero.lock` ([B.3](#b3-wiisterolock-committed-by-games)) that pins, per target, the
git URL, tag, resolved commit and pack SHA-256; the helper and CLI refuse a mismatch (including a tag that was moved to a
different commit). Updating is an explicit `wiistero update`. (Today the helper takes an optional `SHA256` argument instead.)

### 6.4 The `wiistero` CLI

* One static binary, written in **Go** (trivial cross-compilation, built-in HTTPS/JSON/archive/crypto, an official Sigstore
  verification library), shipped in core's release assets and via `go install`.
* Commands: `add platform` / `remove platform` (edit `wiistero.toml`), `resolve` (print what would be used), `fetch`
  (download + verify + unpack, or build in `source` mode), `verify` (hash + provenance), `lock`/`update`, `doctor`
  (diagnose toolchain/ABI mismatches), `version` (parse/compare/`--semver`), `new-platform` (scaffold from the template
  repository), `conformance` (run/collect the suite for a pack). There is no `registry` command because there is no registry.
* Everything the CLI does is also specified by the JSON schemas, so engine integrations that cannot run an executable
  (e.g. some store review constraints) can reimplement `resolve` in their own language; the core repo ships a
  .NET implementation (used by Unity/MonoGame) and a CMake implementation.

### 6.5 Signing and provenance

Every pack release is attested by the release workflows (`actions/attest-build-provenance`) and `SHA256SUMS` is published. Still to do:

* The resolver verifies the attestation against the **repository named in the component reference** (`owner/repo` from the URL), so no
  signer list needs to be maintained anywhere; a pack attested by a different repository is rejected.
* Hosts without GitHub attestations, and private/NDA repositories, use the owner's own signing key (minisign/cosign key
  pair); the public key is written next to the reference in `wiistero.toml` (`signer = "…"`). Without any signer, the lock
  file's commit + SHA-256 pinning (trust on first use, with a printed summary the first time) is the baseline.

---

## 7. GitHub Actions: CI, releases, cross-repo automation

CI path filtering with an aggregate `ci-required` check, the core and homebrew release workflows, `core-bump` and the core-to-homebrew
canary exist ([docs/ci.md](docs/ci.md)). What remains:

### 7.1 CI work still to do

* **Move the filters into a checked-in file** (`.github/ci-filters.yml`) read by `dorny/paths-filter` (pin the action by commit SHA), so
  `CODEOWNERS` and the filters share the same component boundaries; today they are inline in `ci.yml`.
* **More jobs in core:** `sanitizers` (ASan/UBSan/TSan, one target; triggered by `core` ∨ `hosted`), `perf-budget` (`core` ∨ `spi` ∨ `deps`),
  `docs`, the macOS and ARM hosted matrix ([5.1](#51-target-tiers)), and the ABI snapshot check next to the layering lint.
* **Jobs in homebrew:** conformance and Dolphin/Azahar interop for Wii/3DS, and a `wiistero.mk` consumer test; per-module jobs (with their own filters)
  for the PS Vita, PS3 and PSP when they are added. Wii tests run if and only if the Wii module, the shared layer it uses, or the core version
  (`core.lock`) changed, and likewise for every other module.
* **Dependency caching:** `actions/cache` for FetchContent dependencies (key: `deps.lock.json` hash + toolchain digest) and
  `ccache`/`sccache` for compile caches; prebuilt build containers.
* **Test tiers:**

| Tier | Trigger | Content |
| --- | --- | --- |
| PR | affected-only | Build, unit tests, golden fixtures, conformance, **short** interop (one Nostr + one MQTT scenario, both offer directions), perf-budget on deterministic metrics |
| Nightly | schedule | Full interop and robustness suites, public-relay scenarios, emulator suites (Dolphin/Azahar), sanitizers on all hosted targets, fuzzers (time-boxed), core `main` vs every platform repo (canaries) |
| Release | tag | Everything, plus pack builds for all targets, plus conformance reports, plus manual hardware checklist sign-off for console targets |

### 7.2 Release automation (core): remaining

The core `release.yml` validates the tag, builds the hosted packs, attests, and creates the GitHub release. Still to add:

1. Check that the release notes contain the "ABI/SPI unchanged or changed" statement, and run the release-tier test set ([3.5](#35-versioning)).
2. The full hosted matrix (static + shared, each profile variant), SBOM generation, conformance report per pack ([6.1](#61-the-pack-remaining-additions)).
3. Publish the `wiistero` CLI binaries, `WiisteroFetch.cmake` as a standalone asset, and a header-only SPI/ABI bundle.
4. **Engine SDK triggers**: first-party SDK repositories poll core's and `wiistero-homebrew`'s tags (or are dispatched like the first-party
   platform repos) and bump the component references in their own `wiistero.toml` ([section 8](#8-game-engine-sdks)).

### 7.3 Cross-repository automation

Push (a `repository_dispatch` to homebrew on release, needing a token) and pull (homebrew's scheduled `core-bump`) exist. Note that
homebrew's `release.yml` is now triggered **by hand** (publishing a release in that repository), not by the bump. Still to do:

* **Dispatch with a GitHub App token** (not a PAT) scoped to the first-party repositories, replacing `DOWNSTREAM_DISPATCH_TOKEN`.
* **Dependency-bot**: `core.lock` is also a Renovate/Dependabot-tracked file, so even a repo that disabled both mechanisms gets a normal
  bump PR.
* **Reusable workflows hosted in core**: `platform-build.yml` (called with `uses: <org>/wiistero/.github/workflows/platform-build.yml@v1`:
  inputs `core_version`, `target`, `container` (digest-pinned), `profile`, `variants`; steps: fetch core source by git URL + tag + checksum,
  restore dependency cache, configure with the toolchain, build, run `conformance`, optionally run the platform's emulator job, package a pack,
  attest, upload), `platform-bump.yml` (the pull-based auto-bump, [Appendix D](#appendix-d-workflow-sketches)) and a public `canary.yml`
  template. Today homebrew has its own copies. Private repos call a vendored *copy* of the workflow, because they cannot call into a public
  workflow with private runners' secrets.
* **Canary for more platforms**: when the core changes `core` or `spi`, core's `downstream-canary` jobs call the reusable `canary.yml` of
  **every** first-party platform repo (`wiistero-mobile`, WASM as they appear). They are *advisory* on PRs touching only low-risk paths and
  *required* for changes to the SPI, protocol or crypto. Third-party and private repos run the same `canary.yml` on their own schedule against
  core `main`.
* **Guarantee for first-party "main platforms".** For `wiistero-homebrew`, a published core release without matching packs within the target
  window (default 24 h) raises an alert (a scheduled job in core opens an issue), because lockstep availability is part of the contract with
  existing consumers. (With the explicit-release trigger this is a reminder to publish.)

### 7.4 Release channels: remaining

* **Nightly**: tag `v0.27.0-nightly.20261203` (outside the release grammar on purpose, so it is never auto-selected) built
  from core `main` by the nightly workflow, retained for 14 days, usable only by writing that exact tag in a component
  reference. Gives engine SDK authors and early adopters pre-release packs without cutting a release.
* **Version shorthand** such as `tag = "0.27"` is computed by the resolver (newest stable `0.27.0r*` from `git ls-remote`);
  no alias is published or maintained anywhere.

### 7.5 Workflow security: remaining

* Pin third-party actions by commit SHA (Dependabot updates them); today they use major versions.
* Fork PRs: `pull_request` only, no secrets; **never** `pull_request_target` with checkout of PR code.
* Self-hosted runners only in private repos, ephemeral, no persistent credentials.
* Reusable workflows are versioned (`@v1`); breaking changes ship as `@v2` so platform repos upgrade on their schedule.

### 7.6 Scheduled and maintenance workflows

| Workflow | Schedule | Purpose |
| --- | --- | --- |
| `nightly.yml` | daily | Full tests, sanitizers, fuzz smoke, canaries, nightly packs |
| `trystero-watch.yml` | daily | Query npm for new `trystero` / `@trystero-p2p/*` versions. On a new version: regenerate golden fixtures in a branch, run interop against the new packages, open an issue/PR with the diff of wire-relevant changes and the pass/fail matrix. Prevents silent protocol drift |
| `deps-watch` (Renovate/Dependabot) | weekly | mbedTLS, libdatachannel, GitHub Actions, npm test deps |
| `pack-verify.yml` (in each platform repo, from a reusable workflow in core) | weekly | Re-download the repository's own latest release assets and run `wiistero verify` (hash + attestation + manifest schema) to catch broken or deleted assets. Per-repo; there is no central list to scan |
| `perf-baseline.yml` | per release | Record size/heap/CPU metrics for each target into `perf/baselines/<target>.json` (see [section 10](#10-performance-guardrails-for-constrained-platforms)) |

---

## 8. Game engine SDKs

### 8.1 Common foundation: a stable C ABI

Every engine binds to **one** C ABI (`include/wiistero/c/wiistero.h`, implemented by the `wiistero_c` target). No engine
talks to the C++ API. Design rules (sketch in [Appendix C](#appendix-c-c-abi-and-platform-spi-sketches)):

| Rule | Reason |
| --- | --- |
| Opaque **32-bit handles** (index + generation) rather than pointers | Safe for managed runtimes/GC and IL2CPP; stale handle use returns an error instead of crashing |
| Functions return `wiistero_status`; `wiistero_last_error(handle, buf, cap)` gives a message; **no exceptions cross the boundary** (every export has a catch-all) | C#, GDScript, GML, Rust all handle int codes uniformly |
| **Poll-based events**: `wiistero_poll(client, events[], capacity, &count)` returns POD events (peer join/leave, message, progress, request, error, relay/connection state) whose borrowed pointers stay valid until the next `poll`/`update` | Callbacks from native code are hostile to IL2CPP (`MonoPInvokeCallback`), GameMaker (no callbacks), Godot/Unreal (must run on the game thread). A callback API is still offered for C/C++ users; callbacks fire only inside `wiistero_update()` |
| UTF-8 `(ptr, len)` strings, binary `(ptr, len)` payloads; **sized structs** (`struct_size` first) and `wiistero_has_feature()` | Forward-compatible extension without ABI breaks |
| **Caller-supplied allocator hook** (`wiistero_set_allocator`) | Lets engines route memory through their own allocators and profilers (Unreal `FMemory`, console budgets) |
| All API calls on the game thread; worker threads are internal (unchanged model) | Matches the existing contract; trivial to document |
| `wiistero_abi_version()` checked at load by every binding | Detects mismatched pack/binding pairs immediately with a readable error |

The C ABI is covered by an **ABI snapshot test** in CI and by a language-agnostic **binding conformance scenario**
(`tests/bindings/scenario.json`): two clients in one process join a room over the in-memory backend and a local relay,
exchange text/JSON/binary and a chunked transfer, request/response, and leave. Every engine binding's CI runs this same
scenario in its own language, so all bindings are proven behaviorally identical.

### 8.2 The auto-routing mechanism

"Build with the version of Wiistero that has the correct platform module" is solved once, in the **resolver**, and every engine
SDK embeds a thin adapter over it:

```
engine build target ──map──▶ Wiistero target ID ──resolve──▶ pack ──place──▶ engine's native-plugin location
 (BuildTarget, arch,          (windows-arm64, …)            (git URL + tag     (+ engine import settings:
  platform tags)                                             from wiistero.toml, platform, CPU, load mode)
                                                             wiistero.lock)
```

1. **Mapping table** per engine (below): engine platform + architecture + (for web) toolchain version → target ID.
2. **Resolution**: the project's `wiistero.toml` gives, per target ID, the **git URL and tag** of the component that provides
   it ([6.2](#62-referring-to-components-git-url--tag-no-registry)); the two first-party defaults (core for hosted targets,
   `wiistero-homebrew` for the console targets) apply when an entry has no `git`. The SDK's declared required **ABI version** (`abi: 1`,
   plus optionally a protocol such as `0.27`; never a Wiistero release number, because the `r<N>` counter carries no ABI
   meaning, see [3.5](#35-versioning)) is checked against the pack's own manifest, and `wiistero.lock` pins the exact commit
   and hashes. Without a tag the newest stable release for that protocol is selected.
3. **Placement**: the adapter unpacks/links the pack into the engine's expected folder with the right import settings and
   removes stale packs of other versions.
4. **Bundled vs fetched**: SDKs ship **first-party public packs bundled** (desktop, mobile, web) so a fresh install "just works"
   offline and in store-reviewed environments; packs for other targets (homebrew, third-party, restricted) are **fetched on
   demand** from their referenced git URL and tag at editor time / first build, never at game run time.
5. **Failure is loud**: if a build target has no reachable pack, the build fails naming the target ID, the git URL and tag it
   tried, and the next step (add a `[platform.<id>]` entry, check credentials). It never silently produces a build without
   networking.
6. **`wiistero.lock`** is committed with the game for reproducible builds (pins URL, tag, commit and SHA-256 per target).

Engine → target mapping:

| Engine setting | Target ID |
| --- | --- |
| Unity `StandaloneWindows64` (x64 / ARM64 architecture) | `windows-x64` / `windows-arm64` |
| Unity `StandaloneOSX` (Intel / Apple Silicon / Universal) | `macos-x64` / `macos-arm64` / `macos-universal` |
| Unity `StandaloneLinux64`, Android (ARMv7/ARM64/x86/x86_64), iOS (device/sim), WebGL | `linux-x64-gnu`, `android-*`, `ios-*`, `wasm32-emscripten` |
| Unity Switch / PS5 / Xbox | external: a private `git` URL + tag in `wiistero.toml`, e.g. `switch-aarch64` |
| Unreal `Target.Platform` = Win64 / Mac / Linux / LinuxArm64 / Android / IOS / TVOS | `windows-x64`, `macos-universal`, `linux-x64-gnu`, `linux-arm64-gnu`, `android-*`, `ios-*`, `tvos-*` |
| Unreal console platform | external; supplied via `Platforms/<Name>/` extension from a private git reference |
| Godot feature tags `windows`/`linuxbsd`/`macos`/`android`/`ios`/`web` × `x86_64`/`arm64`/`x86_32`/`arm32`/`wasm32` | corresponding target ID |
| GameMaker Windows / macOS / Ubuntu / Android / iOS | `windows-x64`, `macos-universal`, `linux-x64-gnu`, `android-*`, `ios-*` (GameMaker's HTML5 target is JavaScript: use Trystero there; no Wiistero target) |
| MonoGame runtime identifier `win-x64`, `win-arm64`, `osx-arm64`, `osx-x64`, `linux-x64`, `linux-arm64`, `android-*`, `ios-*` | corresponding target ID |

### 8.3 Per-engine design

| Engine | Binding technology | Packaging / delivery | Notes |
| --- | --- | --- | --- |
| **Unity** | C# `Wiistero.Managed` (from `wiistero-bindings-dotnet`, .NET Standard 2.1) with `[DllImport]` to `wiistero`, `"__Internal"` on iOS/WebGL/consoles (static linking); `[AOT.MonoPInvokeCallback]`-free thanks to polling. `WiisteroBehaviour` MonoBehaviour that calls `update()` in `Update()`; async/await and `UnityEvent` wrappers | UPM package `com.<org>.wiistero` (+ split native packages `…native.desktop`, `…native.mobile`, `…native.webgl`) with `.meta` plugin importer settings per platform/CPU; scoped registry or OpenUPM; later Asset Store | Editor script `IPreprocessBuildWithReport` runs the resolver for the active `BuildTarget`; WebGL uses a `.jslib` glue file + separate wasm module (avoids emsdk skew; WebGL is a WASM, not JavaScript, game); IL2CPP-safe (no generics over P/Invoke, blittable structs) |
| **Unreal** | UE plugin with a `ThirdParty` module: `Wiistero.Build.cs` selects libs by `Target.Platform`/architecture and links static libs; `UWiisteroSubsystem : UGameInstanceSubsystem` ticks `update()`; Blueprint nodes + delegates (`FOnWiisteroMessage`) generated for Actions | Plugin zip / Fab; engine-version matrix (5.3–5.x) CI-built | Console builds use UE's **platform extension** layout (`Platforms/<Name>/Plugins/Wiistero/`), keeping NDA code outside the public plugin; the `.uplugin` declares `PlatformAllowList` per module |
| **Godot 4** | **GDExtension** (godot-cpp) exposing `WiisteroClient`, `WiisteroRoom`, `WiisteroAction` as classes with signals (`peer_joined`, `message_received`) emitted from `update()` (called from `_process`); optional C# wrapper via the shared .NET binding | `.gdextension` file with `[libraries]` per `<platform>.<target>.<arch>`; AssetLib / GitHub release zip | Console/web exports that cannot load dynamic extensions link a static `libwiistero_godot.a` through a **custom-module** `SCsub` (same sources) |
| **GameMaker** | Extension with a deliberately narrow **GML facade** (`wiistero_gm.h`): only doubles and strings/buffer pointers (GameMaker's native FFI limits); all events returned through `wiistero_gm_poll()` as a JSON string consumed by wrapper scripts (`wiistero_*` GML functions, async-event style via `ds_map`) | `.yymps` local package; Marketplace; per-platform extension files (DLL/dylib/so/Android/iOS) | Native-only (no browser target by Wiistero: the HTML5 target is JavaScript, so those games use Trystero); consoles via runtime packages supplied by the platform holder |
| **MonoGame** | Shared `Wiistero.Managed` with `NativeLibrary.SetDllImportResolver` | NuGet: `Wiistero` (managed) + `Wiistero.Native.<rid>` packs placed in `runtimes/<rid>/native` so NuGet/MSBuild **automatically** picks the right native lib for the project's RID (this is the cleanest routing of all engines) | Console porting houses consume private NuGet feeds with the same package layout |
| **Later** | Defold (native extension, static libs per platform in `lib/<platform>`), Bevy/Rust (`wiistero-sys` + safe crate, `build.rs` uses the resolver), SDL3/raylib (plain C), LÖVE (LuaJIT FFI), Java/Kotlin (JNI/Panama), Python (`cffi`, for bots/headless peers); no Node/JavaScript binding (use Trystero) | — | Prioritize by demand |

### 8.4 SDK repo structure and testing

* Each `wiistero-sdk-<engine>` repo: `src/` (binding), `packs/` (bundled packs, populated by CI from the git-URL-plus-tag
  references in the SDK's own `wiistero.toml`, never committed), `samples/` (a minimal two-player room sample per engine), `tests/`, a `wiistero.lock`, and CI that (1) runs the
  binding conformance scenario headless (Unity batchmode, Godot `--headless`, UE automation, .NET test), (2) builds the sample
  for each *public* target on which the engine's CI can run.
* SDK releases are automated from polling the referenced repositories' tags: bump the references in `wiistero.toml` → run tests → publish package
  (UPM/NuGet/npm/Fab/Asset Library). Engine SDK versions are plain SemVer and **independent** of the Wiistero release version
  (which is mapped to SemVer only where an ecosystem forces it, [3.5](#35-versioning)); each SDK declares the ABI version and
  protocol it needs (`abi`, `protocol`).

---

## 9. Completing the Trystero protocol

Reference: Trystero 0.27.0 documentation (README, `docs/state.md`, `roles.md`, `scaling.md`, `media.md`, `signaling.md`) and
the published packages. As in the existing `docs/protocol/`, **the published packages are the source of truth for every
byte**: each feature starts with a *protocol audit document* (frames, signing rules, limits) and golden fixtures generated
from the real package, *before* implementation. The wire details below are expectations that the audit must confirm **(verify)**.

All features land behind the compile-time gates in [3.4](#34-feature-profiles-and-compile-time-gating) and are verified
by the same interop harness against unmodified Trystero.

### 9.1 What is missing today

| Area | Trystero 0.27.0 | Wiistero today |
| --- | --- | --- |
| Per-user state `makeUserState` | signed per-user slots, HLC timestamps, `maxBytes` (16 KiB default, ≤ 64 KiB), `validate`, late-joiner sync | not implemented (`@_state` frames ignored) |
| Shared room state `makeState` | last-writer-wins shared JSON, relayed to latecomers by other peers | not implemented |
| `roles()` | host/admin via self-certifying room IDs (`roomId~userId`), `grantRole/revokeRole/getRoles/onRoleChange`, `ban/unban/isBanned`, role-restricted state/actions | not implemented |
| `scale()` | multi-hop gossip overlay, `maxDirectPeers`, `getTopology()` | ignored; full mesh only |
| Media | `addStream/removeStream/onPeerStream`, `replaceTrack` | not implemented (`NO_MEDIA`) |
| Strategies | Nostr, MQTT, ws-relay, **Torrent, Supabase, Firebase**, custom (`createTopicStrategy`/`createStrategy`) | Nostr, MQTT and ws-relay; a game whose Trystero rooms run on Supabase, Firebase or Torrent cannot be joined by a Wiistero client |
| Subscription options | `on*(fn, {once, signal, replay})` | plain handlers |
| Misc API | `requestMany`, `identity:'none'`, `getRelaySockets`, `setRelayConnectivity`, `onError` code `banned`, `ActionError.kind` | partially (`Status.kind` covers most) |
| ICE restart / reconnect of an existing connection | not specified by Trystero | not performed (documented) |

### 9.2 Roadmap by wave (each wave is independently releasable)

**Wave A: API parity and the strategy plug-in interface** (low risk, high value). The ws-relay strategy is done (it is a `Relay`
subclass); what remains:
* **Two strategy shapes**, both in `wiistero_signaling` (L4), because Trystero itself has two
  (`createTopicStrategy` and the lower-level `createStrategy`):
  * `TopicStrategy`: pub/sub of `(topic, payload)` with hashed room/self topics, startup announce burst, 60 s heartbeat,
    `passive`, SDP encryption (Nostr, MQTT, ws-relay, Supabase, Firebase). Today's `Relay` class is the first implementation; the
    work is to expose it as a public, documented interface.
  * `OfferPoolStrategy`: exchanges **pre-generated SDP offers in bulk** through a tracker-style protocol (Torrent). It needs
    the room core to prepare several pending connections ahead of time, so it is accounted for in `maxPendingConnections`
    and in the perf gates.
* **Custom strategies** registered through C++ and the C ABI (the equivalent of `createTopicStrategy`: engines and game
  backends supply `subscribe/publish`), so a game with its own signaling backend does not need a core change.
* A reference **relay server** for ws-relay (single static binary, Docker image, Cloudflare Worker template) in a `wiistero-relay` repo
  ([section 15](#15-suggested-changes-additional-ideas-worth-adding)).
* Configuration surface: `SignalingStrategy` gains `Supabase`, `Firebase`, `Torrent` and `Custom`, and
  `WiisteroConfig` gains a `StrategyOptions` struct mirroring Trystero's `relayConfig` fields (`supabaseKey`, `firebasePath`,
  `firebaseAuth` token provider, `trackerUrls`, and so on). `Client::setStrategy(strategy, urls)` already switches backends at
  run time and keeps working.
* Subscription ergonomics (`replay`, `once`), `requestMany`, `identity: none`, `getRelaySockets`, `setRelayConnectivity`
  (pause/resume relays: valuable for mobile and consoles on sleep/resume), `banned` error code plumbing.

**Wave B: strategies used by existing Trystero games** (goal G10; **pulled forward so Wiistero clients can join rooms of games
that already use these strategies**, and run in parallel with Waves C-F)

Priority order is by how likely a shipped Trystero game is to use it, and each strategy ships only after its protocol audit,
golden fixtures and interop test ([3.6](#36-the-interoperability-contract)):

| Strategy | Trystero setup | Wiistero implementation notes (audit must confirm **(verify)**) |
| --- | --- | --- |
| **Supabase** (first) | `appId` = the Supabase project URL; `relayConfig.supabaseKey` = the anon public key | A Realtime (Phoenix channel) client over the existing WebSocket+TLS transport: join/heartbeat/broadcast frames, topic mapping, reconnect and re-subscribe. Config: project URL as `appId`, key in `StrategyOptions::supabaseKey`. Pure WebSocket, so it is cheap enough to include on constrained devices through a `lite+supabase` variant. |
| **Firebase** | `appId` = database URL; optional `firebasePath` (default `__trystero__`); `reannounceOnDisconnect: false` semantics because RTDB persists presence | An HTTPS REST + server-sent-events client for the Realtime Database (the project's TLS stack already exists); needs an HTTP/1.1 streaming reader and an auth-token provider callback in place of the JS `firebaseApp` object. Hosted/mobile/web profiles first; consoles by variant. |
| **Torrent** | `relayConfig.urls` of WebTorrent trackers (redundancy 3) | `OfferPoolStrategy` (Wave A): tracker WebSocket announce with bulk pre-generated offers. The heaviest on CPU and memory because many offers are prepared ahead, so it is gated (`full` profile, off for `lite` unless a variant asks for it) with a cap on pending offers. |

All of them keep the rest of the stack unchanged: after signaling, the WebRTC connection, handshake and actions are identical, so
a room can even mix peers that reach it through different relays only if they share the strategy, exactly as in Trystero
("rooms on different strategies never see each other", see `docs/protocol/compatibility.md`).

**Wave C: state (`makeUserState`, `makeState`)**
* Module `room/state` + `protocol/state_wire` behind `WIISTERO_FEATURE_STATE`.
* C++ API sketch:

```cpp
auto player = room->makeUserState("player", Json::object({{"hp", 100}}), {.maxBytes = 1024});
player.set(Json::object({{"hp", 90}}));            // local value updated synchronously, wire writes coalesced
player.onChange([](const Json& v, const StateChange& c) { /* c.userId, c.self, c.removed, c.prev */ });
for (auto& [userId, v] : player.getAll()) { /* … */ }
auto track = room->makeState("track", Json::object({{"paused", true}}));
```

* Data model: namespace → entries keyed by `userId`; Hybrid Logical Clock for ordering; signature over
  `(namespace, value, timestamp)`; late-joiner sync on peer activation; local validation hook; per-namespace and global caps
  (`ResourceLimits::maxStateBytes`).
* **Performance design** (see [section 10](#10-performance-guardrails-for-constrained-platforms)): signing/verification run on
  the worker thread (never the game thread) and use the fastest available primitive (evaluate enabling mbedTLS's p256m driver
  for P-256 on small CPUs); writes are coalesced with an adaptive minimum interval; a value received **directly** from its
  author over the already handshake-authenticated channel can skip re-verification (the channel authenticates the sender),
  while values relayed by third parties are always verified; signatures are lazily produced only if needed for relay **if the
  audit shows the wire permits it** (otherwise always signed, but off-thread).

**Wave D: roles and self-certifying rooms**
* `roles({selfAsAdmin})`, `roles({admins})`, grant/revoke, ban/unban, role-restricted actions/state, `roomId~userId` parsing
  and verification. Admin verification is chain-of-signatures: cache verified results per `(userId, roleSetVersion)` so cost is
  once per change, not per message.

**Wave E: `scale()`**: hosted/mobile/web only (compile-out elsewhere, documented). Console builds interoperate as **leaf**
peers (direct connections only) *if the audit shows leaf participation is wire-compatible*; otherwise they are documented as
unable to join scaled rooms. Implement `getTopology()`.

**Wave F: media**: optional `wiistero-media` module/repo: libdatachannel media + libsrtp enabled (`NO_MEDIA=OFF`), raw RTP track
API at the core (encoded packets in/out), codecs (Opus first, then VP8/H.264) via optional adapters and the engine's own
capture/playback. Not built for consoles. Engines expose it last (voice chat first).

### 9.3 Protocol maintenance

* `docs/protocol/compatibility.md` becomes generated from a machine-readable `compat.json` (feature → status → test that
  proves it), so the README table can never drift from reality.
* Unknown frames/features from newer peers are **ignored safely** (as today for `@_state`) and counted in a diagnostics counter
  rather than logged per frame.
* The `trystero-watch` workflow ([7.6](#76-scheduled-and-maintenance-workflows)) is the early-warning system for wire changes.

---

## 10. Performance guardrails for constrained platforms

Requirement: protocol additions must not drastically slow down the existing Wii/3DS builds. The plan is a set of design
rules **plus** automated gates, because rules alone erode.

### 10.1 Design rules

1. **`lite` profile = today's feature set.** Wii and 3DS packs default to `lite`. New features are off unless the game opts in
   by choosing a larger profile or enabling one gate. Compile-time exclusion means zero code size and zero static init cost.
2. **Lazy activation.** In builds that include a feature, nothing is allocated, scheduled or sent until the game calls it. No
   always-on timers, tickers or threads are added by any feature. No new background threads at all: features run on the
   existing worker (or in `update()` in single-thread mode).
3. **No hot-path indirection.** Frame encode/decode, JSON, handshake and AES-GCM remain direct calls. SPI/function-table calls
   occur only at I/O and clock boundaries (already syscall-dominated). Interfaces added to L1–L5 are used at connection/room
   granularity, not per message.
4. **Expensive crypto off the game thread, coalesced, cached.** ECDSA P-256 sign/verify and PBKDF2 run on the worker; state writes
   coalesce; verified-identity and verified-role results are cached; direct-from-authenticated-peer fast paths avoid redundant
   verification (when protocol-legal).
5. **Bounded memory.** Every new structure has a cap in `ResourceLimits` (state bytes, role cache entries, overlay routing table
   size) with defaults sized for the smallest supported target, raised per profile.
6. **Compiler/linker hygiene.** `-ffunction-sections -fdata-sections -Wl,--gc-sections`, `-Os` on consoles, evaluate LTO per
   toolchain (devkitPPC/devkitARM versions differ), evaluate `-fno-rtti` and exception cost on the console builds, avoid
   `iostream`, avoid `std::regex`, prefer fixed capacity/`reserve` on hot containers.
7. **Splitting translation units** so that unused features do not drag static initializers or large tables into links.

### 10.2 Automated gates

None of these gates exists yet (only the `wiistero_bench` microbenchmarks do, [docs/performance.md](docs/performance.md)).

| Metric | How measured | Where | Gate |
| --- | --- | --- | --- |
| **Binary size** (`.text` + `.rodata` of the static library, and of the linked example) for each console target | `size -A`/`nm --size-sort` in the platform repo's CI | every PR (deterministic) | `lite` ≤ baseline + 1 % (initial proposal; tuned after M0 measurements) |
| **Heap high-water mark** (per room with N peers, idle and under a scripted message load) | allocation-counting hook via `wiistero_set_allocator` on host; `--bench` heap figures in Dolphin/Azahar (existing `--bench` in the 3DS agent) | PR (host) / nightly (emulator) | ≤ baseline + 1 % per peer |
| **Allocation count** per `update()` tick in steady state | allocator hook | PR (host) | no increase |
| **CPU cost**: microbenchmarks for frame encode/decode, JSON, handshake crypto, state coalescing | custom benchmark executable on host; instruction-count based when available (`valgrind --tool=callgrind` or `perf stat`) to be noise-resistant | nightly | ≤ baseline + 3 % |
| **Connect-to-first-message latency**, handshake time | interop scenario timers | nightly (emulator: relative only; emulator time is not hardware time) | ≤ baseline + 5 % |
| **Real hardware runs** | existing hardware test kit, manual | before release | recorded in release notes |

Mechanics: baselines are committed (`perf/baselines/<target>.json`) and updated only by an explicit "update baseline" PR with a
justification label. The first milestone (M0) records baselines for the current Wii and 3DS builds **before any further refactor**, so
the restructuring itself is held to the same budget.

Because emulator timings do not represent real silicon, deterministic metrics (size, heap, allocation counts, instruction
counts on host) are the *gating* metrics; emulator and hardware timings are *tracked and reviewed*, not gated.

### 10.3 Core optimization backlog

Goal G12: make the shared core faster and lighter wherever it can be done safely, so every platform benefits (the Wii and 3DS
most, since they have the least headroom). Done so far: the idle `Engine::runOnce` pass (no per-pass allocations) and the PBKDF2 HMAC
midstate optimization (about 1.8x faster) ([docs/performance.md](docs/performance.md)). The rules for every remaining item:

* **Measure first.** An item starts with a benchmark or counter that shows the cost (microbenchmark on host, instruction counts,
  allocation counts, idle wake-ups), recorded against baselines. No benchmark, no optimization.
* **Wire bytes never change.** Golden fixtures stay byte-identical and the interop suite stays green
  ([3.6](#36-the-interoperability-contract)); public C++ API and C ABI are unchanged unless a separate, announced change says so.
* **Keep it only if it wins.** An item that does not beat noise on its target metric is reverted rather than kept as complexity.
* **Gated afterwards.** The improved numbers become the new committed baseline, so the gain cannot silently erode.

Candidates, ordered by expected value. "Observed" means seen in the current source; the rest are hypotheses that the
benchmark must confirm.

| # | Candidate | Where | Why / expected benefit | Notes |
| --- | --- | --- | --- | --- |
| O1 | **Event-driven wait instead of fixed polling.** The worker loop runs `runOnce(5)` repeatedly (`src/core/engine.cpp`), waking at least every 5 ms even when idle, and polls every relay and socket on each wake-up. Sleep until the earliest of: the next timer deadline, an incoming task, or socket readiness (`poll`/`select` through the platform SPI) | `Engine`, `WsClient`/`Relay` poll loop, SPI readiness hook | Largest idle CPU and battery win on every platform; fewer context switches on Wii/3DS and phones | Observed. Needs a readiness function in the SPI (optional, falls back to the current timed wait). The allocation-free idle pass is already done, so the remaining cost is the wake-ups themselves; a timer heap (instead of the linear partition) is the follow-up |
| O3 | **Cheaper event hand-off to the game thread.** Room events are `std::function` objects in a mutex-protected `std::deque` (`RoomShared`). Use a bounded SPSC ring of small POD events, drain in batches inside `update()`, keep the "never drop join/leave/error" rule | `RoomShared`, `Room::update()` | Fewer heap allocations and lock round-trips per received message; lower worst-case `update()` time | Observed structure; benefit to be measured |
| O4 | **Zero-copy payload paths.** Pass `ByteView`/spans through action decode, `Payload` and the C ABI event (borrowed pointers already planned) instead of copying text/bytes/JSON into each `Payload`; pool frame buffers for chunked sends | `protocol/action_wire`, `Payload`, `webrtc/peer` | Fewer allocations and memcpy per message and per 16/64 KiB chunk | Must keep the receive-limit accounting identical |
| O5 | **Leaner JSON on hot frames.** Parse signaling and action metadata in place without building a full DOM for fixed-shape messages; serialize with a reusable buffer | `utils/json.cpp`, `signaling/*`, handshake | Less CPU and heap for every signaling message and every metadata-carrying send | Keep the existing parser as the fallback for arbitrary user JSON |
| O6 | **Remaining PBKDF2 work.** The HMAC midstate optimization is done. Add the derived-key cache from [section 15](#15-suggested-changes-additional-ideas-worth-adding) (same password + room derived once) and make the derivation cancellable | `crypto/`, room join | Password-room joins on Wii/3DS and mobile are still the slowest operation | Output must match Trystero's bytes exactly (fixtures already cover it) |
| O7 | **Use the hardware the platform has.** Enable mbedTLS's AES/SHA acceleration where present (AES-NI on x86, ARMv8 crypto extensions on arm64: hosted, Android, Apple), evaluate the p256m driver for P-256 on small CPUs, and keep tuned portable C on ARMv6/PowerPC. Chosen per platform module through its mbedTLS config, never in core | platform modules' `deps/` | Faster handshakes, signing and bulk AES-GCM | Per-platform; verified against fixtures |
| O8 | **Cheaper WebSocket framing.** Word-wise masking, reuse of frame/send buffers, batched writes, and larger socket buffers where the platform allows | `signaling/ws_client.cpp` | Lower CPU per signaling message; fewer small allocations | Observed design (RFC 6455 framing in-house) |
| O9 | **Allocation hygiene.** `reserve()` on hot containers, small-buffer/flat containers for tiny maps (peers, actions), `string_view` for peer/user IDs instead of copies, avoid `std::function` where a function pointer plus context suffices | whole core | Lower heap churn and fragmentation on 64 MB-class devices | Guided by the allocation-count gate |
| O10 | **Build-level wins.** `-O2`/`-Os` per target, LTO and PGO for hosted packs, `--gc-sections`, split translation units so unused features drop out, optional unity builds in CI for speed | CMake, pack builds | Smaller/faster binaries; faster CI | LTO/PGO are decided per toolchain after measuring |
| O11 | **Connection-setup latency.** Start ICE gathering and DTLS earlier where Trystero's sequence allows it, trim the announce/offer round trips that are not part of the wire contract, reuse resolved relay addresses across reconnects | `core`, `webrtc`, `signaling` | Faster time to first message | Only if the observable wire exchange stays Trystero-compatible |

Sequencing: O1 first, then O3-O6; O7-O11 as measurements justify. They apply best after the layered restructuring (M1) and run in
parallel with the protocol waves, tracked as the **P-Opt** line in [section 13](#13-migration-plan-and-milestones).

---

## 11. Testing strategy

Existing: unit tests with golden fixtures, interop and robustness suites against unmodified Trystero (Nostr, MQTT, ws-relay), the hardware-test
rehearsal, and consumer tests for a source build, a staged pack and `WiisteroFetch.cmake`. Still to build:

| Layer | Test | Runs on | Notes |
| --- | --- | --- | --- |
| L0–L3 | **Fuzzers** on JSON, action frames, handshake, Nostr/MQTT/ws-relay parsers (libFuzzer; OSS-Fuzz integration later) | host, time-boxed nightly | The sans-I/O protocol layer makes these exhaustive and fast |
| L4–L5 | **In-memory simulation** (`platforms/null` + in-memory `RtcBackend` + in-process relay): N clients, deterministic clock/random, configurable latency/loss/partition/reordering | host, every affected PR | Enables room/state/roles/scale tests with no sockets, deterministic and fast; chaos scenarios replayable from a seed |
| SPI | **Platform conformance suite** (`tests/conformance`, a normal C++ program built per platform): non-blocking semantics, connect timeout, monotonic time, entropy sanity, thread/condvar (if provided), storage (if provided), TLS to a local server | every platform repo, on-device or emulator | Output `conformance-report.json` attached to the pack; the gate for tier assignment. Exposed as a reusable action |
| End to end | Interop on platforms via emulators/hardware orchestrator (`tests/hardware` in core, console apps in `wiistero-homebrew`), a real browser in the nightly job, public-relay scenarios nightly only | nightly; per platform | Dolphin/Azahar runs are manual today |
| C ABI / bindings | ABI snapshot; **binding conformance scenario** per language | core + each SDK repo | Same JSON scenario everywhere |
| Packaging | **Consumer tests** for the remaining methods: a plain Makefile (`wiistero.mk`), the CLI, and each engine package | release + nightly | The CMake, `find_package` and fetch-helper tests exist |
| Quality | ASan/UBSan, TSan, clang-tidy, include-what-you-use, ABI checks, CodeQL, `-Werror` for core | hosted | The layering lint already runs |

Test infrastructure lives in core and is reused by platform repos via a reusable action
(`<org>/wiistero/.github/actions/conformance@v1`) and an npm package for the interop orchestrator
(`@wiistero/interop-harness`), so platform repos do not copy the Node scenarios.

---

## 12. Documentation, governance, security, licensing

**Documentation.** Markdown guides exist in `docs/` ([using](docs/using.md), [packs](docs/packs.md), [platforms](docs/platforms.md),
[versioning](docs/versioning.md), [ci](docs/ci.md), [performance](docs/performance.md)). Still to do: a docs site (MkDocs Material or
Docusaurus; decide in M0) built from `docs/` in core and pulled from platform/SDK repos by submodule-free include of their `docs/` at build
time; deployed to GitHub Pages. Missing guides: *Restricted platforms (NDA workflow)*, *Writing an engine SDK*, *Protocol compatibility matrix*
(generated), *Migration from 0.27*, and a conformance guide for platform authors. Architecture Decision Records in `docs/adr/` (this
document's decision log is the seed). API reference via Doxygen (C++/C) and per-engine docs.

**Governance.** `CONTRIBUTING.md` (including "how to build only the platform you care about"), `CODEOWNERS` aligned with the CI
path filters (the same component boundaries own the same paths), `SECURITY.md` with a private disclosure channel and a
policy for the cryptographic code, `CODE_OF_CONDUCT.md`, a lightweight RFC process (`docs/rfcs/`) for SPI/ABI/pack-format
changes, Conventional Commits with `release-please` to generate changelogs and tags.

**Security.** Memory-safety tooling above; fuzzing of every parser that touches untrusted input (signaling, SDP, frames);
constant-time handling inherited from mbedTLS; reproducible builds where toolchains allow; signed provenance
([6.5](#65-signing-and-provenance)); dependency pinning and review; DoS limits (`ResourceLimits`) enforced and fuzz-checked;
log redaction by default (no SDP, IPs or keys in logs).

**Licensing.** Core MIT. Third-party: mbedTLS Apache-2.0, libdatachannel/libjuice MPL-2.0, usrsctp BSD, plog MIT.
MPL-2.0 obligation: modified files' source must be available; ship the patch series (as files, [3.3](#33-third-party-dependency-handling))
and `NOTICE` in each pack. SBOM per pack. Trystero is MIT (© Dan Motzenbecker); Wiistero stays an independent implementation containing no
Trystero code and states it is not affiliated. Engine stores (Asset Store, Fab) require third-party license listings; generated from the SBOM.

---

## 13. Migration plan and milestones

Principles: **measure first**, **refactor behind passing tests**, **keep every existing consumer building at each step**.
Milestones already delivered (packs and release automation, the platform-module mechanism and SPI v1, the homebrew extraction) are removed;
the remaining ones keep their original numbers.

| M | Name | Deliverables | Exit criteria |
| --- | --- | --- | --- |
| **M0** | Baselines and safety net | Perf baselines for Wii/3DS/desktop (size, heap, allocations, timings); ABI/API snapshot of the public headers; pinned actions; `deps.lock.json`; docs-site decision; ADR directory | Baselines committed; no code behavior change |
| **M1** | Decouple the core | Layered targets with explicit sources; `Executor`/`Clock`/`Random`/`Storage` extracted; `CryptoProvider` and `WebSocketTransport` seams (default implementations = today's code); `SignalingStrategy` interface; split `RoomCore`; patch series replaces the configure-time rewriting scripts; the remaining presets | All existing unit/interop/Wii/3DS CI green; perf-budget within gate; public C++ API unchanged |
| **M3** | SPI v2, C ABI v1, conformance, simulation | SPI additions ([3.2](#32-platform-spi-and-platform-modules)); `wiistero_c` with ABI snapshot; in-memory RTC + relay simulation; conformance suite and reusable action; binding scenario; `platform.toml` read by tooling | Hosted, Wii and 3DS reimplemented on SPI v2 (behavior-equal); conformance passes on all three |
| **M5** | External and restricted platforms | `wiistero` CLI (`add`/`resolve`/`fetch`/`verify`/`lock`/`update`/`doctor`), `wiistero.toml`/`wiistero.lock`/`platform.toml` schemas, `source` mode, provenance verification against the referenced repo, `wiistero-platform-template`, reusable `platform-build`/`platform-bump`/`canary` workflows in core, restricted-platform guide | A third-party repo and a private dummy repo, each referenced only by URL and tag in `wiistero.toml`, publish packs that the CLI and CMake helper resolve with nothing registered anywhere; the conformance report is shown by the resolver |
| **M5b** | More homebrew consoles | PS Vita, PS3 and PSP modules in `wiistero-homebrew` ([5.7](#57-homebrew-consoles-remaining-work)); emulator interop for all console modules in its CI | Each new module builds, passes conformance, and a pack is published |
| **M6** | Broader hosted + mobile | Hosted matrix (macOS, Windows ARM64/x86, Linux arm64/armv7/x86/riscv64/musl); `hosted-posix` target; the `wiistero-mobile` repo (Android and Apple mobile); shared-lib C-ABI packs | All Tier 1/2 targets from the table produce attested packs |
| **M7** | WebAssembly (non-JS games only) | `native_ws`/`native_rtc`/`native_crypto`/single-thread executor; the `wiistero-platform-wasm` pack with its glue file; headless-browser interop vs Trystero; a Unity WebGL sample | A WASM game tab ↔ a Trystero page in another tab ↔ a Wii (emulator) interoperate |
| **M8** | Engine SDKs, wave 1 | `Wiistero.Managed`; Unity UPM package + resolver hook; MonoGame NuGet; Godot GDExtension; samples; binding conformance in each | Fresh project in each engine builds for all public targets with zero manual native-library steps |
| **M9** | Engine SDKs, wave 2 | Unreal plugin; GameMaker extension; WebGL/web paths for engines; restricted-platform integration paths demonstrated with a mock restricted pack | Mock restricted pack consumed through each engine's private-package mechanism |
| **P-Opt** | Core optimization track ([10.3](#103-core-optimization-backlog)) | Benchmarks and counters first, then O1 and O3-O11 in the stated order, each with before/after numbers | Every merged optimization improves its target metric, leaves golden fixtures byte-identical and interop green, and updates the committed baseline |
| **P-A…P-F** | Protocol waves (section 9): remainder of A (strategy interfaces, custom strategies), **B strategies used by existing Trystero games (Supabase, Firebase, Torrent)**, C state, D roles, E scale, F media | Run **in parallel** with M5–M9 once M1 is done (Waves A and B first: they unblock games that already run on those strategies); each wave: audit doc → fixtures → implementation → interop → perf gate | Each wave passes interop against unmodified Trystero on its strategy/feature and the perf gate on `lite` builds |
| **M10** | Hardening and first stable | Fuzzing in CI, sanitizer matrix, API/ABI freeze (ABI version 1 declared stable), docs site complete, security policy | `v0.27.0r1` (the first stable release after the `a` series) released with all Tier 1/2 packs, attested and documented |

**Backward-compatibility commitments during migration**

* `wiistero::wiistero` target name, `WiisteroConfig`/`Client`/`Room`/`Action` API and `wiistero.mk` variable names
  (`WIISTERO_CXXFLAGS/LDFLAGS/LIBS`) stay stable through the first stable release series.
* Existing tags (including pre-release tags consumers pin today) remain valid; no force-pushes or history rewrites.
* New protocol features are off in `lite`; enabling them is always an explicit action.

**Risks and mitigations**

| Risk | Mitigation |
| --- | --- |
| Refactor regresses console performance or behavior | M0 baselines, perf gate, `lite` == today's feature set, emulator interop in CI at every step |
| SPI too narrow/wide for a future platform | Capability groups and sized structs; the Web, a Vita/PSP/PS3 module and an NDA-style mock platform are built **during** M3/M5 specifically to stress the SPI before the SPI is frozen (ABI/SPI version 1 declared stable at M10) |
| libdatachannel/libjuice upgrades break patch scripts | Patches in files, applied in CI on every bump; upstream fixes; platform-specific patches live with the platform |
| Cross-repo automation complexity | Pull-based polling as the default and a short first-party dispatch list; Renovate on `core.lock`; reusable workflows keep platform repos tiny; per-repo `pack-verify` job |
| Emscripten ABI skew | Separate wasm module + glue file by default |
| Maintenance load of many repos | Strict tiers, community ownership for Tier 3, canaries to detect breakage early, and most platform repos being ~20-line workflows over shared reusable workflows |
| Trystero wire changes | Protocol profiles, `trystero-watch`, golden fixtures |
| The `r<N>` counter hides API/ABI breaks (it is not SemVer) | Separate ABI and SPI integers recorded in every pack; mandatory "ABI/SPI unchanged/changed" line in release notes enforced by the release workflow; resolvers and engines select by ABI, not by release number; API snapshot test plus `API-BREAK` notes for C++ API changes |
| Tooling assumes SemVer (Renovate, release-please, NuGet/UPM/npm) | Documented lossless mapping (`0.27.0r5` → `0.27.5`, `0.27.0a3` → `0.27.0-alpha.3`), generated by the tooling; custom versioning regex for bots; only ecosystems that force SemVer see the mapped form |
| Restricted-platform leakage | Public repos only hold the generic SPI/template; private CI; private git references that appear only in the game's own repository (no public listing exists); legal review of the template text before publication |
| A referenced repository disappears, force-moves a tag or is compromised | `wiistero.lock` pins commit + SHA-256 (a moved tag is refused); packs are cached by hash in the project/CI cache; attestation is checked against the referenced repo; `mode = "source"` from a fork is a drop-in alternative since the reference is only a URL |

---

## 14. Decision log and open questions

### 14.1 Decisions (with alternatives considered)

Decisions that still guide pending work are kept; D7 (CI path filtering) was fully implemented and is removed.

| # | Decision | Rationale | Rejected alternatives |
| --- | --- | --- | --- |
| D1 | Keep C++17 core; add C ABI; no rewrite | Existing verified code (interop tests, emulator ports); libdatachannel is C++ | Rust rewrite (large risk, console toolchains uneven); per-language reimplementations (protocol drift) |
| D2 | Platform SPI is a **C function table** with capability groups; link-time **and** run-time registration | Toolchain/ABI independent; engines can supply networking; optional groups avoid forcing POSIX | C++ abstract classes (ABI/exception coupling, vtable layout across toolchains); preprocessor `#ifdef` per platform in core |
| D3 | Core contains exactly one real platform module (`hosted`) + a null/simulation backend, and **no reference to any other platform** | Stock compilers only; tests/fuzz/sanitizers run there; mobile reuse `hosted-posix`; "no platform names in core" is lint-enforced | Keeping Wii/3DS in core; one repo per desktop OS (needless fragmentation) |
| D4 | Platforms are separate repos publishing **packs**; every component is referenced by **git URL (or path) + tag**, resolved by a **resolver** that reads the pack's own manifest | Same flow for public, community and private; automatic selection; offline reproducibility via lock files; no central list to maintain | A registry/catalog + index (a database to keep current: rejected as too much upkeep); Git submodules in a super-repo (heavy, forces all toolchains); only source distribution (slow builds, consumer toolchain burden) |
| D5 | Distribution via each repository's own **GitHub Releases** (assets named by convention, so URLs derive from repo URL + tag); `git ls-remote --tags` for version discovery; no index, no Pages site | Simplest for consumers (HTTPS GET), no infra to run or keep in sync | A static registry index (Pages); npm/NuGet as the primary format (not natural for consoles); custom server (cost, uptime) |
| D6 | `wiistero` CLI in **Go**; schemas are normative; CMake and .NET resolvers also provided | Static cross-platform binary, sigstore verification library, easy contributor on-ramp | Python (runtime dependency), Rust (fine, but slower to onboard for this project), Node (runtime dependency) |
| D8 | Cross-repo automation = dispatch **and** polling **and** dependency-bot | Works for third-party/private repos without shared secrets | Dispatch only (misses forks/private); polling only (slow) |
| D9 | Poll-based C-ABI events; callbacks only inside `update()` | Works in IL2CPP, GameMaker, Godot, Unreal uniformly | Free-running callbacks from worker threads (thread-safety and IL2CPP problems) |
| D10 | The WASM target exists only for non-JavaScript games and uses browser WebRTC/WebSocket/WebCrypto through SPI `native_*` groups; wasm module + glue file by default; no JS/npm product | No attempt to run libdatachannel/TCP in a browser; avoids emsdk skew; JavaScript games already have Trystero | Compiling libdatachannel to wasm (no sockets/UDP in browsers); a Wiistero JS/TS library or JS fallback adapter over Trystero (duplicates Trystero and forks behavior) |
| D11 | Release versions are `<trystero-version><stage><N>`; ABI and SPI are separate integers; protocol profile is explicit metadata; SemVer mapping is generated only where an ecosystem requires it | The version says which wire protocol it speaks and which Wiistero revision of it; ABI/SPI compatibility is carried by dedicated numbers so the counter can change freely | Independent SemVer `1.x`; keeping `VERSION` = Trystero version only (cannot order Wiistero builds) |
| D12 | Feature profiles with compile-time gating; lazy activation; perf gates in CI | Protects constrained platforms while adding features | One feature set for all (size/CPU regressions); runtime-only flags (code still compiled in) |
| D13 | Restricted platforms: private repos, private distribution, referenced by a private git URL in the game's own `wiistero.toml`; public repos hold only the generic contract | Respects NDAs; existence of ports may itself be confidential, and with no registry nothing public can list them | Listing NDA targets in any public index; shipping stubs naming SDK APIs |
| D14 | Console platforms that share a repository's tooling and release flow stay **together** in one repository (`wiistero-homebrew`: Wii, 3DS and now PS Vita, PS3, PSP), built and consumed through packs referenced by git URL + tag; Android and Apple mobile are likewise **together** in one `wiistero-mobile` repository (never in homebrew); WebAssembly is its own repository because it needs a different runtime | One release workflow builds every target of a family; core stays free of platform references; each non-homebrew family has its own toolchain and CI | One repo per console (duplicates shared workflow); keeping consoles in core |
| D15 | Core never names a platform; every platform-specific file (SPI implementation, shims, patches, toolchain, tests) lives in a *platform module* | New platforms need zero core changes; NDA platforms need no core scrubbing | Platform `#ifdef`s and platform patches in core's CMake |
| D16 | **No registry.** Components are named by git URL + tag in `wiistero.toml`; the only built-in name→URL mapping is two first-party defaults in the CLI/CMake helper | The maintainer does not want a catalog to keep current; compatibility lives in each pack's manifest; trust is anchored in the project's own file and lock | Central `registry.json` + pack index (maintenance burden); a curated allow-list of "community" platforms (same burden, plus gatekeeping) |
| D17 | Homebrew packs are built and attached **only when a release is published by hand** in `wiistero-homebrew`; the `core-bump` PR only updates `core.lock` | Nothing is built or released without an explicit decision | Releasing automatically on every `VERSION`/`core.lock` push (surprising releases) |

### 14.2 Open questions (defaults chosen; confirm before M0)

1. **GitHub organization name/ownership** for the repos (today the repositories are under the user `faqro`; default: create org `wiistero`
   if the name is available). Needed for stable URLs in manifests.
2. **Minimum OS/compiler floors** (defaults: Windows 10, macOS 11, glibc 2.28, Android API 24, iOS 13, CMake 3.25, C++17).
3. **Which license-compatible engine stores** to publish on (default: GitHub releases + UPM/NuGet/AssetLib first,
   Fab/Asset Store/Marketplace after M9).
4. **Docs site engine** (default: MkDocs Material).
5. **Windows runtime flavor policy** for static libs (default: ship `/MT` and `/MD`; C ABI DLL for engines).
6. **Whether to publish devkitPro pacman portlib packages** (default: later, after packs are stable; requires devkitPro
   maintainers' acceptance).
7. **Whether `lite` should include `ws-relay`** (default: no; size). ws-relay is currently always compiled in (no profile gating exists yet);
   revisit with M0 size numbers.
8. **Initial perf budget percentages** (defaults in [10.2](#102-automated-gates); calibrate after M0).
9. **Release-counter cap for the SemVer mapping** (default: `N` < 1000 per protocol version, so `PATCH*1000+N` stays
   unambiguous; a protocol version reaching 1000 revisions would indicate the Trystero version should have moved on).
10. **Emulators for the PS Vita, PSP and PS3** in CI (Vita3K, PPSSPP, RPCS3 **(verify)**: headless operation and network support).

---

## 15. Suggested changes (additional ideas worth adding)

Ordered roughly by value-for-effort within each group. None are required by the sections above; each lists a rationale.

### Networking and gameplay

1. **Unreliable/unordered game channel (Wiistero extension).** All Trystero traffic uses one reliable ordered channel, which
   causes head-of-line blocking for real-time game state. Add an optional second SCTP channel configured
   `ordered=false, maxRetransmits=0`, negotiated through a capability flag in the handshake so stock Trystero peers never see
   it and fall back to the reliable path. **First verify** that the browser Trystero build tolerates (ignores) additional
   data channels on the same connection. Large win for action games. Per the interoperability contract
   ([3.6](#36-the-interoperability-contract)) this must be off by default, negotiated through something unmodified Trystero ignores,
   and covered by an interop test against Trystero before any profile enables it.
2. **Connection statistics and quality events.** `room.getStats(peerId)` (RTT, loss, throughput, selected candidate type
   host/srflx/relay), `onNetworkQuality`, and a debug overlay helper. Needed to tune games and to diagnose NAT problems.
3. **ICE restart, reconnect and lifecycle hooks.** `Client::suspend()/resume()`, `networkChanged()` for Wi-Fi switches, mobile
   handovers and console sleep; automatic re-announce and ICE restart for an established peer (documented gap today).
4. **Ephemeral TURN credential provider.** `IceConfig::credentialProvider` (async callback) so short-lived TURN credentials
   are fetched and refreshed before expiry, plus a reference serverless credential endpoint. Removes the need to hard-code
   credentials.
5. **Lobby and matchmaking helper module** (`wiistero-lobby`): short human-friendly room codes (important for consoles without
   keyboards), invite links/QR payloads, room listing through a dedicated "directory" room built on `makeUserState`, region
   preference. Optional and outside the protocol core.
6. **Topology helpers.** A host-forwarding (star) mode at application level and host migration helpers, to reduce per-peer
   CPU/bandwidth on constrained clients that currently run a full mesh.
7. **Payload helpers.** First-class MessagePack/CBOR and fixed-layout binary helpers alongside JSON; JSON parse/serialize cost
   matters on ARM11/PowerPC. Include delta-encoding/snapshot helpers.

### Operations and ecosystem

8. **`wiistero-relay`**: reference self-hostable signaling relay (ws-relay compatible, single static binary + Docker +
   serverless template) with rate limits and metrics; lets studios avoid depending on public Nostr/MQTT relays.
9. **Headless peer / dedicated server** (`wiistero-peer`): a CLI/daemon using the hosted backend for passive state backup, bots
   and load tests (mirrors Trystero's `passive` backup peers). Doubles as the soak-test driver.
10. **Observability.** Structured logs with per-subsystem levels, log redaction, trace hooks (Tracy/Perfetto), counters
    exported through the C ABI for engine profilers.
11. **Secure identity storage via the SPI** (Keychain, DPAPI/Credential Locker, Android Keystore, console save data) rather
    than a file path; identity export/import UX helpers (QR/short code) for moving an identity between devices.
12. **Faster crypto where it matters.** Evaluate mbedTLS's p256m driver for ECDSA P-256, assembly SHA-256 for ARMv6/PowerPC (PBKDF2
    at 600 000 iterations is the dominant cost of password rooms on constrained CPUs), progress/async PBKDF2, and an optional
    **derived-key cache** (in memory, optionally persisted via secure storage) so the same password+room is derived once.
    The concrete optimization items (O6, O7 and the rest) live in [10.3](#103-core-optimization-backlog).
13. **Simulation and chaos tooling for game developers.** Expose the in-memory network (latency/loss/jitter/partition) as a
    public test API so studios can unit-test netcode deterministically.
14. **Fuzzing and security reviews as release criteria**; a third-party review of the identity/handshake implementation before 1.0.

### Packaging and community

15. **Package-manager reach**: vcpkg port, Conan recipe, Homebrew formula for the CLI, Nix flake, and devkitPro portlib packages.
16. **Platform conformance badge** generated by each repository's own CI from the `conformance-report.json` it already ships
    (a README badge per repo, no central dashboard to maintain), so third-party ports are visibly self-reported.
17. **Samples gallery**: a minimal two-player demo per engine and per platform (the same game logic, many hosts), reused as the
    smoke test in SDK CI.
18. **RFC process and a public roadmap board** so contributors can claim platform and engine-SDK work without touching core.
19. **Language bindings beyond engines** built on the C ABI once demand appears: Rust (`wiistero-sys`), Python (`cffi`),
    Java/Kotlin (JNI/Panama), Go (cgo), Swift package.
20. **Energy/background policies for mobile and handhelds**: lower announce/heartbeat rates when backgrounded, release the
    relay sockets on suspend, restore on resume (pairs with `setRelayConnectivity`).

---

## Appendix A: target IDs

Format: `<os>-<arch>[-<abi>]`, lower-case, stable forever once published. Optional `+<variant>` suffix is part of the pack
name, not the target ID.

| Target ID | Toolchain/triple (informative) | Default source (overridable in `wiistero.toml`) |
| --- | --- | --- |
| `windows-x64`, `windows-arm64`, `windows-x86` | MSVC 2022 `x64/ARM64/Win32`, or MinGW-w64 UCRT | core |
| `macos-arm64`, `macos-x64`, `macos-universal` | Apple clang, `arm64-apple-macos11`, `x86_64-apple-macos11`, lipo | core |
| `linux-x64-gnu`, `linux-arm64-gnu`, `linux-armv7-gnueabihf`, `linux-x86-gnu`, `linux-riscv64-gnu` | GCC/clang in old-glibc container | core |
| `linux-x64-musl`, `linux-arm64-musl` | Alpine/musl static | core |
| `freebsd-x64` | clang | core (Tier 3) |
| `android-arm64-v8a`, `android-armeabi-v7a`, `android-x86_64`, `android-x86` | NDK clang | no default: explicit `git` (e.g. the `wiistero-mobile` repo) |
| `ios-arm64`, `ios-arm64-sim`, `ios-x64-sim`, `tvos-arm64`, `tvos-arm64-sim`, `visionos-arm64`, `maccatalyst-universal` | Xcode | no default: explicit `git` |
| `wasm32-emscripten` (`-st`, `-mt`), `wasm32-emscripten-<emsdk>` | Emscripten | no default: explicit `git` |
| `wii-ppc`, `3ds-armv6k` | devkitPPC / devkitARM | `wiistero-homebrew` |
| `vita-armv7`, `psp-mipsel`, `ps3-ppc64` (planned) | vitasdk, PSPSDK, PSL1GHT | `wiistero-homebrew` |
| `switch-aarch64`, `ps5-x64`, `xbox-gdk-x64` (reserved names; implementations private) | vendor SDKs | none: a private `git` URL |

Target IDs are just strings agreed between a game, an engine mapping and the pack's own manifest; a third-party platform
may introduce a new ID with no change to core or any list, as long as its pack declares it.

## Appendix B: file formats

The pack manifest (`wiistero-<ver>-<target>.pack.json`) is specified by `schemas/pack-manifest.schema.json`, and `core.lock` is a two-line
file (`git`, `tag`) read by wiistero-homebrew's CMake; both are implemented and not repeated here.

### B.2 `wiistero.toml` (written by the game) and `platform.toml` (written by a platform module)

`wiistero.toml` is the **only place that names components**; see [6.2](#62-referring-to-components-git-url--tag-no-registry)
for the fields and the resolution rules. Not implemented yet (the CMake helper takes the same fields as arguments).

```toml
[wiistero]
protocol = "trystero-0.27"
# allow_pre = false             # a/b/rc tags are ignored unless an exact tag is written or this is true

[platform.windows-x64]          # no `git`: defaults to the core repository
tag = "v0.27.0r5"

[platform.wii-ppc]              # no registry entry needed: the URL is the identity
git = "https://github.com/<org>/wiistero-homebrew"
tag = "v0.27.0r5"

[platform.3ds-armv6k]
git = "https://github.com/<org>/wiistero-homebrew"
tag = "v0.27.0r5"

[platform.vita-armv7]
git = "https://github.com/<org>/wiistero-homebrew"
tag = "v0.27.0r5-p2"
mode = "pack"                   # or "source" to build it from the tag
signer = "minisign:RWQ…"        # optional, for hosts without GitHub attestations
```

`platform.toml` sits at the root of a platform module and describes it to the generic descriptor reader and to the
reusable workflows (a minimal file exists today in `platforms/hosted` and `platforms/null`, read by nothing). It is not a catalog entry; it only
exists next to the code it describes.

```toml
id = "wii"
targets = ["wii-ppc"]
spi_version = 1
default_profile = "lite"
toolchain_file = "toolchain/WiiToolchain.cmake"
container = "ghcr.io/<org>/wiistero-build-wii@sha256:…"
```

`wiistero-homebrew` holds one `platform.toml` per module: one repository, one release workflow, several targets, all reachable with the
same `git` + `tag`.

### B.3 `wiistero.lock` (committed by games)

```toml
# Generated by `wiistero lock`. Do not edit.
[[pack]]
target = "windows-x64"
git = "https://github.com/<org>/wiistero"
tag = "v0.27.0r5"
commit = "…"
platform_patch = 0
url = "https://github.com/<org>/wiistero/releases/download/v0.27.0r5/wiistero-0.27.0r5-windows-x64.zip"
sha256 = "…"

[[pack]]
target = "wii-ppc"
git = "https://github.com/<org>/wiistero-homebrew"
tag = "v0.27.0r5-p2"          # a platform-only fix released as v0.27.0r5-p2
commit = "…"
platform_patch = 2
url = "https://github.com/<org>/wiistero-homebrew/releases/download/v0.27.0r5-p2/wiistero-0.27.0r5-p2-wii-ppc.tar.xz"
sha256 = "…"
```

Private references are recorded the same way; credentials are never written to the file.

## Appendix C: C ABI and platform SPI sketches

These sketches show the *shape* of the contracts; names and details are finalized in M3. (SPI v1 in `include/wiistero/spi/platform.h` is
the subset: `net_init`, `net_shutdown`, `tcp_connect`, `sock_send/recv/close`, `entropy`, `sleep_ms`, `ca_bundle_pem`, plus `wsp_core_random`.)

### C.1 C ABI (excerpt of `wiistero.h`)

```c
#define WIISTERO_ABI_VERSION 1
typedef uint32_t wiistero_handle;                    /* 0 = invalid; index + generation */
typedef struct { const char* ptr; uint32_t len; } wiistero_str;      /* UTF-8, not NUL-terminated */
typedef struct { const uint8_t* ptr; uint32_t len; } wiistero_bytes;

typedef enum { WIISTERO_OK = 0, WIISTERO_E_ARG = -1, WIISTERO_E_STATE = -2, WIISTERO_E_LIMIT = -3,
               WIISTERO_E_UNSUPPORTED = -4, WIISTERO_E_INTERNAL = -5 } wiistero_status;

uint32_t        wiistero_abi_version(void);
int32_t         wiistero_has_feature(const char* name);                 /* "state", "roles", "media", ... */
wiistero_status wiistero_set_allocator(const wiistero_allocator* a);    /* before any other call */

wiistero_status wiistero_client_create(const wiistero_config* cfg, wiistero_handle* out);   /* cfg->struct_size first */
wiistero_status wiistero_client_update(wiistero_handle client);          /* the only place work is delivered */
wiistero_status wiistero_room_join(wiistero_handle client, wiistero_str room_id, wiistero_handle* out);
wiistero_status wiistero_action_make(wiistero_handle room, wiistero_str name, wiistero_handle* out);
wiistero_status wiistero_action_send(wiistero_handle action, uint32_t kind, wiistero_bytes data,
                                     const wiistero_send_options* opts);

typedef struct {
  uint32_t struct_size; uint32_t type;               /* PEER_JOIN, PEER_LEAVE, MESSAGE, PROGRESS, REQUEST, ERROR, ... */
  wiistero_handle room, action;
  wiistero_str peer_id, user_id, metadata_json, message;
  uint32_t payload_kind; wiistero_bytes payload;     /* borrowed until the next poll/update */
  int32_t status;
} wiistero_event;
wiistero_status wiistero_poll(wiistero_handle client, wiistero_event* events, uint32_t capacity, uint32_t* count);
wiistero_status wiistero_last_error(wiistero_handle h, char* buf, uint32_t cap);
```

### C.2 Platform SPI (excerpt of the target `platform.h`)

```c
#define WSP_SPI_VERSION 2
enum { WSP_CAP_SINGLE_THREAD = 1u<<0, WSP_CAP_NO_IPV6 = 1u<<1, WSP_CAP_NATIVE_WS = 1u<<2,
       WSP_CAP_NATIVE_RTC = 1u<<3, WSP_CAP_NATIVE_CRYPTO = 1u<<4, WSP_CAP_SECURE_STORAGE = 1u<<5,
       WSP_CAP_BACKGROUND_SUSPEND = 1u<<6 };

typedef struct wsp_platform {
  uint32_t struct_size, spi_version; const char* name; uint64_t caps; void* user;

  /* core (required) */
  int      (*net_init)(void* u);
  void     (*net_shutdown)(void* u);
  uint64_t (*monotonic_ms)(void* u);
  int64_t  (*wall_time_ms)(void* u);
  size_t   (*entropy)(void* u, uint8_t* out, size_t len);
  void     (*sleep_ms)(void* u, uint32_t ms);
  void     (*log)(void* u, int level, const char* msg);

  /* tcp (required unless NATIVE_WS) */
  int      (*tcp_connect)(void* u, const char* host, uint16_t port, uint32_t timeout_ms, intptr_t* sock,
                          char* err, size_t err_cap);
  int      (*sock_send)(void* u, intptr_t sock, const uint8_t* data, size_t len);   /* >=0, WSP_WOULD_BLOCK, WSP_ERROR */
  int      (*sock_recv)(void* u, intptr_t sock, uint8_t* buf, size_t cap);
  void     (*sock_close)(void* u, intptr_t sock);

  /* optional groups: NULL = not provided */
  size_t   (*ca_bundle_pem)(void* u, char* out, size_t cap);
  int      (*verify_certificate)(void* u, const uint8_t* const* chain, const size_t* lens, size_t n, const char* host);
  int      (*storage_load)(void* u, const char* key, uint8_t* out, size_t cap, size_t* len);
  int      (*storage_save)(void* u, const char* key, const uint8_t* data, size_t len);
  const struct wsp_threads*     threads;
  const struct wsp_native_ws*   native_ws;
  const struct wsp_native_rtc*  native_rtc;
} wsp_platform;
```

## Appendix D: workflow sketches

Core `ci.yml`, homebrew's `release.yml`, `core-bump.yml` and the canary exist as real files ([docs/ci.md](docs/ci.md)). What remains is the
reusable pull-based bump that other platform repositories would call:

### D.3 A platform repo's auto-bump (pull-based fallback)

```yaml
name: core-bump
on:
  repository_dispatch: { types: [core-released] }
  schedule: [ { cron: '17 */6 * * *' } ]
  workflow_dispatch: {}
jobs:
  bump:
    uses: <org>/wiistero/.github/workflows/platform-bump.yml@v1   # checks releases API, updates core.lock, opens/merges PR
```

and the reusable `platform-build.yml` ([7.3](#73-cross-repository-automation)) that a repository with several modules calls once per
target from a matrix (inputs `target`, `module`, `container`, `core_lock`, `profile`, `run_emulator_tests`; permissions `contents: write`,
`id-token: write`, `attestations: write`).

## Appendix E: repositories of the Wiistero project

Names of every repository that is part of the Wiistero project after the rework (private or third-party platform repositories
are owned by their authors and are not part of this list).

Core and first-party platforms:

* wiistero
* wiistero-homebrew
* wiistero-mobile
* wiistero-platform-wasm
* wiistero-platform-template

Engine SDKs and bindings:

* wiistero-bindings-dotnet
* wiistero-sdk-unity
* wiistero-sdk-unreal
* wiistero-sdk-godot
* wiistero-sdk-gamemaker
* wiistero-sdk-monogame

Optional or later (created only if and when they are needed):

* wiistero-deps
* wiistero-relay
* wiistero-peer
* wiistero-lobby
* wiistero-media
* wiistero-sdk-defold
* wiistero-sys
