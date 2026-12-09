# Versioning

A Wiistero release is named after the Trystero wire protocol it speaks, followed by a stage letter and a counter:

**`<trystero-version><stage><N>`**, for example `0.27.0r5` (tag `v0.27.0r5`).

| Example | Reads as |
| --- | --- |
| `v0.27.0r5` | the 5th **release** (stable) of Wiistero that is compatible with Trystero `0.27.0` |
| `v0.27.0a4` | the 4th **alpha** for Trystero `0.27.0` (the first with platform modules and packs) |
| `v0.27.0b1`, `v0.27.0rc2` | beta / release-candidate builds |
| `v0.28.0r1` | the first stable Wiistero for Trystero `0.28.0` (the counter restarts for each protocol version) |

Rules:

* **Grammar** (one regular expression, shared by CMake, `scripts/wiistero_version.py`, the workflows and the fetch helper):
  `^(\d+\.\d+\.\d+)(a|b|rc|r)(\d+)(?:-p(\d+))?$`.
* **Ordering:** Trystero version numerically, then stage `a` < `b` < `rc` < `r`, then `N` numerically, then the platform patch `K`
  (absent = 0): `0.27.0a3 < 0.27.0b1 < 0.27.0rc1 < 0.27.0r1 < 0.27.0r5 < 0.27.0r5-p1 < 0.28.0a1`.
* **Pre-releases (`a`, `b`, `rc`) are never selected implicitly.** `wiistero_use_prebuilt()` without a `TAG` picks the newest *stable* tag;
  `PRE` opts in. Published tags are immutable, so a project pinned to `v0.27.0a3` keeps working.
* **Compatibility promise:** every `0.27.0<stage><N>` release speaks the Trystero 0.27.0 wire protocol and interoperates with every
  other `0.27.0` release and with Trystero 0.27.0 peers. The counter changes for *any* Wiistero change, so it carries **no API
  meaning on its own**; read the release notes. The Platform SPI has its own integer (`WSP_SPI_VERSION`, in `<wiistero/spi/platform.h>`,
  recorded in every pack manifest as `spi_version`), independent of the release version.
* **Platform patches:** a platform repository that must fix something without a new core release publishes `v0.27.0r5-p<K>`
  (K = 1, 2, ...). Its `VERSION` file then reads `0.27.0r5-p1` while `core.lock` still names the core tag `v0.27.0r5`.

## Where the version lives

* The `VERSION` file holds the full string (`0.27.0a4`). CMake parses it ([`cmake/WiisteroVersion.cmake`](../../cmake/WiisteroVersion.cmake))
  into `WIISTERO_VERSION_STRING`, `WIISTERO_PROTOCOL_VERSION` (`0.27.0`, also the numeric `project(VERSION)` since CMake rejects
  letters there), `WIISTERO_STAGE` and `WIISTERO_REVISION`.
* `<wiistero/version.hpp>` (generated, included by `<wiistero/wiistero.hpp>`) exposes `WIISTERO_VERSION_STRING`,
  `WIISTERO_PROTOCOL_VERSION`, `WIISTERO_STAGE`, `WIISTERO_REVISION`, `WIISTERO_PLATFORM_PATCH`, `WIISTERO_SPI_VERSION` and
  `WIISTERO_PLATFORM_NAME`. The older `WIISTERO_VERSION` / `WIISTERO_TRYSTERO_VERSION` macros are kept.
* A pack's `wiistero-config.cmake` sets `wiistero_VERSION_STRING`. `find_package(wiistero 0.27 CONFIG)` matches by the protocol version
  because CMake's `find_package` only accepts numeric versions.
* Tags are `v<version>` on the core repository. A tag push runs `release.yml`, which refuses a tag that differs from `VERSION`
  (`scripts/wiistero_version.py check-tag`). Pre-releases are published as GitHub pre-releases.

## Tooling

```sh
python scripts/wiistero_version.py parse 0.27.0r5              # fields as JSON
python scripts/wiistero_version.py compare 0.27.0a3 0.27.0r1   # -1, 0 or 1
python scripts/wiistero_version.py latest [--pre] v0.27.0a3 v0.27.0r1 ...   # newest tag (or read tags on stdin)
python scripts/wiistero_version.py semver 0.27.0r5             # 0.27.5, for ecosystems that require SemVer
```

SemVer mapping (lossless while the counter stays below 1000): stable `MAJOR.MINOR.PATCHrN` → `MAJOR.MINOR.(PATCH*1000+N)`
(`0.27.0r5` → `0.27.5`, `0.27.1r2` → `0.27.1002`); `a|b|rc` → a SemVer pre-release (`0.27.0a3` → `0.27.0-alpha.3`).
