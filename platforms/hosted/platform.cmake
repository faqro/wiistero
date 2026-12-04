# Hosted platform module (Windows / Linux / macOS and other POSIX hosts): see cmake/wiistero_platform.cmake for the module
# contract.
set(WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/platform_hosted.cpp)
set(WIISTERO_PLATFORM_HOST_RUNNABLE ON)

function(wiistero_platform_configure target)
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC Threads::Threads)
    if(WIN32)
        target_link_libraries(${target} PUBLIC ws2_32 crypt32 bcrypt)
    endif()
endfunction()

# What a pack of this platform needs the consumer to find or link (see cmake/WiisteroPack.cmake).
set(WIISTERO_PLATFORM_PACK_FIND_DEPENDENCIES "Threads")
set(WIISTERO_PLATFORM_PACK_LINK_LIBRARIES "Threads::Threads")
if(WIN32)
    list(APPEND WIISTERO_PLATFORM_PACK_LINK_LIBRARIES ws2_32 crypt32 bcrypt)
endif()
