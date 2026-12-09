cmake_minimum_required(VERSION 3.21)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")
include(WiisteroVersion)
wiistero_parse_version("${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(wiistero VERSION ${WIISTERO_PROTOCOL_VERSION} LANGUAGES C CXX
        DESCRIPTION "Trystero wire-protocol compatible networking library for games, with pluggable platform modules")

set(WIISTERO_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(WIISTERO_IS_TOP_LEVEL ON)
endif()
string(REPLACE "." ";" _protocol_parts "${WIISTERO_PROTOCOL_VERSION}")
list(GET _protocol_parts 0 WIISTERO_PROTOCOL_MAJOR)
list(GET _protocol_parts 1 WIISTERO_PROTOCOL_MINOR)
set(WIISTERO_SPI_VERSION 1)

# Selects the platform module (hosted by default; see cmake/wiistero_platform.cmake). The core never names a platform.
include(cmake/wiistero_platform.cmake)

option(WIISTERO_FETCH_DEPS "Download mbedTLS and libdatachannel with FetchContent" ON)
option(WIISTERO_BUILD_WEBRTC "Build the libdatachannel WebRTC backend" ON)
# Unit tests, the interop peer and the hardware-test rehearsal agent are programs that run on the build machine.
set(WIISTERO_HOST_DEFAULT OFF)
if(WIISTERO_IS_TOP_LEVEL AND WIISTERO_PLATFORM_HOST_RUNNABLE)
    set(WIISTERO_HOST_DEFAULT ON)
endif()
option(WIISTERO_BUILD_TESTS "Build unit tests" ${WIISTERO_HOST_DEFAULT})
option(WIISTERO_BUILD_TOOLS "Build interoperability tools (tests/interop peer)" ${WIISTERO_HOST_DEFAULT})
option(WIISTERO_BUILD_EXAMPLES "Build examples" ${WIISTERO_HOST_DEFAULT})
option(WIISTERO_BUILD_HARDWARE_TEST "Build the hardware test agent's desktop rehearsal build" ${WIISTERO_HOST_DEFAULT})
option(WIISTERO_BUILD_BENCH "Build the core microbenchmarks (tests/bench)" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ${WIISTERO_PLATFORM_PIC})

include(cmake/dependencies.cmake)

set(WIISTERO_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
configure_file(include/wiistero/version.hpp.in "${WIISTERO_GENERATED_INCLUDE_DIR}/wiistero/version.hpp" @ONLY)

file(GLOB_RECURSE WIISTERO_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/crypto/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/protocol/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/signaling/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/webrtc/*.cpp)

add_library(wiistero STATIC ${WIISTERO_SOURCES} ${WIISTERO_PLATFORM_SOURCES})
add_library(wiistero::wiistero ALIAS wiistero)

target_include_directories(wiistero
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<BUILD_INTERFACE:${WIISTERO_GENERATED_INCLUDE_DIR}>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(wiistero PUBLIC MbedTLS::MbedTLS)
if(WIISTERO_BUILD_WEBRTC)
    target_compile_definitions(wiistero PRIVATE WIISTERO_HAVE_LIBDATACHANNEL=1)
    target_link_libraries(wiistero PUBLIC datachannel-static)
endif()

# Platform module: its libraries, link options and definitions.
wiistero_platform_configure(wiistero)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(wiistero PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Pre-built packs: the wiistero_pack target (cmake/WiisteroPack.cmake, docs/reference/packs.md).
include(cmake/WiisteroPack.cmake)
wiistero_pack_create(wiistero)

if(WIISTERO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(WIISTERO_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(WIISTERO_BUILD_HARDWARE_TEST)
    add_subdirectory(tests/hardware)
endif()
