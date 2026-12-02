cmake_minimum_required(VERSION 3.21)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" WIISTERO_VERSION_STRING LIMIT_COUNT 1)
project(wiistero VERSION ${WIISTERO_VERSION_STRING} LANGUAGES C CXX
        DESCRIPTION "Trystero 0.27.0 wire-compatible networking library for Nintendo Wii homebrew")

set(WIISTERO_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(WIISTERO_IS_TOP_LEVEL ON)
endif()

option(WIISTERO_FETCH_DEPS "Download mbedTLS and libdatachannel with FetchContent" ON)
option(WIISTERO_BUILD_WEBRTC "Build the libdatachannel WebRTC backend" ON)
option(WIISTERO_BUILD_TESTS "Build unit tests" ${WIISTERO_IS_TOP_LEVEL})
option(WIISTERO_BUILD_TOOLS "Build interoperability tools (tests/interop peer)" ${WIISTERO_IS_TOP_LEVEL})
option(WIISTERO_BUILD_EXAMPLES "Build examples" ${WIISTERO_IS_TOP_LEVEL})
option(WIISTERO_BUILD_HARDWARE_TEST "Build the hardware test agent (Wii app, or its desktop rehearsal build)" ${WIISTERO_IS_TOP_LEVEL})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# devkitPPC / libogc build (cmake -DCMAKE_TOOLCHAIN_FILE=cmake/WiiToolchain.cmake)
if(WII)
    set(WIISTERO_PLATFORM "wii")
else()
    set(WIISTERO_PLATFORM "desktop")
endif()

include(cmake/dependencies.cmake)

file(GLOB_RECURSE WIISTERO_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/core/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/crypto/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/protocol/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/signaling/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/utils/*.cpp
     ${CMAKE_CURRENT_SOURCE_DIR}/src/webrtc/*.cpp)
file(GLOB WIISTERO_PLATFORM_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/${WIISTERO_PLATFORM}/*.cpp)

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

if(WII)
    # newlib/libogc provide pthreads in libc.
    set(CMAKE_THREAD_LIBS_INIT "")
else()
    find_package(Threads REQUIRED)
    target_link_libraries(wiistero PUBLIC Threads::Threads)
endif()

if(WIN32)
    target_link_libraries(wiistero PUBLIC ws2_32 crypt32 bcrypt)
endif()
if(WII)
    target_sources(wiistero PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/wii/compat/wii_posix.c)
    # Default-attribute threads (std::thread) get a bigger stack than libogc's 64 KiB (wii_posix.c).
    target_link_options(wiistero PUBLIC "LINKER:--wrap=pthread_create")
    target_compile_definitions(wiistero PUBLIC WIISTERO_PLATFORM_WII=1)
    target_link_libraries(wiistero PUBLIC ${WIISTERO_WII_LIBRARIES})
    if(WIISTERO_BUILD_WEBRTC)
        # POSIX shims for libjuice/usrsctp (wii_compat.c). Its emulated pipe() needs poll/read/write/close wrapped,
        # and libogc must come after it on the link line.
        target_link_libraries(wiistero_wii_compat PUBLIC ${WIISTERO_WII_LIBRARIES})
        target_link_libraries(wiistero PUBLIC wiistero_wii_compat)
        target_link_options(wiistero PUBLIC "LINKER:--wrap=poll,--wrap=read,--wrap=write,--wrap=close")
    endif()
endif()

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
