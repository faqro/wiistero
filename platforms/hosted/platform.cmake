# Hosted platform module (Windows / Linux / macOS and other POSIX hosts): see cmake/wiistero_platform.cmake for the module
# contract.
if(CMAKE_SYSTEM_NAME STREQUAL "WindowsStore" OR CMAKE_SYSTEM_NAME STREQUAL "WindowsPhone")
    message(FATAL_ERROR "The hosted module is for desktop Windows. A UWP build uses the 'uwp' module: -DWIISTERO_PLATFORM=uwp")
endif()

set(WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/platform_hosted.cpp)
if(WIN32)
    list(APPEND WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/net_win32.cpp ${CMAKE_CURRENT_LIST_DIR}/trust_win32.cpp)
elseif(APPLE)
    list(APPEND WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/net_posix.cpp ${CMAKE_CURRENT_LIST_DIR}/trust_macos.cpp)
else()
    list(APPEND WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/net_posix.cpp ${CMAKE_CURRENT_LIST_DIR}/trust_posix.cpp)
endif()
set(WIISTERO_PLATFORM_HOST_RUNNABLE ON)

# macOS: the deployment target and the architectures are the caller's choice, and must be set before project() runs:
#   cmake -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" ...   (a universal build)
# (the "macos-*" presets and the release workflow do this). Frameworks are passed as -Wl, options so that they survive
# the pack's wiistero-config.cmake unchanged.
set(_wiistero_hosted_libs "")
if(WIN32)
    list(APPEND _wiistero_hosted_libs ws2_32 crypt32 bcrypt)
elseif(APPLE)
    list(APPEND _wiistero_hosted_libs "-Wl,-framework,CoreFoundation" "-Wl,-framework,Security")
endif()

function(wiistero_platform_configure target)
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC Threads::Threads ${_wiistero_hosted_libs})
endfunction()

# What a pack of this platform needs the consumer to find or link (see cmake/WiisteroPack.cmake).
set(WIISTERO_PLATFORM_PACK_FIND_DEPENDENCIES "Threads")
set(WIISTERO_PLATFORM_PACK_LINK_LIBRARIES "Threads::Threads" ${_wiistero_hosted_libs})
