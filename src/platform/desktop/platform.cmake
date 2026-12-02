# Desktop backend (Windows / Linux / macOS): see cmake/wiistero_platform.cmake for the module contract.
set(WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/platform_desktop.cpp)

function(wiistero_platform_configure target)
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC Threads::Threads)
    if(WIN32)
        target_link_libraries(${target} PUBLIC ws2_32 crypt32 bcrypt)
    endif()
endfunction()
