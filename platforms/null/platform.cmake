# Null platform module: no network. Used to prove that core builds and passes its unit tests with no real platform.
set(WIISTERO_PLATFORM_SOURCES ${CMAKE_CURRENT_LIST_DIR}/platform_null.cpp)
set(WIISTERO_PLATFORM_HOST_RUNNABLE ON)

function(wiistero_platform_configure target)
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC Threads::Threads)
    if(WIN32)
        target_link_libraries(${target} PUBLIC bcrypt)
    endif()
endfunction()
