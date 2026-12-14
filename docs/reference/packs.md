# Packs: pre-built libraries

A **pack** is one target's complete Wiistero library for one release: the core, that target's platform module and the
dependencies (mbedTLS, libdatachannel with libjuice and usrsctp), built together with the target's toolchain. A game picks exactly
one pack per target. How to use one: [Installation](../getting-started/installation.md).

## Contents

```
wiistero-<version>-<target>.tar.xz            (.zip for windows-* targets; the file name is <version>-<target>[+<variant>])
├── wiistero-pack.json                        the manifest (below); also published standalone as wiistero-<version>-<target>.pack.json
├── include/wiistero/...                      public C++ headers, the Platform SPI (spi/), version.hpp
├── lib/                                      every static library, in link order (listed in the manifest and in the config file)
├── cmake/wiistero-config.cmake               find_package(wiistero CONFIG): exports wiistero::wiistero
├── cmake/wiistero-config-version.cmake
├── wiistero.mk                               (3ds-armv6k only) -I/-L/-l and --wrap flags for plain devkitARM Makefiles
├── LICENSE, NOTICE.txt                       licenses and what is linked
```

## Release assets

Named by convention, so every URL can be derived from a repository URL and a tag. No index is needed.

| Asset | Meaning |
| --- | --- |
| `wiistero-<version>-<target>.tar.xz` / `.zip` | the pack |
| `wiistero-<version>-<target>.pack.json` | the manifest, standalone: metadata can be read without downloading the archive; it names the archive and its SHA-256 |
| `wiistero-<version>-<target>.sha256` | `<sha256>  <archive name>` |
| `SHA256SUMS` | all hashes of the release |
| `wiistero-core-<version>-src.tar.gz` | (core only) the source at the tag |

Build provenance attestations (GitHub `actions/attest-build-provenance`) are attached to every asset by the release workflows; verify
with `gh attestation verify <file> --repo <owner>/<repo>`.

URLs: `https://github.com/<owner>/<repo>/releases/download/<tag>/<asset>`, for example
`https://github.com/faqro/wiistero/releases/download/v0.27.0a4/wiistero-0.27.0a4-windows-x64.pack.json`.

## Target IDs

Format `<os>-<arch>[-<abi>]`, lower case, stable once published. A target ID is only a string agreed between a game and the pack's
own manifest: a platform repository introduces its IDs without any change to the core or any list.

| Target ID | Published by | Platform module |
| --- | --- | --- |
| `windows-x64`, `linux-x64-gnu` | the core repository, every release | `hosted` |
| `macos-arm64`, `macos-x64`, `macos-universal` | the core repository, every release | `hosted` (deployment target 11.0) |
| `windows-uwp-x64`, `windows-uwp-arm64` | the core repository, every release | `uwp` (static libraries for the AppContainer; the ARM64 pack is best effort) |
| `wii-ppc`, `3ds-armv6k`, `wiiu-ppc`, `vita-armv7` | wiistero-homebrew, every core release | `wii`, `3ds`, `wiiu`, `vita` |
| `android-arm64-v8a`, `android-armeabi-v7a`, `android-x86_64`, `android-x86` | [wiistero-mobile](https://github.com/faqro/wiistero-mobile), every core release (plus a Prefab `.aar`) | `android` |
| `ios-arm64`, `ios-arm64-sim`, `ios-x64-sim` | wiistero-mobile, every core release (plus `Wiistero.xcframework`) | `apple-mobile` (the module reports `ios`; tvOS and visionOS ids exist but are experimental) |
| anything else (`vita-armv7`, a private console, ...) | the repository you name with `GIT` | any module implementing the Platform SPI |

More hosted targets (Windows ARM64/x86, Linux arm64/armv7/musl) need no new code (the hosted module is portable); they are
added to the release workflow's matrix as runners are available.

## The manifest

[`schemas/pack-manifest.schema.json`](../../schemas/pack-manifest.schema.json) is the JSON schema. The fields that matter:

```json
{
  "name": "wiistero",
  "version": "0.27.0a4",              "platform_patch": 0,
  "target": "wii-ppc",                "variant": "",
  "core_version": "0.27.0a4",
  "source": {"git": "https://github.com/faqro/wiistero-homebrew", "tag": "v0.27.0a4", "commit": "<sha>", "module": "platforms/wii"},
  "archive": {"name": "wiistero-0.27.0a4-wii-ppc.tar.xz", "sha256": "<sha256>"},
  "spi_version": 1,                   "protocol": "trystero-0.27",
  "platform": "wii",                  "profile": "lite",
  "distribution": "public",
  "toolchain": {"compiler": "devkitPPC 16.2.0 (devkitpro/devkitppc)"},
  "dependencies": [{"name": "mbedtls", "version": "3.6.4"}, {"name": "libdatachannel", "version": "v0.25.0"}],
  "link": {"include_dirs": ["include"], "libs": ["lib/libwiistero.a", "..."], "system_libs": ["ogc", "m"],
           "ld_flags": ["LINKER:--wrap=pthread_create"], "defines": ["WIISTERO_PLATFORM_WII=1"]},
  "files": {"lib/libwiistero.a": "sha256:<hash>"},
  "provenance": {"repo": "faqro/wiistero-homebrew", "workflow": ".github/workflows/release.yml", "commit": "<sha>"}
}
```

**Compatibility is carried by the pack itself**, not by a central table: a resolver rejects a pack whose `target` or `protocol` is not what
the project asked for, or whose `spi_version` it does not support. The `archive.sha256` is what a lock file records; the resolver
(`WiisteroFetch.cmake`) refuses a tag whose hash changed.

## How a pack is built

1. `cmake --build <build> --target wiistero_pack` (defined in [`cmake/WiisteroPack.cmake`](../../cmake/WiisteroPack.cmake)) stages
   `include/`, `lib/`, `cmake/`, `LICENSE`, `NOTICE.txt` and whatever the platform module adds (`wiistero_platform_configure_pack()`) in
   `<build>/pack/stage`. The static libraries and their order are discovered from the CMake targets, so a dependency bump cannot make the
   pack drift from the build.
2. `scripts/make_pack.py --stage ... --target <id> --git <url> --tag <tag> --commit <sha>` adds `wiistero-pack.json` (with the SHA-256
   of every file), creates the archive and the standalone manifest and checksum.
3. The repository's `release.yml` attests and publishes the assets. See [Publishing a platform](../platform-development/publishing.md).

A platform module tells the pack what a consumer needs through variables in its `platform.cmake`:
`WIISTERO_PLATFORM_PACK_TARGETS` (extra static libraries), `_LINK_LIBRARIES`, `_LINK_OPTIONS`, `_COMPILE_DEFINITIONS`,
`_FIND_DEPENDENCIES` ([platform module reference](../platform-development/module-reference.md)).

## Variants and platform patches

* `+<variant>` suffix (`wiistero-0.27.0a4-windows-x64+msvc-mt`) for builds that differ in flavor; the default pack has no suffix.
* A platform-only fix is released as `v0.27.0r5-p1` by the platform repository (ordering and rules: [versioning.md](versioning.md)).
