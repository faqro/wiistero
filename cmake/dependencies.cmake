# Wiistero third-party dependency resolution.
#
# Pinned versions (override with -D<NAME>_TAG=...):
#   mbedTLS         - the single cryptography/TLS implementation used by Wiistero AND libdatachannel
#   libdatachannel  - WebRTC engine (bundles libjuice for ICE and usrsctp for SCTP as submodules)
#
# Consumers that already provide these targets can set WIISTERO_FETCH_DEPS=OFF.

include(FetchContent)

set(WIISTERO_MBEDTLS_VERSION "3.6.4" CACHE STRING "mbedTLS release version")
set(WIISTERO_LIBDATACHANNEL_TAG "v0.25.0" CACHE STRING "libdatachannel release tag")

if(NOT WIISTERO_FETCH_DEPS)
    return()
endif()

# ---------------------------------------------------------------- mbedTLS
if(NOT TARGET mbedcrypto)
    if(WII)
        set(WIISTERO_MBEDTLS_USER_CONFIG "${CMAKE_CURRENT_LIST_DIR}/wiistero_mbedtls_config_wii.h")
        include_directories(${CMAKE_CURRENT_LIST_DIR})
    else()
        set(WIISTERO_MBEDTLS_USER_CONFIG "${CMAKE_CURRENT_LIST_DIR}/wiistero_mbedtls_config.h")
    endif()
    add_compile_definitions("MBEDTLS_USER_CONFIG_FILE=\"${WIISTERO_MBEDTLS_USER_CONFIG}\"")
    set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
    set(GEN_FILES OFF CACHE BOOL "" FORCE)
    set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
    set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
    set(INSTALL_MBEDTLS_HEADERS OFF CACHE BOOL "" FORCE)
    # The release tarball (unlike a git checkout) already contains the "framework" submodule.
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
        set(WIISTERO_EXTRACT_TS DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    else()
        set(WIISTERO_EXTRACT_TS "")
    endif()
    FetchContent_Declare(mbedtls
        URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${WIISTERO_MBEDTLS_VERSION}/mbedtls-${WIISTERO_MBEDTLS_VERSION}.tar.bz2
        ${WIISTERO_EXTRACT_TS})
    FetchContent_MakeAvailable(mbedtls)
endif()

if(NOT TARGET MbedTLS::MbedTLS)
    add_library(MbedTLS::MbedTLS INTERFACE IMPORTED GLOBAL)
    target_link_libraries(MbedTLS::MbedTLS INTERFACE mbedtls mbedx509 mbedcrypto)
endif()

# ---------------------------------------------------------- libdatachannel
if(WIISTERO_BUILD_WEBRTC AND NOT TARGET datachannel-static)
    set(USE_MBEDTLS ON CACHE BOOL "" FORCE)
    set(NO_MEDIA ON CACHE BOOL "" FORCE)
    set(NO_WEBSOCKET ON CACHE BOOL "" FORCE)
    set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
    set(NO_TESTS ON CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(WIISTERO_DC_PATCH "")
    if(WII)
        # Replaces libdatachannel's std::thread::detach() calls, which leak or throw on libogc.
        set(WIISTERO_DC_PATCH PATCH_COMMAND ${CMAKE_COMMAND} -DDC_DIR=<SOURCE_DIR>
            -P ${CMAKE_CURRENT_LIST_DIR}/patch_libdatachannel_wii.cmake)
        # libogc's struct sockaddr has sa_len, so usrsctp would build with HAVE_SA_LEN and copy addr->sa_len bytes of
        # the AF_CONN address that libdatachannel passes. struct sockaddr_conn has no length byte on this platform
        # (its first byte is the high byte of the family, 0 on a big-endian CPU), so the copy would be empty and
        # usrsctp_bind() would fail with EADDRNOTAVAIL. Pre-seeding the probe result makes usrsctp use sizeof().
        set(have_sa_len FALSE CACHE INTERNAL "usrsctp: ignore sa_len on libogc")
    endif()
    FetchContent_Declare(libdatachannel
        GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
        GIT_TAG ${WIISTERO_LIBDATACHANNEL_TAG}
        GIT_SHALLOW TRUE
        GIT_SUBMODULES_RECURSE TRUE
        ${WIISTERO_DC_PATCH})
    FetchContent_MakeAvailable(libdatachannel)
    if(MINGW AND TARGET usrsctp)
        # libdatachannel defines NOMINMAX globally, but usrsctp relies on MinGW's min()/max().
        target_compile_options(usrsctp PRIVATE -UNOMINMAX)
    endif()
    if(WII)
        # libogc lacks a few POSIX pieces that libjuice and usrsctp use (see cmake/wii-compat).
        add_library(wiistero_wii_compat STATIC ${CMAKE_CURRENT_LIST_DIR}/../src/platform/wii/compat/wii_compat.c)
        foreach(dep IN ITEMS juice juice-static usrsctp)
            if(TARGET ${dep})
                target_link_libraries(${dep} PRIVATE $<BUILD_INTERFACE:wiistero_wii_compat>)
            endif()
        endforeach()
        foreach(dep IN ITEMS datachannel datachannel-static)
            if(TARGET ${dep})
                # libogc declares htonl() & co. only in <arpa/inet.h>; the patched call sites need DetachedThread
                target_compile_options(${dep} PRIVATE
                    "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include arpa/inet.h>"
                    "SHELL:$<$<COMPILE_LANGUAGE:CXX>:-include ${CMAKE_CURRENT_LIST_DIR}/../src/utils/detached_thread.hpp>")
            endif()
        endforeach()
        if(TARGET usrsctp)
            target_compile_options(usrsctp PRIVATE -include ${CMAKE_CURRENT_LIST_DIR}/wii-compat/wii_usrsctp.h)
            # usrsctp has no RNG for an unknown platform. Reuse its arc4random_buf() branch (provided by
            # wii_compat.c and fed by Wiistero's CSPRNG) for this one file only; the macro changes nothing else here.
            set_source_files_properties(${libdatachannel_SOURCE_DIR}/deps/usrsctp/usrsctplib/user_environment.c
                TARGET_DIRECTORY usrsctp PROPERTIES COMPILE_DEFINITIONS __Bitrig__)
        endif()
    endif()
endif()
