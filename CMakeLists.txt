cmake_minimum_required(VERSION 3.21)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" WIISTERO_VERSION_STRING LIMIT_COUNT 1)
project(wiistero VERSION ${WIISTERO_VERSION_STRING} LANGUAGES C CXX
        DESCRIPTION "Trystero 0.27.0 wire-compatible networking library for Nintendo Wii and 3DS homebrew")

set(WIISTERO_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(WIISTERO_IS_TOP_LEVEL ON)
endif()

# Selects src/platform/<backend>/ from the toolchain (see cmake/wiistero_platform.cmake).
include(cmake/wiistero_platform.cmake)

# Unit tests, the interop peer and the hardware test agent are desktop programs (the Wii hardware test app is
# its own opt-in); a 3DS build only builds the library and the example.
set(WIISTERO_DESKTOP_DEFAULT ${WIISTERO_IS_TOP_LEVEL})
if(WIISTERO_PLATFORM STREQUAL "3ds")
    set(WIISTERO_DESKTOP_DEFAULT OFF)
endif()

option(WIISTERO_FETCH_DEPS "Download mbedTLS and libdatachannel with FetchContent" ON)
option(WIISTERO_BUILD_WEBRTC "Build the libdatachannel WebRTC backend" ON)
option(WIISTERO_BUILD_TESTS "Build unit tests" ${WIISTERO_DESKTOP_DEFAULT})
option(WIISTERO_BUILD_TOOLS "Build interoperability tools (tests/interop peer)" ${WIISTERO_DESKTOP_DEFAULT})
option(WIISTERO_BUILD_EXAMPLES "Build examples" ${WIISTERO_IS_TOP_LEVEL})
option(WIISTERO_BUILD_HARDWARE_TEST "Build the hardware test agent (Wii app, or its desktop rehearsal build)" ${WIISTERO_DESKTOP_DEFAULT})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ${WIISTERO_PLATFORM_PIC})

include(cmake/dependencies.cmake)

file(GLOB_RECURSE WIISTERO_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/crypto/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/protocol/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/signaling/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/webrtc/*.cpp)

add_library(wiistero STATIC ${WIISTERO_SOURCES} ${WIISTERO_PLATFORM_SOURCES})
add_library(wiistero::wiistero ALIAS wiistero)

target_include_directories(wiistero
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(wiistero PUBLIC MbedTLS::MbedTLS)
if(WIISTERO_BUILD_WEBRTC)
    target_compile_definitions(wiistero PRIVATE WIISTERO_HAVE_LIBDATACHANNEL=1)
    target_link_libraries(wiistero PUBLIC datachannel-static)
endif()

# Platform backend: its libraries, link options and definitions.
wiistero_platform_configure(wiistero)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(wiistero PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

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
