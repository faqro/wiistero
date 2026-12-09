# Platform module selection.
#
# Wiistero's core (src/core, crypto, protocol, signaling, webrtc, utils) is platform independent and names no platform.
# Everything that touches the operating system goes through the Platform SPI (include/wiistero/spi/platform.h),
# implemented by a *platform module*: a directory containing a platform.cmake (and normally a platform.toml descriptor).
#
# Which module is built is decided by the caller, never by the core:
#
#   (nothing)                                  the hosted module in platforms/hosted (Windows / Linux / macOS)
#   -DWIISTERO_PLATFORM=hosted|null            one of the modules shipped with the core (platforms/<name>)
#   -DWIISTERO_PLATFORM_MODULE_DIR=<dir>       a module from anywhere: another repository, a private checkout, a
#                                              submodule. <dir>/platform.cmake is included. The module name is
#                                              WIISTERO_PLATFORM, or the directory name when that is not set.
#
# A platform repository (for example wiistero-homebrew) normally does the latter from its own CMakeLists.txt and adds the
# core with add_subdirectory()/FetchContent. See docs/platform-development/README.md.
#
# platform.cmake describes the module to the build. It can set (everything but the sources is optional):
#
#   WIISTERO_PLATFORM_SOURCES                  Sources compiled into the wiistero library (required).
#   WIISTERO_PLATFORM_MBEDTLS_CONFIG           mbedTLS user config (default: cmake/wiistero_mbedtls_config.h). A module's
#                                              config can #include WIISTERO_BASE_MBEDTLS_CONFIG, the core's base config.
#   WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH     FetchContent PATCH_COMMAND arguments for libdatachannel. cmake/patches/
#                                              libdatachannel_portable.cmake (WIISTERO_PORTABLE_PATCH_SCRIPT) holds the
#                                              platform-neutral fixes; a module chains it with its own.
#   WIISTERO_PLATFORM_PIC                      Position-independent code (default ON).
#   WIISTERO_PLATFORM_HOST_RUNNABLE            ON if binaries run on the build machine, so unit tests, the interop peer and
#                                              the hardware-test rehearsal agent are built by default (hosted, null).
#   WIISTERO_PLATFORM_PACK_*                   What a pre-built pack must carry (see cmake/WiisteroPack.cmake), including extra\n#                                              NOTICE.txt lines (WIISTERO_PLATFORM_PACK_NOTICE) for what the module embeds.
#   wiistero_platform_prepare_dependencies()   Runs before libdatachannel is fetched (cache variables for its build).
#   wiistero_platform_configure_dependencies() Runs after libdatachannel is available (adapt its targets).
#   wiistero_platform_configure(<target>)      Links libraries / options / definitions onto the wiistero target.
#   wiistero_platform_configure_pack(<pack target> <stage dir>)   Adds platform files to the pack (see WiisteroPack.cmake).
#
# Variables available to modules: WIISTERO_CORE_DIR (root of the core), WIISTERO_CORE_CMAKE_DIR, WIISTERO_PLATFORM_DIR
# (the module's own directory).

set(WIISTERO_PLATFORM "" CACHE STRING "Platform module name: hosted, null, or the name of a WIISTERO_PLATFORM_MODULE_DIR")
set(WIISTERO_PLATFORM_MODULE_DIR "" CACHE PATH "Directory of an external platform module (contains platform.cmake)")

set(WIISTERO_CORE_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(WIISTERO_CORE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(WIISTERO_PORTABLE_PATCH_SCRIPT "${WIISTERO_CORE_CMAKE_DIR}/patches/libdatachannel_portable.cmake")

if(WIISTERO_PLATFORM_MODULE_DIR)
    get_filename_component(WIISTERO_PLATFORM_DIR "${WIISTERO_PLATFORM_MODULE_DIR}" ABSOLUTE)
    if(NOT WIISTERO_PLATFORM)
        get_filename_component(WIISTERO_PLATFORM "${WIISTERO_PLATFORM_DIR}" NAME)
    endif()
else()
    if(NOT WIISTERO_PLATFORM OR WIISTERO_PLATFORM STREQUAL "desktop")
        set(WIISTERO_PLATFORM "hosted") # "desktop" is the name this module had before 0.27.0a4
    endif()
    get_filename_component(WIISTERO_PLATFORM_DIR "${WIISTERO_CORE_DIR}/platforms/${WIISTERO_PLATFORM}" ABSOLUTE)
endif()
if(NOT EXISTS "${WIISTERO_PLATFORM_DIR}/platform.cmake")
    message(FATAL_ERROR "Wiistero platform module '${WIISTERO_PLATFORM}': ${WIISTERO_PLATFORM_DIR}/platform.cmake does "
                        "not exist. Use -DWIISTERO_PLATFORM=hosted|null, or -DWIISTERO_PLATFORM_MODULE_DIR=<module dir> "
                        "for a module from another repository (for example a console platform repository).")
endif()

set(WIISTERO_PLATFORM_SOURCES "")
set(WIISTERO_PLATFORM_MBEDTLS_CONFIG "${WIISTERO_CORE_CMAKE_DIR}/wiistero_mbedtls_config.h")
set(WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH "")
set(WIISTERO_PLATFORM_PIC ON)
set(WIISTERO_PLATFORM_HOST_RUNNABLE OFF)
set(WIISTERO_PLATFORM_PACK_FIND_DEPENDENCIES "")
set(WIISTERO_PLATFORM_PACK_TARGETS "")
set(WIISTERO_PLATFORM_PACK_LINK_LIBRARIES "")
set(WIISTERO_PLATFORM_PACK_LINK_OPTIONS "")
set(WIISTERO_PLATFORM_PACK_COMPILE_DEFINITIONS "")
set(WIISTERO_PLATFORM_PACK_NOTICE "")
include("${WIISTERO_PLATFORM_DIR}/platform.cmake")
if(NOT WIISTERO_PLATFORM_SOURCES)
    message(FATAL_ERROR "Wiistero platform module '${WIISTERO_PLATFORM}' does not define WIISTERO_PLATFORM_SOURCES")
endif()
message(STATUS "Wiistero platform module: ${WIISTERO_PLATFORM} (${WIISTERO_PLATFORM_DIR})")
