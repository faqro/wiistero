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
    set(WIISTERO_MBEDTLS_USER_CONFIG "${WIISTERO_PLATFORM_MBEDTLS_CONFIG}")
    add_compile_definitions("MBEDTLS_USER_CONFIG_FILE=\"${WIISTERO_MBEDTLS_USER_CONFIG}\""
                            "WIISTERO_BASE_MBEDTLS_CONFIG=\"${WIISTERO_CORE_CMAKE_DIR}/wiistero_mbedtls_config.h\"")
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
    if(COMMAND wiistero_platform_prepare_dependencies)
        wiistero_platform_prepare_dependencies()
    endif()
    FetchContent_Declare(libdatachannel
        GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
        GIT_TAG ${WIISTERO_LIBDATACHANNEL_TAG}
        GIT_SHALLOW TRUE
        GIT_SUBMODULES_RECURSE TRUE
        ${WIISTERO_PLATFORM_LIBDATACHANNEL_PATCH})
    FetchContent_MakeAvailable(libdatachannel)
    if(MINGW AND TARGET usrsctp)
        # libdatachannel defines NOMINMAX globally, but usrsctp relies on MinGW's min()/max().
        target_compile_options(usrsctp PRIVATE -UNOMINMAX)
    endif()
    if(COMMAND wiistero_platform_configure_dependencies)
        wiistero_platform_configure_dependencies()
    endif()
endif()
