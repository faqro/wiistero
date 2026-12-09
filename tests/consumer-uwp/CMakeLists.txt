cmake_minimum_required(VERSION 3.21)
project(wiistero_uwp_consumer LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

# A UWP app consuming the windows-uwp-* pack. Built in the same environment as the pack (docs/platforms/uwp.md):
#   vcvarsall x64 uwp, then
#   cmake -S tests/consumer-uwp -B build-consumer-uwp -G Ninja -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 ^
#         -DCMAKE_PREFIX_PATH=<unpacked pack>
# The result is an AppContainer DLL: linking it proves the pack resolves against the UWP API subset (it is never run).
if(NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
    message(FATAL_ERROR "This consumer is for the UWP pack: -DCMAKE_SYSTEM_NAME=WindowsStore")
endif()
if(NOT CMAKE_GENERATOR MATCHES "Visual Studio")
    add_compile_definitions(WINAPI_FAMILY=WINAPI_FAMILY_APP _WIN32_UNIVERSAL_APP)
endif()
find_package(wiistero 0.27 CONFIG REQUIRED)

add_library(wiistero_uwp_smoke SHARED uwp_smoke.cpp)
target_link_libraries(wiistero_uwp_smoke PRIVATE wiistero::wiistero)
target_link_options(wiistero_uwp_smoke PRIVATE /APPCONTAINER)
