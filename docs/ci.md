# CI and releases

## Path-filtered CI

Every workflow job runs only when something it depends on changed (`dorny/paths-filter`), so a documentation or
single-platform change does not rebuild everything. One aggregate job, `ci-required`, is the only status check to require in branch
protection: it passes when every job that ran passed and ignores jobs that were skipped.

### This repository (`.github/workflows/ci.yml`)

| Job | Runs when these change | What it does |
| --- | --- | --- |
| `layering` | core, platform modules, scripts, workflows | `scripts/check_layering.py` (no platform names / OS includes in the core), version-tool tests, `VERSION` grammar |
| `hosted` (Ubuntu, Windows, macOS arm64 / Intel / universal) | `src/`, `include/`, `cmake/`, `CMakeLists.txt`, `VERSION`, `tests/`, `platforms/hosted/` | build, unit tests, the hardware-test rehearsal, the pack (`wiistero_pack` + `make_pack.py`), a game linked against the pack |
| `hosted` interop step | protocol-relevant paths (`src/protocol`, `signaling`, `webrtc`, `core`, `crypto`, `tests/interop`, `tests/fixtures`) or `platforms/hosted/` | the interop and robustness suites against unmodified Trystero 0.27.0 |
| `uwp` (x64, ARM64) | core, `platforms/hosted/`, `platforms/uwp/`, `tests/consumer-uwp/` | builds the library in the UWP environment (`ilammy/msvc-dev-cmd` with `uwp: true`), the pack, and links an AppContainer DLL against it; nothing can run |
| `null-platform` | core or `platforms/null/` | build + unit tests with the `null` module: the core needs no real platform |
| `canary-homebrew` | files that platform modules build against (`src/`, `include/`, `cmake/`, `CMakeLists.txt`, `VERSION`) | builds the Wii and 3DS modules from wiistero-homebrew's `main` against the proposed core change (below) |
| `ci-required` | always | aggregates the above |

### wiistero-homebrew (`.github/workflows/ci.yml`)

| Job | Runs when these change |
| --- | --- |
| Wii | `platforms/wii/**`, the Wii toolchain files, the Wii example/test app and SD template, **or** anything shared (`platforms/common/**`, `cmake/**`, `CMakeLists.txt`, `core.lock`, `VERSION`, `build.yml`) |
| 3DS | `platforms/3ds/**`, the 3DS toolchain, the 3DS example/test app, **or** anything shared |

So the Wii build and tests do not run for a 3DS-only change, and neither runs for a docs change. Each runs `build.yml`, which builds the
library, example and hardware test app in the pinned devkitPro container, stages the pack, and links a test game against the pack
(`tests/consumer-pack` of the core) without compiling Wiistero.

## Releases and pre-built packs

**Core** (`release.yml`): push a tag `v<VERSION>`. The workflow checks the tag matches the `VERSION` file, builds the hosted packs
(`windows-x64`, `linux-x64-gnu`, `macos-arm64`, `macos-x64`, `macos-universal`) and the UWP packs (`windows-uwp-x64`, `windows-uwp-arm64`; the ARM64 one cannot hold the release back) in matrices, runs the unit tests and a consumer link test, attests the assets (build provenance),
creates the GitHub release (a pre-release for `a`/`b`/`rc` stages) with the packs, manifests, checksums and the source archive, and then
tells wiistero-homebrew (`repository_dispatch`, needs the `DOWNSTREAM_DISPATCH_TOKEN` secret; without it homebrew finds out by polling).

**wiistero-homebrew** (`release.yml`, `core-bump.yml`): the Wii and 3DS are built and released together, automatically:

1. `core-bump.yml` runs when the core dispatches `core-release` and every six hours (it polls `git ls-remote` on the core, so it works
   without any token on the core's side). When there is a newer core release than `core.lock` names, it opens a pull request that updates
   `core.lock` and `VERSION`, and enables auto-merge (needs *Allow auto-merge* and a branch protection rule requiring `ci-required`;
   optionally a `BUMP_TOKEN` secret so the PR triggers CI).
2. CI builds both consoles on that pull request. When it passes the PR merges. Nothing is released yet.
3. You publish a GitHub release in wiistero-homebrew whose tag is `v<VERSION>` (pre-release for a/b/rc). `release.yml` runs **only** on that
   event (or by hand for an existing tag): it checks the tag matches `VERSION` and `core.lock`, builds both targets (`build.yml`), creates the
   packs with the core's `scripts/make_pack.py` (core tooling at the pinned tag), attests them and attaches the packs for `wii-ppc` and
   `3ds-armv6k` to your release. It never creates or edits a release. Games reference the repository and tag.
4. A platform-only fix is released by setting `VERSION` to `<core version>-p<K>` (for example `0.27.0a4-p1`) and releasing that tag; `core.lock` keeps naming the core tag.

Because the console packs' version equals the core's, a game moves from one release to the next by changing a tag.

### Cross-repository canary

The core's `canary-homebrew` job calls `faqro/wiistero-homebrew/.github/workflows/canary.yml@main` (a reusable workflow in a public repository,
no token needed). It checks out homebrew's `main` and the core commit under test and builds both consoles with
`-DWIISTERO_CORE_DIR=<that checkout>`, so a core pull request that breaks the Wii or 3DS build fails before it merges. The same workflow can be
started by hand with a core repository and ref.

## One-time repository setup (for maintainers)

* wiistero: nothing besides optionally the `DOWNSTREAM_DISPATCH_TOKEN` secret (a fine-grained token that can dispatch events to wiistero-homebrew).
* wiistero-homebrew: enable *Allow auto-merge*; protect `main` with the required check `ci-required`; optionally add the `BUMP_TOKEN` secret.
* Both: Actions must be allowed to create releases and attestations (default for public repositories).
* Workflows reference actions by major version (`actions/checkout@v4`, ...); pin them by commit SHA with Dependabot/Renovate if you want immutable references.

## Other platform repositories

A platform repository for another toolchain follows the same pattern with a few workflow files: `build.yml` for its toolchain image,
`ci.yml` with its own path filters, `release.yml` that builds its targets and publishes packs with `scripts/make_pack.py`, and
`core-bump.yml` that follows the core. Reusing wiistero-homebrew's workflows as templates is the intended way.
