# Wiistero TODO

Everything in [DESIGNPLAN.md](DESIGNPLAN.md) that has not been implemented yet.

## Core architecture

- Split the library into one CMake target per layer (base, runtime, crypto, protocol, signaling, rtc, room, C++ API) with explicit source lists, so an upward include fails to compile
- Extend the layering lint to reject includes of an upper layer
- Extract `Executor`, `Clock`, `Random`, `Storage` and `Log` interfaces from the room core
- Add a `CryptoProvider` seam (sync and async operations) so PBKDF2/ECDSA can be offloaded or use platform-native crypto
- Add a `WebSocketTransport` seam so a platform's native WebSocket or certificate verification can replace the built-in TCP+TLS+framing
- Add a public `SignalingStrategy` interface that strategies depend on instead of the concrete relay class
- Split `RoomCore` into `PeerManager`, `SignalingCoordinator`, `ActionRouter` and optional feature modules, with `RoomShared` as its own unit
- Make the libdatachannel adapter optional (`WIISTERO_RTC_LIBDATACHANNEL`) and add an in-memory RTC backend for simulation
- Protocol profile objects (`protocol/profiles/trystero_0_27/…`) and `WiisteroConfig::protocolProfile`
- Header self-sufficiency test and an API/ABI snapshot test for the public headers
- Feature profiles (`lite`, `standard`, `full`) with compile-time gating options per strategy and feature
- `deps.lock.json` as the single dependency lock file, read by CMake and CI
- Replace the dependency patch-rewriting scripts with a patch series of files, and upstream the libdatachannel/libjuice fixes
- Optional dependency prebuilds (`wiistero-deps-<target>` packs)
- Support `find_package(MbedTLS)` / `find_package(LibDataChannel)` for vcpkg/Conan consumers
- Remaining presets: `hosted-asan`, `hosted-tsan`, `hosted-coverage`, `lint`, plus a devcontainer

## Platform SPI

- SPI v2: `monotonic_ms`, `wall_time_ms` and `log` in the core group
- `trust` group: `verify_certificate(chain)` callback
- `storage` group: secure named blobs for identity keys and caches
- `threads` group, and single-thread capability handling
- `native_ws`, `native_rtc` and `native_crypto` groups
- Define the `caps` bits (`SINGLE_THREAD`, `NO_IPV6`, `NO_UDP_SOCKETS`, `NATIVE_WS`, `NATIVE_RTC`, `SECURE_STORAGE`, `BACKGROUND_SUSPEND`, …)
- Readiness/poll callback so the worker can sleep until a socket is ready
- Capability-driven runtime composition at `Client::initialize()`
- Make tools and workflows read `platform.toml` (target IDs, toolchain, container, SPI version, profile, variants)
- Reimplement hosted, Wii and 3DS on SPI v2 and prove them behavior-equal

## C ABI and bindings

- C ABI (`wiistero.h`, `wiistero_c` target) with handles, status codes, poll-based events, sized structs, allocator hook and `wiistero_abi_version()`
- Custom signaling strategies through the C ABI
- ABI snapshot test and a language-agnostic binding conformance scenario (`tests/bindings/scenario.json`)
- `abi_version`, `features` and `conformance` fields in the pack manifest

## Platforms

- Windows ARM64 and x86, Linux arm64/armv7/x86/riscv64/musl hosted targets, with native runners or cross builds and `qemu-user` tests
- Hosted shared library exposing only the C ABI (`.dll`/`.so`/`.dylib`) plus static libraries
- MSVC `/MT` and `/MD` pack flavors
- Linux packs built in an old-glibc image, and optional static musl builds
- macOS dylib install names, ad-hoc signing and hardened-runtime compatibility
- Reusable `hosted-posix` CMake target
- Run the new macOS and UWP CI/release jobs for the first time, fix what breaks, then flip their README status to ✅
- `wiistero-mobile` repository: Android (NDK, JNI shim, AAR, CA directory trust, network-change hooks) and Apple mobile (iOS/tvOS/visionOS xcframework, Security.framework verification, lifecycle hooks)
- Shared mobile suspend/resume and reconnect logic
- `wiistero-platform-wasm`: Emscripten build, browser glue file, `native_ws`/`native_rtc`/`native_crypto`, single-thread executor, headless-browser interop
- `wiistero-platform-template` GitHub template repository for third-party and private platforms
- Restricted (NDA) platform workflow and documentation, with a mock restricted platform to prove it
- PS Vita, PS3 and PSP modules in `wiistero-homebrew`, with emulator test paths
- Dolphin/Azahar emulator interop in homebrew CI
- Wii/3DS build tuning as pack variants, with run-time knobs through an SPI `configure()` hook
- Optional devkitPro `pacman` portlib packages
- Platform build containers (`ghcr.io/<org>/wiistero-build-<platform>`) used by CI and developers

