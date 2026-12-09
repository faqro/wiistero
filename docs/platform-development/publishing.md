# Publishing a platform

Once a platform module works, publish it so that games can use it as a **git URL plus a tag**. There is no registry and nothing to register with the core: a game names your repository and
a release tag, and the fetch helper derives the download URLs from them ([Installation](../getting-started/installation.md#1-pre-built-packs-recommended)).

This page describes what a platform repository contains and the release automation that [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) and
[wiistero-mobile](https://github.com/faqro/wiistero-mobile) use. Reuse their workflows as templates.

## What to publish

For every release, one **pack** per target ID, as GitHub release assets ([Packs](../reference/packs.md)):

| Asset | |
| --- | --- |
| `wiistero-<version>-<target>.tar.xz` (or `.zip` for Windows) | the pack |
| `wiistero-<version>-<target>.pack.json` | the manifest, standalone: metadata can be read without downloading the archive; it names the archive and its SHA-256 |
| `wiistero-<version>-<target>.sha256` | `<sha256>  <archive name>` |
| `SHA256SUMS` | all hashes of the release |

Optionally, convenience packaging for the platform's ecosystem: wiistero-mobile also publishes a Prefab `.aar` (Android) and `Wiistero.xcframework` (Apple).
Attach build provenance attestations (`actions/attest-build-provenance`) to every asset; users verify with `gh attestation verify <file> --repo <owner>/<repo>`.

Pick **target IDs** of the form `<os>-<arch>[-<abi>]`, lower case; they are stable once published and need no registration: a target ID is only a string agreed between a game and the pack's own
manifest. Examples: `vita-armv7`, `switch-aarch64`.

## Repository layout

```
CMakeLists.txt, cmake/WiisteroCore.cmake   picks the platform module from the toolchain, adds the core (core.lock or WIISTERO_CORE_DIR)
core.lock                                  the core version this repository builds against: git URL + tag
VERSION                                    this repository's release version (the core's, plus an optional -pK)
toolchains/                                toolchain files for your platform
platforms/<name>/                          the platform module(s)
examples/, tests/hardware/                 an example app and the hardware test app ([Testing](testing.md))
scripts/                                   helpers such as latest_core_tag.py
.github/workflows/                         ci.yml, build.yml, core-bump.yml, release.yml
```

`core.lock`:

```toml
git = "https://github.com/faqro/wiistero"
tag = "v0.27.0a7"
```

## Versioning

Your pack version equals the core version it was built against, so a game moves from one release to the next by changing a tag. A platform-only fix, without a new core release, is published as
`<core version>-p<K>` (for example `0.27.0a7-p1`): your `VERSION` file reads `0.27.0a7-p1` while `core.lock` still names the core tag `v0.27.0a7`. Ordering and rules:
[Versioning](../reference/versioning.md).

## Release automation

The first-party platform repositories use four workflows.

**`build.yml`** is reusable: it builds the library, the example and the hardware test app in a pinned toolchain container (for example `devkitpro/devkitppc` by digest, or the Android NDK on Linux
runners), stages the pack with `cmake --build <build> --target wiistero_pack`, and links a test game against the pack (the core's `tests/consumer-pack`) without compiling Wiistero.

**`ci.yml`** runs `build.yml`, **path-filtered** (`dorny/paths-filter`): a job runs only when something it depends on changed, so a documentation or single-platform change does not rebuild
everything. For example, wiistero-homebrew's Wii job runs for `platforms/wii/**`, the Wii toolchain and example, or anything shared (`platforms/common/**`, `cmake/**`, `CMakeLists.txt`,
`core.lock`, `VERSION`, `build.yml`). One aggregate job, `ci-required`, is the only status check to require in branch protection: it passes when every job that ran passed and ignores
skipped jobs.

**`core-bump.yml`** follows the core. It runs when the core dispatches a `core-release` event and on a schedule (it polls `git ls-remote` on the core, so it works without any token on the
core's side). When there is a newer core release than `core.lock` names, it pushes a branch that updates `core.lock` and `VERSION`, **builds all targets on that branch once**, and only if every
build passes opens a pull request and merges it. The core's own CI builds no platform, so this is where a core change first meets your platform. To try a core change earlier, build your repository
locally with `-DWIISTERO_CORE_DIR=<your core checkout>`.

**`release.yml`** runs **only when you publish a GitHub release** in your repository whose tag is `v<VERSION>` (pre-release for the `a`, `b` and `rc` stages), or by hand for an existing tag.
It checks that the tag matches `VERSION` and `core.lock`, builds all targets, creates the packs with the core's `scripts/make_pack.py` (core tooling at the pinned tag), attests them and attaches
them to your release. It never creates or edits a release itself.

```sh
python scripts/make_pack.py --stage <build>/pack/stage --target <id> --out dist --git <your repo url> --tag <tag> --commit <sha>
```

`make_pack.py` adds `wiistero-pack.json` (with the SHA-256 of every file), creates the archive, and writes the standalone manifest and checksum.

## One-time repository setup

* Allow Actions to create pull requests (Settings > Actions > General), or add a `BUMP_TOKEN` secret, so that `core-bump.yml` can open its pull request.
* Make `ci-required` the required check on `main`.
* Actions must be allowed to create releases and attestations (the default for public repositories).
* Workflows reference actions by major version (`actions/checkout@v4`); pin them by commit SHA with Dependabot or Renovate if you want immutable references.
* To be told immediately about core releases, the core repository's maintainers can dispatch `repository_dispatch` events to you (they need a fine-grained token). Without it, `core-bump.yml`
  finds new releases by polling.

## How the core releases

For context: pushing a tag `v<VERSION>` on the core runs its `release.yml`, which checks the tag against the `VERSION` file, builds the desktop packs (`windows-x64`, `linux-x64-gnu`,
`macos-arm64`, `macos-x64`, `macos-universal`) and the UWP packs (`windows-uwp-x64`, `windows-uwp-arm64`; the ARM64 one cannot hold the release back), runs the unit tests and a consumer link
test, attests the assets, creates the GitHub release (a pre-release for `a`, `b` and `rc` stages) with the packs, manifests, checksums and the source archive, and then tells the first-party
platform repositories. Published tags are immutable: a project pinned to a tag keeps working.

The core's CI is path-filtered the same way as yours: the layering lint, the desktop builds with unit and interop tests, the UWP build and the `null` platform each run only when relevant files change.

## Checklist for a new platform repository

1. A module that passes [the test ladder](testing.md) up to rung 3.
2. `CMakeLists.txt`, `cmake/WiisteroCore.cmake` and `core.lock`, building the library, a hardware test app and an example.
3. `build.yml`, `ci.yml`, `core-bump.yml` and `release.yml`, adapted from wiistero-homebrew.
4. A short `README.md` with the supported targets, a link to the Wiistero documentation and the license. Keep the documentation itself in one place: the core's [docs](../README.md)
   cover users and platform developers, so a platform repository needs only a short README. (If your platform's SDK is private, document it in your own private docs instead.)
5. A first pre-release tag (`v<core version>`, marked as a pre-release) so that a game can try `wiistero_use_prebuilt(TARGET <id> GIT <your repo> TAG <tag>)`.
6. The release gate on real hardware ([Testing](testing.md#rung-4-the-release-gate)) before you call the platform stable.
7. Open a pull request on the core to list your platform in the [support matrix](../platforms/README.md), if you want it listed. This is documentation only; nothing about your platform
   changes in the core.
