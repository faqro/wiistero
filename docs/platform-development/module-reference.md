# The platform module build contract

A platform module is a directory the core's build includes. This page describes what it contains and the variables and hooks `platform.cmake` can use to describe the
platform to the build. For the code side, see [The Platform SPI](spi.md).

## Contents of a module

```
<module>/
    platform.cmake          describes the module to the build (below)
    platform.toml           descriptor for tools: name, SPI version, target IDs, runners
    platform_<name>.cpp     implements the SPI
    mbedtls_config.h        mbedTLS user config (optional; may #include WIISTERO_BASE_MBEDTLS_CONFIG)
    compat/ patches/ ...    shims and dependency patches (optional)
```

The smallest real example is [`platforms/null/`](../../platforms/null): a `platform.cmake` of ten lines, a `platform.toml` and one source file.

## platform.cmake

The core includes `platform.cmake`. Only the sources are required.

| Variable or function | |
| --- | --- |
| `WIISTERO_PLATFORM_SOURCES` | **required.** Sources compiled into `libwiistero.a` |
| `WIISTERO_PLATFORM_MBEDTLS_CONFIG` | the mbedTLS user config file (default: the core's base config, `cmake/wiistero_mbedtls_config.h`) |
| `WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH` | `PATCH_COMMAND` arguments for libdatachannel's `FetchContent`. Chain `WIISTERO_PORTABLE_PATCH_SCRIPT` (the core's platform-neutral fixes, `cmake/patches/libdatachannel_portable.cmake`) with your own |
| `WIISTERO_PLATFORM_PIC` | position-independent code on or off |
| `WIISTERO_PLATFORM_HOST_RUNNABLE` | `ON` if binaries run on the build machine: tests, the interop peer and the rehearsal agent are then built by default |
| `wiistero_platform_prepare_dependencies()` | runs **before** libdatachannel is fetched: set cache variables, include paths, probe results |
| `wiistero_platform_configure_dependencies()` | runs **after** it is available: adapt its targets |
| `wiistero_platform_configure(<target>)` | libraries, link options and definitions for the `wiistero` target |
| `WIISTERO_PLATFORM_PACK_TARGETS`, `_PACK_LINK_LIBRARIES`, `_PACK_LINK_OPTIONS`, `_PACK_COMPILE_DEFINITIONS`, `_PACK_FIND_DEPENDENCIES`, `_PACK_NOTICE` | what a pre-built pack must carry for a consumer: extra static libraries (placed right after the `wiistero` library), the platform libraries and `--wrap` options on the consumer's link line, definitions, `find_dependency` calls and extra `NOTICE.txt` lines ([Packs](../reference/packs.md)) |
| `wiistero_platform_configure_pack(<pack target> <stage dir>)` | add files to the pack (for example the 3DS `wiistero.mk`) |

Variables available to a module: `WIISTERO_CORE_DIR`, `WIISTERO_CORE_CMAKE_DIR`, `WIISTERO_PLATFORM_DIR`, `WIISTERO_PORTABLE_PATCH_SCRIPT`.

The core's `CMakeLists.txt` and `cmake/dependencies.cmake` contain **no platform conditionals**; everything platform specific is reached through these hooks. If you need a hook
that does not exist, that is a core change worth proposing.

```cmake
# a minimal platform.cmake
set(WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/platform_myplatform.cpp)
set(WIISTERO_PLATFORM_HOST_RUNNABLE OFF)                 # cross-compiled: do not build tests that cannot run here

set(WIISTERO_PLATFORM_PACK_LINK_LIBRARIES mysdk m)       # what a game must link, in order
set(WIISTERO_PLATFORM_PACK_LINK_OPTIONS "LINKER:--wrap=pthread_create")

function(wiistero_platform_configure target)
    target_link_libraries(${target} PUBLIC mysdk)
endfunction()
```

## platform.toml

A descriptor read by tools and CI (the build itself reads `platform.cmake`):

```toml
[platform]
name = "hosted"
description = "Windows, macOS, Linux and other POSIX hosts"
spi_version = 1
default_profile = "lite"

[[target]]
id = "linux-x64-gnu"
runner = "ubuntu-latest"
```

Each `[[target]]` lists a target ID the module builds, and the CI runner or container that builds it.

## A repository around the module

A platform *repository* wraps one or more modules with a top-level `CMakeLists.txt` that picks the module from the toolchain, adds the core at the version pinned in
`core.lock` (a git URL plus a tag), and defines examples and test apps. [wiistero-homebrew](https://github.com/faqro/wiistero-homebrew) and
[wiistero-mobile](https://github.com/faqro/wiistero-mobile) are the references; their `cmake/WiisteroCore.cmake` is the piece that finds the core
(`core.lock`, or `-DWIISTERO_CORE_DIR=<checkout>` for local development). See [Publishing a platform](publishing.md).

## Dependencies and patches

The core fetches mbedTLS and libdatachannel (with libjuice, usrsctp and plog) with `FetchContent`. Keep platform-specific patches, shims and mbedTLS settings **in the
module**. The core's own `cmake/patches/libdatachannel_portable.cmake` holds fixes that apply everywhere. If you need the same fix on several of your platforms, put it in a
shared directory of your repository (wiistero-homebrew's `platforms/common/` is an example).