## Packaging and distribution

- Extra pack contents: C header, shared library, `wiistero.pc`, `toolchain/`, `licenses/`, CycloneDX SBOM, `conformance-report.json`
- Sigstore attestation bundle per pack, and build variants (`+msvc-mt`, `+lite`, …)
- `wiistero.toml` and `wiistero.lock` file formats with JSON schemas
- The full resolution algorithm (tag choice, manifest checks on ABI/protocol, SHA-256 and attestation verification, lock file)
- `mode = "source"` builds from a tag using `platform.toml`
- `wiistero_use_prebuilt(FROM_TOML …)` in the CMake helper
- `wiistero` CLI in Go: `add`, `remove`, `resolve`, `fetch`, `verify`, `lock`, `update`, `doctor`, `version`, `new-platform`, `conformance`
- .NET resolver for Unity and MonoGame
- Verify attestations against the repository named in the component reference, plus signer keys for non-GitHub and private repositories
- vcpkg port, Conan recipe, Homebrew formula for the CLI, Nix flake

## CI, releases and automation

- Move CI path filters into `.github/ci-filters.yml` and pin the filter action by commit SHA
- Core jobs: sanitizers (ASan/UBSan/TSan), perf-budget, docs, ABI snapshot check
- Homebrew jobs: conformance, emulator interop, `wiistero.mk` consumer test, per-module jobs and filters for PS Vita/PS3/PSP
- Dependency caching (`actions/cache`, ccache/sccache) and prebuilt build containers
- Test tiers: affected-only PR set, nightly full suites, release-tier set with hardware checklist
- Release workflow: require the "ABI/SPI unchanged or changed" statement in release notes
- Release workflow: full hosted matrix (static and shared, each profile), SBOM, conformance report per pack
- Release workflow: publish CLI binaries, a standalone `WiisteroFetch.cmake`, and a header-only SPI/ABI bundle
- Engine SDK repositories that poll and bump their component references
- Dispatch with a GitHub App token instead of `DOWNSTREAM_DISPATCH_TOKEN`
- Renovate/Dependabot tracking of `core.lock`
- Reusable workflows in core: `platform-build.yml` and `platform-bump.yml` (a bump that builds the platform before it merges, as homebrew's `core-bump` does)
- Alert when a core release has no matching homebrew packs after 24 hours
- Nightly pre-release tags (`v0.27.0-nightly.YYYYMMDD`) and the `tag = "0.27"` shorthand
- Workflow security: pin actions by SHA, fork-PR rules, ephemeral self-hosted runners only in private repos, versioned reusable workflows (`@v1`)
- Scheduled workflows: `nightly.yml`, `trystero-watch.yml`, `deps-watch`, `pack-verify.yml`, `perf-baseline.yml`
- Release tooling: Renovate custom versioning for `core.lock`/`wiistero.lock`, release-please or `scripts/bump_version.py`, and `wiistero version --semver`

## Game engine SDKs

- `wiistero-bindings-dotnet` (`Wiistero.Managed`)
- Unity UPM package with native packs and a build-time resolver hook (WebGL via `.jslib` and a separate wasm module)
- MonoGame NuGet packages with per-RID native packs
- Godot 4 GDExtension, plus a static custom-module path for consoles and web
- Unreal plugin with platform-extension layout
- GameMaker extension with a narrow GML facade
- Later engines: Defold, Bevy/Rust, SDL3/raylib, LÖVE, Java/Kotlin, Python
- Per-engine sample projects and binding conformance in each SDK's CI
- Engine-to-target mapping, bundled public packs, and loud failure when a pack is unreachable

## Trystero protocol

- Subscription ergonomics (`once`, `signal`, `replay`), `requestMany`, `identity: none`, `getRelaySockets`, `setRelayConnectivity`, `banned` error code
- `makeUserState` and `makeState` (HLC timestamps, signatures, late-joiner sync, caps)
- `roles()` with self-certifying room IDs (`roomId~userId`), grant/revoke, ban/unban, role-restricted actions and state
- `scale()` overlay routing and `getTopology()`, hosted/mobile/web only
- Media streams (`addStream`, tracks) as an optional module
- IPFS strategy (Trystero's package stops at 0.26.0 and needs libp2p; only if it returns)
- Reference ws-relay server (`wiistero-relay`: static binary, Docker image, Cloudflare Worker template)
- Generate `docs/protocol/compatibility.md` from a machine-readable `compat.json`
- Count ignored unknown frames in a diagnostics counter
- Multiple protocol profiles at once (for example when Trystero 0.28 ships)

## Performance

- Baselines for size, heap, allocations and timing on Wii, 3DS and desktop, before further refactors
- Automated gates: binary size, heap high-water mark, allocation count per tick, CPU microbenchmarks, connect latency
- O1 event-driven wait instead of 5 ms polling
- O3 cheaper event hand-off to the game thread
- O4 zero-copy payload paths
- O5 leaner JSON on hot frames
- O6 PBKDF2 derived-key cache and cancellable derivation
- O7 hardware crypto acceleration (AES-NI, ARMv8 crypto, p256m)
- O8 cheaper WebSocket framing
- O9 allocation hygiene
- O10 build-level wins (LTO/PGO, gc-sections, unity builds)
- O11 connection-setup latency

## Testing

- Fuzzers for JSON, action frames, handshake and the signaling parsers
- In-memory simulation (`platforms/null` plus in-memory RTC backend and relay) with latency/loss/partition and seeded chaos scenarios
- Platform conformance suite (`tests/conformance`) producing `conformance-report.json`, with a reusable action
- Reusable `@wiistero/interop-harness` npm package
- Real-browser interop in the nightly job
- CLI and engine-package consumer tests
- clang-tidy, include-what-you-use, CodeQL, `-Werror` for core
- Third-party security review of the identity and handshake code

## Documentation and governance

- Docs site (MkDocs Material) built from `docs/`, with Doxygen API reference
- Guides: restricted platforms, writing an engine SDK, generated compatibility matrix, migration from 0.27, platform conformance
- `docs/adr/` architecture decision records and `docs/rfcs/` process
- `CONTRIBUTING.md`, `CODEOWNERS`, `SECURITY.md`, `CODE_OF_CONDUCT.md`
- Conventional Commits with release-please changelogs
- Log redaction by default, reproducible builds where toolchains allow
- Resolve the open questions in the design plan (GitHub organization, OS/compiler floors, engine stores, docs engine, Windows runtime policy, `lite` contents, perf budgets, emulators for Vita/PSP/PS3)

## Suggested additions

- Optional unreliable/unordered game channel, negotiated invisibly to stock Trystero
- Connection statistics, quality events and a debug overlay helper
- `suspend()/resume()`, `networkChanged()` and ICE restart for existing peers
- Ephemeral TURN credential provider callback
- Lobby and matchmaking helper module with short room codes
- Host-forwarding (star) and host-migration helpers
- MessagePack/CBOR and binary payload helpers, delta/snapshot helpers
- Headless peer / dedicated server (`wiistero-peer`)
- Observability: structured logs, trace hooks, counters through the C ABI
- Secure identity storage through the SPI, and identity transfer helpers
- Public simulation/chaos API for game developers' netcode tests
- Platform conformance badges generated from each repo's own report
- Samples gallery with one two-player demo per engine and platform
- Public roadmap board
- Language bindings beyond engines (Rust, Python, Java/Kotlin, Go, Swift)
- Energy and background policies for mobile and handhelds
