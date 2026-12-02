# Platform backend selection.
#
# Wiistero's core (src/core, crypto, protocol, signaling, webrtc, utils) is platform independent. Everything that
# touches the operating system goes through the interface in src/platform/platform.hpp, implemented once per
# backend in src/platform/<name>/:
#
#   desktop   Windows / Linux / macOS (POSIX sockets, Winsock)
#   wii       Nintendo Wii: devkitPPC + libogc            (cmake/WiiToolchain.cmake)
#   3ds       Nintendo 3DS: devkitARM + libctru           (cmake/3DSToolchain.cmake)
#
# The backend is chosen from the toolchain (WII, NINTENDO_3DS) or forced with -DWIISTERO_PLATFORM=<name>.
#
# Each backend directory contains a platform.cmake describing the backend to the build. It is included here and
# defines (everything but the sources is optional):
#
#   WIISTERO_PLATFORM_SOURCES                  Sources compiled into the wiistero library.
#   WIISTERO_PLATFORM_MBEDTLS_CONFIG           mbedTLS user config (default: cmake/wiistero_mbedtls_config.h).
#   WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH     FetchContent PATCH_COMMAND arguments for libdatachannel.
#   WIISTERO_PLATFORM_PIC                      Position-independent code (default ON; OFF for static 3dsx links).
#   wiistero_platform_prepare_dependencies()   Runs before libdatachannel is fetched (cache variables for its build).
#   wiistero_platform_configure_dependencies() Runs after libdatachannel is available (adapt its targets).
#   wiistero_platform_configure(<target>)      Links libraries / options / definitions onto the wiistero target.

if(NOT DEFINED WIISTERO_PLATFORM)
    if(WII OR NINTENDO_WII)
        set(WIISTERO_PLATFORM "wii")
    elseif(NINTENDO_3DS)
        set(WIISTERO_PLATFORM "3ds")
    else()
        set(WIISTERO_PLATFORM "desktop")
    endif()
endif()

set(WIISTERO_PLATFORM_DIR "${CMAKE_CURRENT_LIST_DIR}/../src/platform/${WIISTERO_PLATFORM}")
if(NOT EXISTS "${WIISTERO_PLATFORM_DIR}/platform.cmake")
    message(FATAL_ERROR "Unknown Wiistero platform '${WIISTERO_PLATFORM}': "
                        "${WIISTERO_PLATFORM_DIR}/platform.cmake does not exist")
endif()
get_filename_component(WIISTERO_PLATFORM_DIR "${WIISTERO_PLATFORM_DIR}" ABSOLUTE)

set(WIISTERO_PLATFORM_SOURCES "")
set(WIISTERO_PLATFORM_MBEDTLS_CONFIG "${CMAKE_CURRENT_LIST_DIR}/wiistero_mbedtls_config.h")
set(WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH "")
set(WIISTERO_PLATFORM_PIC ON)
include("${WIISTERO_PLATFORM_DIR}/platform.cmake")
if(NOT WIISTERO_PLATFORM_SOURCES)
    message(FATAL_ERROR "Wiistero platform '${WIISTERO_PLATFORM}' does not define WIISTERO_PLATFORM_SOURCES")
endif()
message(STATUS "Wiistero platform backend: ${WIISTERO_PLATFORM}")
